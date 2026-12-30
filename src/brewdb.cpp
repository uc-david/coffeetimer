// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file brewdb.cpp
 * @brief Warteschlange und Versand an opencoffeelab.com (siehe brewdb.h).
 */
#include "brewdb.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>

#include "app.h"
#include "fw_update.h"
#include "i18n.h"
#include "lm_cloud.h"
#include "machine.h"
#include "net_manager.h"
#include "portafilter_sync.h"
#include "scale.h"
#include "settings_sync.h"
#include "slot_pick.h"
#include "ui.h"

namespace {

constexpr const char* kUrl = "https://opencoffeelab.com/api/v1";
constexpr const char* kDir = "/brewdb";
constexpr size_t kMaxListed = 30;          ///< mehr Setups nennt brewdb nicht
constexpr size_t kMaxQueue = 50;           ///< danach fällt der älteste Bezug weg
constexpr size_t kMaxPoints = 300;         ///< mehr Punkte speichert brewdb nicht
constexpr uint32_t kKeepWarmMs = 20000;    ///< Verbindung nach der letzten Nutzung noch offen halten
constexpr uint32_t kStack = 12288;
constexpr uint32_t kSoundQuietMs = 10000;  ///< so lange nach der letzten Änderung wartet das Sichern des Eingelernten
constexpr uint32_t kPortafilterQuietMs = 2000;    ///< Siebträgergewicht erst senden, wenn nicht mehr daran gedreht wird
constexpr uint32_t kPortafilterRetryMs = 300000;  ///< … und noch einmal, wenn es nicht im Profil ankam
constexpr uint32_t kSettingsQuietMs = 5000;       ///< Einstellungen erst sichern, wenn niemand mehr daran dreht
constexpr uint32_t kRetryMinMs = 60000;    ///< Pause nach einem Fehler, verdoppelt sich …
constexpr uint32_t kRetryMaxMs = 1800000;  ///< … bis höchstens 30 min

/// So oft fragen, ob auf brewdb ein Update freigegeben ist. Bei hellem Display geht es schneller: Dann sagt es die Antwort von /setup.
constexpr uint32_t kFirmwareMs = 300000;
constexpr uint32_t kFirmwareWaitMinMs = 10000;   ///< freigegeben, aber Gerät noch nicht bereit: Pause, verdoppelt sich …
constexpr uint32_t kFirmwareWaitMaxMs = 120000;  ///< … bis hierher (brewdb erlaubt 240 Anfragen je Stunde)

enum class State : uint8_t { Idle, Ok, BadKey, Blocked, Network, Server, NoMemory };

std::mutex mtx;  ///< schützt cfg_ und alles unten entsprechend Markierte
brewdb::Config cfg_;

std::atomic<State> state{State::Idle};
std::atomic<int> httpCode{0};
std::atomic<bool> running{false};      ///< Task arbeitet gerade
std::atomic<bool> linkOpen{false};     ///< Verbindung zu brewdb steht
std::atomic<uint32_t> warmMs{0};       ///< zuletzt wollte jemand die Verbindung bereit haben
bool taskAlive = false;                ///< geschützt durch mtx; wartet evtl. nur mit offener Verbindung
std::atomic<bool> testWanted{false};
std::atomic<size_t> waiting{0};
std::atomic<uint32_t> sentCount{0};
/// Zählt bei jeder Änderung der Einstellungen: Antworten auf einen alten Schlüssel zählen nicht mehr.
std::atomic<uint32_t> generation{0};
std::atomic<uint32_t> retryMs{0};    ///< Pause bis zum nächsten Versuch, 0 = sofort
std::atomic<uint32_t> lastTryMs{0};
uint32_t nextNo = 1;                 ///< nur im loop-Task
/// Auftrag vom Display oder der Webseite: ein GET (body leer) oder POST /setup.
struct Job {
  enum class Kind : uint8_t { None, List, Change } kind = Kind::None;
  brewdb::ListKind list = brewdb::ListKind::Recipes;
  String path, body;
  uint8_t slot = 0;   ///< Change: für dieses Erkennungsprofil (ab 1)
  String adopt;       ///< Setup zugeordnet: danach auf slot wechseln und ihn so nennen
  uint32_t adoptId = 0;
  bool silent = false;  ///< ohne Meldung
  bool clear = false;   ///< Platz vor dem Zuordnen leeren
  bool shot = false;    ///< Bezug ins Brühprofil übernehmen (eigene Meldungen)
};
Job job;                             ///< geschützt durch mtx
brewdb::Setup setup_;                ///< geschützt durch mtx
brewdb::ChoiceList list_;            ///< geschützt durch mtx
String jobResult;                    ///< geschützt durch mtx
uint32_t jobSeq = 0;                 ///< geschützt durch mtx
std::atomic<bool> jobWaiting{false}, jobBusy{false}, jobOk{false};
std::atomic<uint32_t> setupMs{0};      ///< letztes Lesen der Einstellung
std::atomic<bool> setupWanted{false};  ///< Einstellung vom Server lesen
std::atomic<uint8_t> slot{1};          ///< aktives Erkennungsprofil (ab 1)
String slotName;                       ///< geschützt durch mtx
uint8_t adoptSlot = 0;                 ///< geschützt durch mtx; loop() wechselt auf diesen Platz (ab 1) …
uint32_t adoptId = 0;                  ///< geschützt durch mtx
String adoptName;                      ///< geschützt durch mtx; … und nennt ihn wie das Setup
std::atomic<bool> namesWanted{false};  ///< Platznamen mit den Setups auf brewdb abgleichen
std::atomic<uint32_t> goneSlots{0};    ///< am Gerät gelöschte Plätze (Bitmaske), die brewdb noch kennt
std::atomic<bool> firmwareWanted{false};             ///< nach freigegebenem Update fragen
std::atomic<uint32_t> firmwareMs{0}, firmwareEveryMs{60000};  ///< letzte Frage danach und Abstand
/// Auftrag zum Eingelernten eines Setups. First: gerade auf einen Platz gelegt, nur holen, was hier fehlt.
struct SoundJob {
  enum class Mode : uint8_t { None, First, Load, Save } mode = Mode::None;
  uint32_t setupId = 0;
};
SoundJob soundJob;                     ///< geschützt durch mtx
std::atomic<bool> soundsWanted{false};
/// Einstellungen sichern oder holen (settings_sync.h): loop() gibt den Auftrag, der Versand-Task legt das Ergebnis ab.
struct SettingsJob {
  enum class Step : uint8_t { None, Load, Send, Loaded, Sent, Refused } step = Step::None;
  cfgsync::Settings data;  ///< Send: Stand am Gerät. Loaded: der gesicherte
  bool found = false;      ///< Loaded: es war etwas gesichert
  uint32_t hash = 0;       ///< Prüfsumme des gesendeten Stands
  bool done() const { return step == Step::Loaded || step == Step::Sent || step == Step::Refused; }
};
SettingsJob settingsJob;               ///< geschützt durch mtx
std::atomic<bool> settingsWanted{false};
std::atomic<uint8_t> soundStates[cfg::kProfileSlots] = {};  ///< soundsync::State je Platz
bool adoptClear = false;               ///< geschützt durch mtx; adoptSlot vorher ganz leeren
brewdb::Import imp;                  ///< Hochladen von der SD-Karte, nur im loop-Task

/// Dateinamen sind laufende Nummern, damit die Reihenfolge erhalten bleibt.
String pathOf(uint32_t no) {
  char p[32];
  snprintf(p, sizeof(p), "%s/%08lu.json", kDir, (unsigned long)no);
  return p;
}

/// Älteste und neueste Nummer in der Warteschlange. @return Anzahl
size_t scan(uint32_t& oldest, uint32_t& newest) {
  oldest = UINT32_MAX;
  newest = 0;
  size_t n = 0;
  File dir = LittleFS.open(kDir);
  if (!dir || !dir.isDirectory()) return 0;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    const String name = f.name();
    if (!name.endsWith(".json")) continue;  // .tmp: beim Schreiben abgebrochen
    const uint32_t no = strtoul(name.c_str() + name.lastIndexOf('/') + 1, nullptr, 10);
    if (!no) continue;
    ++n;
    oldest = std::min(oldest, no);
    newest = std::max(newest, no);
  }
  return n;
}

float round1(float v) { return roundf(v * 10.0f) / 10.0f; }
float round2(float v) { return roundf(v * 100.0f) / 100.0f; }  ///< Mahldauer: Mühlen lassen sich auf 0,05 s einstellen

/// Offene Verbindung zu brewdb, nur im Versand-Task. Der TLS-Aufbau kostet den Tab5 rund 4 s
/// (mehrere P-384-Signaturen), deshalb bleibt sie für Folgeanfragen bestehen.
struct Link {
  WiFiClientSecure tls;
  HTTPClient http;
};

int requestOnce(Link& l, const char* key, const char* path, const String* body, JsonDocument& answer) {
  HTTPClient& http = l.http;
  if (!http.begin(l.tls, String(kUrl) + path)) return HTTPC_ERROR_CONNECTION_REFUSED;
  http.addHeader("Authorization", String("Bearer ") + key);
  http.addHeader("Accept", "application/json");
  int code;
  if (body) {
    http.addHeader("Content-Type", "application/json");
    code = http.POST(*body);
  } else {
    code = http.GET();
  }
  answer.clear();
  if (code > 0 && deserializeJson(answer, http.getString())) answer.clear();
  http.end();  // lässt die Verbindung offen, wenn der Server das erlaubt
  if (code <= 0) l.tls.stop();
  return code;
}

/// Eine Anfrage. @return HTTP-Code (negativ: keine Verbindung)
int request(Link& l, const char* key, const char* path, const String* body, JsonDocument& answer) {
  const bool reused = l.tls.connected();
  int code = requestOnce(l, key, path, body, answer);
  // Der Server darf eine offene Verbindung jederzeit schließen: einmal neu aufbauen. Doppelt
  // ankommen schadet nicht, brewdb erkennt Bezüge und neue Profile wieder.
  if (code <= 0 && reused) code = requestOnce(l, key, path, body, answer);
  return code;
}

/// Antwort von brewdb selbst? Vorgeschaltete Server (Cloudflare, Proxy) schicken eigene Fehlerseiten.
bool fromApi(const JsonDocument& a) { return a["ok"].is<bool>(); }

State judge(int code, const JsonDocument& a) {
  if (code <= 0) return State::Network;
  if (!fromApi(a)) return State::Server;
  if (code == 401) return State::BadKey;
  if (code == 403) return State::Blocked;
  return State::Server;
}

String urlEncode(const String& s) {
  String out;
  char hex[4];
  for (size_t i = 0; i < s.length(); ++i) {
    const uint8_t ch = s[i];
    if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.') {
      out += static_cast<char>(ch);
    } else {
      snprintf(hex, sizeof(hex), "%%%02X", ch);
      out += hex;
    }
  }
  return out;
}

/// Zubereitungsart, wie brewdb sie nennt.
const char* methodName(filter::Kind k) { return k == filter::Kind::Filter ? "pourover" : k == filter::Kind::Timed ? "aeropress" : "espresso"; }
filter::Kind methodKind(const char* m) {
  return !strcmp(m, "pourover") ? filter::Kind::Filter : !strcmp(m, "aeropress") ? filter::Kind::Timed : filter::Kind::Espresso;
}

brewdb::Pour pourOf(JsonObjectConst r) {
  brewdb::Pour p;
  p.bloomG = r["bloom_water"] | NAN;
  p.bloomS = r["bloom_time"] | NAN;
  p.pours = r["pours"] | NAN;
  p.pressS = r["press_time"] | NAN;
  p.rateGs = r["pour_rate"] | NAN;
  return p;
}

/// Rezept zum geführten Brühen. Was brewdb nicht kennt, bekommt übliche Werte.
filter::Recipe guideOf(filter::Kind kind, JsonObjectConst r) {
  filter::Recipe g = filter::defaults(kind);
  const float ratio = g.waterG / g.doseG;
  const float dose = r["dose"] | NAN, water = r["water"] | NAN;
  const brewdb::Pour p = pourOf(r);
  const auto secs = [](float v, uint16_t otherwise) -> uint16_t { return isnan(v) ? otherwise : static_cast<uint16_t>(constrain(v, 0.0f, 3600.0f)); };
  if (!isnan(dose) || !isnan(water)) {
    g.doseG = isnan(dose) ? water / ratio : dose;
    g.waterG = isnan(water) ? dose * ratio : water;
  }
  g.bloomG = isnan(p.bloomG) ? 0.0f : p.bloomG;
  g.bloomS = secs(p.bloomS, g.bloomG > 0 ? 40 : 0);
  if (!isnan(p.pours)) g.pours = static_cast<uint8_t>(constrain(p.pours, 1.0f, 50.0f));
  g.totalS = secs(r["time"] | NAN, kind == filter::Kind::Timed ? g.totalS : 0);
  g.pressS = secs(p.pressS, g.pressS);
  if (kind == filter::Kind::Filter && !isnan(p.rateGs)) g.pourGs = p.rateGs;
  for (JsonArrayConst s : r["plan"].as<JsonArrayConst>()) {
    if (g.planned >= filter::kMaxSteps) break;
    g.planS[g.planned] = secs(s[0] | NAN, 0);
    g.planG[g.planned++] = s[1] | 0.0f;
  }
  filter::clamp(g);
  return g;
}

/// Antwort von /setup übernehmen. Gilt nur, wenn das Profil nicht inzwischen gewechselt wurde.
void takeSetup(const JsonDocument& a, uint8_t forSlot) {
  if ((a["install"] | "")[0]) firmwareWanted = true;  // Update freigegeben: work() fragt gleich danach
  if (forSlot != slot) return;
  setupMs = millis();
  brewdb::Setup s;
  s.known = true;
  s.coffeeId = a["coffee_id"] | 0u;
  s.coffee = a["coffee"] | "";
  s.roaster = a["roaster"] | "";
  s.grinder = a["grinder"] | "";
  s.grind = brewdb::commaGrind(a["grind"] | "");
  s.grindTimeS = a["grind_time"] | NAN;
  const auto gear = [](JsonObjectConst o) {
    brewdb::Gear x;
    x.id = o["id"] | 0u;
    x.name = o["name"] | "";
    x.machine = o["machine"] | "";
    x.grinder = o["grinder"] | "";
    x.machineId = o["machine_id"] | 0u;
    x.grinderId = o["grinder_id"] | 0u;
    x.kindKnown = o["method"].is<const char*>();
    x.kind = methodKind(o["method"] | "");
    const JsonObjectConst rev = o["sounds"];
    x.hasSounds = !rev.isNull();
    x.setupRev = rev["setup"] | 0u;
    x.machineRev = rev["machine"] | 0u;
    x.grinderRev = rev["grinder"] | 0u;
    x.sub = x.machine;
    if (x.grinder.length()) x.sub += (x.sub.length() ? "  ·  " : "") + x.grinder;
    return x;
  };
  const brewdb::Gear rig = gear(a["setup"]);
  s.setupId = rig.id;
  s.setupName = rig.name;
  s.setupSub = rig.sub;
  s.kindKnown = rig.id && rig.kindKnown;
  s.kind = rig.kind;
  for (JsonObjectConst o : a["setups"].as<JsonArrayConst>()) s.setups.push_back(gear(o));
  const JsonObjectConst r = a["recipe"];
  s.recipeId = r["id"] | 0u;
  s.recipeSetupId = r["setup"] | 0u;
  s.recipe = r["title"] | "";
  if (r && s.recipe.isEmpty()) s.recipe = TR("ohne Titel", "untitled", "sans titre", "sin título", "senza titolo");
  s.recipeBasket = r["basket"] | "";
  s.portafilter = r["mounted"] | "";
  s.recipeGrind = brewdb::commaGrind(r["grind"] | "");
  s.recipeGrindTimeS = r["grind_time"] | NAN;
  s.recipeMine = r["mine"] | false;
  s.recipeElsewhere = s.recipeMine && !(r["fits"] | true);
  s.portafilterG = r["portafilter"] | NAN;
  s.doseG = r["dose"] | NAN;
  s.yieldG = r[s.kind == filter::Kind::Espresso ? "yield" : "water"] | NAN;
  s.timeS = r["time"] | NAN;
  s.pour = pourOf(r);
  if (s.kind != filter::Kind::Espresso && s.recipeId) {
    s.guided = true;
    s.guide = guideOf(s.kind, r);
  }
  for (JsonObjectConst o : a["slots"].as<JsonArrayConst>()) {
    const int n = o["slot"] | 0;
    if (n < 1 || n > static_cast<int>(cfg::kProfileSlots)) continue;
    s.slotCoffee[n - 1] = o["coffee"] | "";
    s.slotSetup[n - 1] = o["setup"] | 0u;
  }
  std::lock_guard<std::mutex> lock(mtx);
  setup_ = s;
  namesWanted = true;
  soundsWanted = true;
}

/// Auftrag vom Display oder der Webseite ausführen und die Meldung dazu ablegen.
void runJob(Link& link, const char* key, uint32_t gen) {
  Job j;
  {
    std::lock_guard<std::mutex> lock(mtx);
    j = job;
    job = Job{};
    jobBusy = true;
    jobWaiting = false;
  }
  JsonDocument a;
  const int code = request(link, key, j.path.c_str(), j.body.length() ? &j.body : nullptr, a);
  const bool ok = code == 200 && (a["ok"] | false) && gen == generation;
  String msg;
  std::vector<brewdb::Choice> items;
  if (!ok) {
    if (code <= 0) msg = TR("opencoffeelab.com nicht erreichbar", "opencoffeelab.com not reachable", "opencoffeelab.com injoignable", "opencoffeelab.com no accesible", "opencoffeelab.com non raggiungibile");
    else if (code == 401) msg = TR("Schlüssel ungültig oder widerrufen", "Key invalid or revoked", "Clé invalide ou révoquée", "Clave no válida o revocada", "Chiave non valida o revocata");
    else if (code == 404 && j.shot) msg = TR("Bezug ist (noch) nicht auf Open Coffee Lab", "Shot is not on Open Coffee Lab (yet)", "Extraction pas (encore) sur Open Coffee Lab", "La extracción (aún) no está en Open Coffee Lab", "Erogazione non (ancora) su Open Coffee Lab");
    else if (code == 409) msg = TR("Kein eigenes Brühprofil passt zu diesem Bezug", "None of your brew profiles fits this shot", "Aucun de tes profils ne correspond", "Ningún perfil tuyo corresponde", "Nessun tuo profilo corrisponde");
    else if (code == 404) msg = TR("Auf Open Coffee Lab nicht mehr vorhanden", "No longer available on Open Coffee Lab", "N’existe plus sur Open Coffee Lab", "Ya no existe en Open Coffee Lab", "Non più presente su Open Coffee Lab");
    else if (code == 429) msg = TR("Zu viele Anfragen, bitte später noch einmal", "Too many requests, please try later", "Trop de requêtes, réessaie plus tard", "Demasiadas solicitudes, inténtalo más tarde", "Troppe richieste, riprova più tardi");
    else msg = String(TR("Fehler bei Open Coffee Lab", "Open Coffee Lab error", "Erreur Open Coffee Lab", "Error de Open Coffee Lab", "Errore di Open Coffee Lab")) + " (HTTP " + code + ")";
  } else if (j.kind == Job::Kind::Change) {
    takeSetup(a, j.slot);
    if (j.slot != slot) setupWanted = true;
    if (j.adopt.length()) {
      std::lock_guard<std::mutex> lock(mtx);
      adoptSlot = j.slot;
      adoptId = j.adoptId;
      adoptName = j.adopt;
      adoptClear = j.clear;
    }
    msg = j.adopt.length() ? String(TR("Setup gewählt: ", "Setup selected: ", "Setup choisi : ", "Setup elegido: ", "Setup scelto: ")) + j.adopt
        : j.path == "/recipes" ? TR("Brühprofil angelegt und ausgewählt", "Brew profile created and selected", "Profil créé et sélectionné", "Perfil creado y seleccionado", "Profilo creato e selezionato")
        : j.shot ? TR("Bezug ins Brühprofil übernommen", "Shot saved to the brew profile", "Extraction enregistrée dans le profil", "Extracción guardada en el perfil", "Erogazione salvata nel profilo")
                               : TR("Gespeichert", "Saved", "Enregistré", "Guardado", "Salvato");
  } else {
    for (JsonObjectConst o : a["items"].as<JsonArrayConst>()) {
      brewdb::Choice ch;
      ch.id = o["id"] | 0u;
      const String cof = o["coffee"] | "", roaster = o["roaster"] | "";
      if (j.list == brewdb::ListKind::Coffees) {
        ch.title = o["name"] | "";
        ch.sub = roaster;
      } else {
        ch.title = o["title"] | "";
        ch.sub = roaster;
        if (ch.title.isEmpty()) ch.title = TR("ohne Titel", "untitled", "sans titre", "sin título", "senza titolo");
        ch.doseG = o["dose"] | NAN;
        ch.yieldG = o[methodKind(o["method"] | "") == filter::Kind::Espresso ? "yield" : "water"] | NAN;
        ch.pour = pourOf(o);
        ch.timeS = o["time"] | NAN;
        ch.coffeeId = o["coffee_id"] | 0u;
        ch.coffee = cof;
        ch.grind = brewdb::commaGrind(o["grind"] | "");
        ch.grindTimeS = o["grind_time"] | NAN;
        ch.basket = o["mounted"] | (o["basket"] | "");
        ch.mine = o["mine"] | false;
        ch.setupId = o["setup"] | 0u;
      }
      items.push_back(ch);
    }
  }
  std::lock_guard<std::mutex> lock(mtx);
  if (j.kind == Job::Kind::List) {
    list_.items.swap(items);
    list_.loading = false;
    ++list_.seq;
  }
  if (msg.length() && !j.silent) {
    jobResult = msg;
    ++jobSeq;
  }
  jobOk = ok;
  jobBusy = false;
}

/// Version melden und nachsehen, ob der Benutzer auf brewdb ein Update freigegeben hat. Klappt das
/// nicht, bleibt es folgenlos: Bezüge gehen vor, in 5 Minuten wird wieder gefragt.
void askFirmware(Link& link, const char* key) {
  const String path = String("/firmware?board=") + cfg::kBoard + "&version=" + cfg::kVersion;
  JsonDocument a;
  const auto approved = [&](const String& p) {
    return String(request(link, key, p.c_str(), nullptr, a) == 200 && (a["ok"] | false) ? a["install"] | "" : "");
  };
  const String version = approved(path);
  static uint32_t waitMs = kFirmwareWaitMinMs;  // nur im Versand-Task
  firmwareEveryMs = version.length() ? waitMs : kFirmwareMs;
  waitMs = version.length() ? std::min(waitMs * 2, kFirmwareWaitMaxMs) : kFirmwareWaitMinMs;
  firmwareMs = millis();
  // Mit start=1 ist die Freigabe verbraucht. Erst dann wird installiert, sonst lüde das Gerät eine
  // Version, die nicht startet, immer wieder.
  if (version.length() && fwupdate::readyFor(version.c_str()) && approved(path + "&start=1") == version) {
    Serial.printf("[brewdb] Update auf %s freigegeben\n", version.c_str());
    fwupdate::installApproved();
  }
}

/// Einstellungen als JSON, wie sie auf brewdb liegen. Zugangsdaten gehören nicht hinein.
void writeSettings(const cfgsync::Settings& s, JsonDocument& d) {
  const auto bound = [](JsonObject o, const cfgsync::Bound& b) {
    o["addr"] = b.addr;
    o["name"] = b.name;
  };
  JsonObject sc = d["scale"].to<JsonObject>();
  sc["on"] = s.scaleOn;
  sc["auto_tare"] = s.autoTare;
  sc["timer"] = s.scaleTimer;
  sc["grind_tare"] = s.grindTare;
  bound(sc, s.scale);
  JsonObject ma = d["machine"].to<JsonObject>();
  ma["on"] = s.machineOn;
  ma["shot"] = s.machineShot;
  bound(ma, s.machine);
  JsonObject de = d["device"].to<JsonObject>();
  de["lang"] = i18n::code(static_cast<i18n::Lang>(s.lang));
  de["screen_off"] = s.screenOffMin;
  de["mic_gain"] = s.micGain;
}

/// Gesicherte Einstellungen lesen. Was fehlt oder nicht passt, bleibt wie ab Werk.
cfgsync::Settings readSettings(JsonObjectConst d, const cfgsync::Settings& factory) {
  cfgsync::Settings s = factory;
  JsonObjectConst sc = d["scale"], ma = d["machine"], de = d["device"];
  s.scaleOn = sc["on"] | s.scaleOn;
  s.autoTare = sc["auto_tare"] | s.autoTare;
  s.scaleTimer = sc["timer"] | s.scaleTimer;
  s.grindTare = sc["grind_tare"] | s.grindTare;
  s.scale = cfgsync::bound(sc["addr"] | "", sc["name"] | "");
  s.machineOn = ma["on"] | s.machineOn;
  s.machineShot = ma["shot"] | s.machineShot;
  s.machine = cfgsync::bound(ma["addr"] | "", ma["name"] | "");
  if (de["lang"].is<const char*>()) s.lang = static_cast<uint8_t>(i18n::fromCode(de["lang"]));
  s.screenOffMin = de["screen_off"] | s.screenOffMin;
  const uint8_t gain = de["mic_gain"] | s.micGain;
  if (gain >= cfg::kMicGainMin && gain <= cfg::kMicGainMax) s.micGain = gain;
  return s;
}

cfgsync::Settings factorySettings() {
  const scale::Config sc;
  const machine::Config ma;
  cfgsync::Settings s;
  s.scaleOn = sc.enabled;
  s.autoTare = sc.autoTare;
  s.scaleTimer = sc.syncTimer;
  s.grindTare = sc.grindTare;
  s.machineOn = ma.enabled;
  s.machineShot = ma.shotSource;
  s.lang = static_cast<uint8_t>(i18n::Lang::De);
  s.screenOffMin = cfg::kScreenOffMinDefault;
  s.micGain = cfg::kMicGainDefault;
  return s;
}

/// Einstellungen sichern oder holen. @return 0 = erledigt, sonst HTTP-Code des Fehlers
int transferSettings(Link& link, const char* key, uint32_t gen) {
  using Step = SettingsJob::Step;
  SettingsJob todo;
  {
    std::lock_guard<std::mutex> lock(mtx);
    todo = settingsJob;
  }
  if (todo.step != Step::Load && todo.step != Step::Send) return 0;
  JsonDocument a;
  String body;
  if (todo.step == Step::Send) {
    JsonDocument d;
    writeSettings(todo.data, d);
    serializeJson(d, body);
  }
  const int code = request(link, key, "/settings", todo.step == Step::Send ? &body : nullptr, a);
  SettingsJob done;
  done.hash = todo.hash;
  if (code == 200 && (a["ok"] | false)) {
    done.step = todo.step == Step::Send ? Step::Sent : Step::Loaded;
    done.found = a["settings"].is<JsonObjectConst>();
    if (done.found) done.data = readSettings(a["settings"], factorySettings());
  } else if (todo.step == Step::Send && fromApi(a) && code == 400) {
    done.step = Step::Refused;
    Serial.println("[brewdb] Einstellungen nicht angenommen");
  } else {
    return code == 200 ? 500 : code ? code : -1;
  }
  std::lock_guard<std::mutex> lock(mtx);
  if (gen == generation) settingsJob = done;
  return 0;
}

/// Ein Teil des Eingelernten, das am Gerät liegen kann.
struct SoundUnit {
  soundsync::Kind kind = soundsync::Kind::Setup;
  uint32_t id = 0;
  uint8_t slot = 0;
  bool has = false;
  uint32_t hash = 0;
  soundsync::Base base;
  uint32_t refused = 0;  ///< Prüfsumme, die brewdb nicht annimmt: nicht endlos wiederholen
};

uint32_t& revOf(brewdb::Gear& g, soundsync::Kind kind) {
  return kind == soundsync::Kind::Setup ? g.setupRev : kind == soundsync::Kind::Machine ? g.machineRev : g.grinderRev;
}
uint32_t idOf(const brewdb::Gear& g, soundsync::Kind kind) {
  return kind == soundsync::Kind::Setup ? g.id : kind == soundsync::Kind::Machine ? g.machineId : g.grinderId;
}

/// Stand auf brewdb nach einer Antwort dazu nachführen.
void setRev(soundsync::Kind kind, uint32_t id, uint32_t rev) {
  std::lock_guard<std::mutex> lock(mtx);
  for (brewdb::Gear& g : setup_.setups) {
    if (idOf(g, kind) == id) revOf(g, kind) = rev;
  }
}

/// Was liegt am Gerät? Liest den Flash nur nach Änderungen. @return false, wenn gerade gebrüht oder eingelernt wird
bool readUnits(std::vector<SoundUnit>& units) {
  static uint32_t seen = 0;
  const uint32_t now = settings::soundChanges();
  if (now == seen) return true;
  if (!app().idle()) return false;
  static SlotSummary list[cfg::kProfileSlots];
  uint8_t active = 0;
  app().slots(list, active);
  const std::vector<settings::SyncEntry> bases = settings::loadSync();
  std::vector<SoundUnit> fresh;
  std::vector<uint8_t> data;
  for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) {
    const settings::GearLink& l = list[i].gear;
    const struct { soundsync::Kind kind; uint32_t id; } parts[] = {
        {soundsync::Kind::Machine, l.machineId}, {soundsync::Kind::Grinder, l.grinderId}, {soundsync::Kind::Setup, l.setupId}};
    for (const auto& p : parts) {  // Reihenfolge zählt beim Laden: Das Setup baut auf der Mühle auf
      const auto same = [&](const SoundUnit& u) { return u.kind == p.kind && u.id == p.id; };
      if (!p.id || std::any_of(fresh.begin(), fresh.end(), same)) continue;
      SoundUnit u;
      const auto old = std::find_if(units.begin(), units.end(), same);
      if (old != units.end()) u.refused = old->refused;
      u.kind = p.kind;
      u.id = p.id;
      u.slot = i;
      u.has = app().packSound(p.kind, p.id, i, data);
      if (!u.has && !app().idle()) return false;  // gerade begonnen: Das heißt nicht, dass nichts da ist
      u.hash = u.has ? soundsync::hashOf(data.data(), data.size()) : 0;
      for (const settings::SyncEntry& e : bases) {
        if (e.kind == static_cast<uint32_t>(p.kind) && e.id == p.id) u.base = e.base;
      }
      fresh.push_back(u);
    }
  }
  units.swap(fresh);
  seen = now;
  return true;
}

void saveBases(const std::vector<SoundUnit>& units) {
  std::vector<settings::SyncEntry> list;
  for (const SoundUnit& u : units) {
    if (u.base.rev) list.push_back({static_cast<uint32_t>(u.kind), u.id, u.base});
  }
  if (!settings::saveSync(list)) Serial.println("[brewdb] Stand des Eingelernten nicht gespeichert");
}

/// Eingelerntes sichern und holen. @return 0 = fertig, sonst HTTP-Code des Fehlers (negativ: keine Verbindung)
int syncSounds(Link& link, const char* key, uint32_t gen) {
  static std::vector<SoundUnit> units;  // nur im Versand-Task
  std::vector<brewdb::Gear> gears;
  SoundJob todo;
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!setup_.known) return 0;
    gears = setup_.setups;
    todo = soundJob;
  }
  using soundsync::Kind;
  using soundsync::State;
  if (!readUnits(units)) {  // loop() wartet, bis Bezug oder Einlernen vorbei ist
    soundsWanted = true;
    return 0;
  }
  const auto gearOf = [&](const SoundUnit& u) -> brewdb::Gear* {
    for (brewdb::Gear& g : gears) {
      if (g.hasSounds && idOf(g, u.kind) == u.id) return &g;
    }
    return nullptr;
  };
  const auto stateOf = [&](const SoundUnit& u) {
    brewdb::Gear* g = gearOf(u);
    return g ? soundsync::judge(u.has, u.hash, u.base, revOf(*g, u.kind)) : State::Unknown;
  };
  const auto know = [&](const SoundUnit& u, uint32_t rev) {
    for (brewdb::Gear& g : gears) {
      if (idOf(g, u.kind) == u.id) revOf(g, u.kind) = rev;
    }
    setRev(u.kind, u.id, rev);
  };
  int failed = 0;
  size_t loaded = 0, saved = 0;
  bool broken = false;
  std::vector<uint8_t> data;
  for (SoundUnit& u : units) {
    if (gen != generation || jobWaiting) {
      soundsWanted = true;
      return 0;
    }
    const State st = stateOf(u);
    const auto wanted = [&](const brewdb::Gear& g) { return g.id == todo.setupId && idOf(g, u.kind) == u.id; };
    const bool mine = todo.mode != SoundJob::Mode::None && std::any_of(gears.begin(), gears.end(), wanted);
    const bool get = mine && ((st == State::Newer && todo.mode != SoundJob::Mode::Save) || (st == State::Conflict && todo.mode == SoundJob::Mode::Load));
    const bool put = (st == State::Upload && u.refused != u.hash) || (st == State::Conflict && mine && todo.mode == SoundJob::Mode::Save);
    if (!get && !put) continue;
    const String path = String("/sounds/") + (u.kind == Kind::Setup ? "setup/" : u.kind == Kind::Machine ? "machine/" : "grinder/") + u.id;
    JsonDocument a;
    if (get) {
      const int code = request(link, key, path.c_str(), nullptr, a);
      if (code == 404 && fromApi(a)) {
        know(u, 0);
        continue;
      }
      if (code != 200 || !(a["ok"] | false)) {
        failed = code == 200 ? 500 : code;
        break;
      }
      if (gen != generation) {
        soundsWanted = true;
        return 0;
      }
      const uint32_t rev = a["rev"] | 0u;
      if (!settings::fromBase64(a["data"] | "", data) || !app().cmdUnpackSound(u.kind, u.id, u.slot, data)) {
        broken = true;
        break;
      }
      u.has = app().packSound(u.kind, u.id, u.slot, data);
      u.hash = u.has ? soundsync::hashOf(data.data(), data.size()) : 0;
      u.base = {rev, u.hash};
      know(u, rev);
      ++loaded;
    } else {
      if (!app().packSound(u.kind, u.id, u.slot, data)) continue;
      const uint32_t hash = soundsync::hashOf(data.data(), data.size());
      String text, body;
      if (!settings::toBase64(data, text)) continue;
      brewdb::Gear* g = gearOf(u);
      body.reserve(text.length() + 48);
      body += "{\"base\":";
      body += g ? revOf(*g, u.kind) : 0u;
      body += ",\"data\":\"";
      body += text;
      body += "\"}";
      text = String();
      const int code = request(link, key, path.c_str(), &body, a);
      if (code == 409 && fromApi(a)) {  // inzwischen hat ein anderes Gerät gesichert
        know(u, a["rev"] | 0u);
        continue;
      }
      if (fromApi(a) && (code == 400 || code == 404 || code == 413)) {
        u.refused = hash;
        Serial.printf("[brewdb] Eingelerntes nicht angenommen (HTTP %d)\n", code);
        continue;
      }
      if (code != 200 || !(a["ok"] | false)) {
        failed = code == 200 ? 500 : code;
        break;
      }
      u.has = true;
      u.hash = hash;
      u.base = {a["rev"] | 0u, hash};
      know(u, u.base.rev);
      ++saved;
    }
  }
  if (loaded || saved) {
    saveBases(units);
    Serial.printf("[brewdb] Eingelerntes: %u geladen, %u gesichert\n", (unsigned)loaded, (unsigned)saved);
  }

  static SlotSummary list[cfg::kProfileSlots];
  uint8_t active = 0;
  app().slots(list, active);
  for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) {
    State all = State::Unknown;
    const settings::GearLink& l = list[i].gear;
    for (const SoundUnit& u : units) {
      if (u.id != (u.kind == Kind::Setup ? l.setupId : u.kind == Kind::Machine ? l.machineId : l.grinderId)) continue;
      all = soundsync::combine(all, stateOf(u));
    }
    soundStates[i] = static_cast<uint8_t>(all);
  }
  if (failed) return failed;  // Auftrag bleibt stehen und kommt nach der Pause wieder
  std::lock_guard<std::mutex> lock(mtx);
  if (todo.mode != SoundJob::Mode::None && soundJob.mode == todo.mode && soundJob.setupId == todo.setupId) {
    soundJob = SoundJob{};
    const bool load = todo.mode != SoundJob::Mode::Save;
    if (broken) jobResult = TR("Aufnahmen konnten nicht übernommen werden", "Recordings could not be applied", "Enregistrements non repris", "No se pudieron aplicar las grabaciones", "Registrazioni non applicate");
    else if (load ? loaded : saved) jobResult = load ? TR("Aufnahmen von Open Coffee Lab geladen", "Recordings loaded from Open Coffee Lab", "Enregistrements chargés depuis Open Coffee Lab", "Grabaciones cargadas de Open Coffee Lab", "Registrazioni caricate da Open Coffee Lab")
                                                     : TR("Aufnahmen auf Open Coffee Lab gesichert", "Recordings saved to Open Coffee Lab", "Enregistrements sauvegardés sur Open Coffee Lab", "Grabaciones guardadas en Open Coffee Lab", "Registrazioni salvate su Open Coffee Lab");
    if (broken || (load ? loaded : saved)) ++jobSeq;
  }
  return 0;
}

void work(Link& link) {
  brewdb::Config c;
  uint32_t gen;
  {
    std::lock_guard<std::mutex> lock(mtx);
    c = cfg_;
    gen = generation;
  }
  const auto fail = [&](State s, int code) {
    if (gen != generation) return;  // inzwischen neuer Schlüssel: gleich noch einmal
    httpCode = code;
    state = s;
    const uint32_t r = retryMs;
    retryMs = s == State::BadKey || s == State::Blocked ? kRetryMaxMs : r ? std::min(r * 2, kRetryMaxMs) : kRetryMinMs;
  };
  const auto good = [&] {
    if (gen != generation) return;
    retryMs = 0;
    state = State::Ok;
  };

  if (jobWaiting) runJob(link, c.key, gen);

  if (testWanted.exchange(false) || setupWanted) {
    setupWanted = false;
    const uint8_t forSlot = slot;
    String path = "/setup?slot=" + String(forSlot) + "&name=";
    {
      std::lock_guard<std::mutex> lock(mtx);
      path += urlEncode(slotName);
    }
    const uint32_t gone = goneSlots;
    if (gone) {
      path += "&gone=";
      for (size_t i = 0; i < cfg::kProfileSlots; ++i) {
        if (gone & (1u << i)) path += String(i + 1) + ",";
      }
    }
    JsonDocument a;
    const int code = request(link, c.key, path.c_str(), nullptr, a);
    if (code != 200 || !(a["ok"] | false)) {
      setupWanted = true;  // nach der Pause noch einmal
      return fail(judge(code, a), code);
    }
    good();
    goneSlots &= ~gone;
    if (gen == generation) takeSetup(a, forSlot);
  }
  uint32_t oldest, newest;
  while (gen == generation && !jobWaiting && net::connected() && scan(oldest, newest)) {
    const String path = pathOf(oldest);
    File f = LittleFS.open(path, "r");
    const String body = f ? f.readString() : String();
    f.close();
    JsonDocument a;
    const int code = body.length() ? request(link, c.key, "/shots", &body, a) : 0;
    // 200 = war schon da. 400/413 = Datei unbrauchbar, würde die Schlange für immer aufhalten.
    const bool ok = (code == 200 || code == 201) && (a["ok"] | false);
    const bool useless = !body.length() || (fromApi(a) && (code == 400 || code == 413));
    if (!ok && !useless) return fail(judge(code, a), code);
    LittleFS.remove(path);
    if (waiting) --waiting;
    if (ok) {
      ++sentCount;
      if (code == 201) {
        good();
      } else if (gen == generation) {  // war schon da: Verbindung steht trotzdem
        retryMs = 0;
        state = State::Ok;
      }
      Serial.printf("[brewdb] Bezug %lu gesendet\n", (unsigned long)oldest);
    } else {
      Serial.printf("[brewdb] Bezug %lu verworfen (HTTP %d)\n", (unsigned long)oldest, code);
    }
  }
  if (gen == generation && !jobWaiting && soundsWanted.exchange(false)) {
    const int code = syncSounds(link, c.key, gen);
    if (code) {
      soundsWanted = true;  // nach der Pause noch einmal
      return fail(code < 0 ? State::Network : code == 401 ? State::BadKey : code == 403 ? State::Blocked : State::Server, code);
    }
  }
  if (gen == generation && !jobWaiting && settingsWanted.exchange(false)) {
    const int code = transferSettings(link, c.key, gen);
    if (code) {
      settingsWanted = true;  // nach der Pause noch einmal
      return fail(code < 0 ? State::Network : code == 401 ? State::BadKey : code == 403 ? State::Blocked : State::Server, code);
    }
  }
  if (gen == generation && !jobWaiting && firmwareWanted.exchange(false)) askFirmware(link, c.key);
}

/// Bezug als Datei in die Warteschlange legen. brewdb sucht zu forSlot (ab 1) und Uhrzeit heraus, was damals eingestellt war. @return false bei Schreibfehler
bool enqueue(const String& id, uint8_t forSlot, uint32_t ended, uint32_t durationMs, filter::Kind kind, float dose, float yield, float temp, uint32_t grindMs, const char* machineName,
             const shotlog::Point* pts, size_t n) {
  JsonDocument doc;
  doc["id"] = id;
  doc["slot"] = forSlot;
  if (ended) doc["ended"] = ended;
  doc["duration_ms"] = durationMs;
  if (!isnan(dose)) doc["dose_g"] = round1(dose);
  if (kind != filter::Kind::Espresso) doc["method"] = methodName(kind);
  if (!isnan(yield)) doc[kind == filter::Kind::Espresso ? "yield_g" : "water_g"] = round1(yield);
  if (!isnan(temp)) doc["temp_c"] = round1(temp);
  if (grindMs) doc["grind_ms"] = grindMs;
  if (machineName[0]) doc["machine"] = machineName;
  if (pts && n > 1) {
    JsonArray arr = doc["curve"].to<JsonArray>();
    const size_t m = std::min(n, kMaxPoints);
    for (size_t i = 0; i < m; ++i) {
      const shotlog::Point& q = pts[i * (n - 1) / (m - 1)];
      JsonArray a = arr.add<JsonArray>();
      a.add(q.t);
      a.add(round1(q.g));
      a.add(round1(q.flow));
    }
  }
  uint32_t oldest, newest;
  if (!running && scan(oldest, newest) >= kMaxQueue && LittleFS.remove(pathOf(oldest)) && waiting) --waiting;
  const String path = pathOf(nextNo), tmp = path + ".tmp";
  File f = LittleFS.open(tmp, "w", true);
  const bool ok = f && !doc.overflowed() && serializeJson(doc, f) > 0;
  f.close();
  // Erst fertig geschrieben, dann umbenannt: der Versand sieht nie eine halbe Datei
  if (!ok || !LittleFS.rename(tmp, path)) {
    LittleFS.remove(tmp);
    Serial.println("[brewdb] Bezug konnte nicht zwischengespeichert werden");
    return false;
  }
  ++nextNo;
  ++waiting;
  return true;
}

/// "JJJJ-MM-TT hh:mm:ss" von der SD-Karte. @return false ohne Uhrzeit
bool parseStamp(const char* stamp, struct tm& t) {
  t = {};
  if (sscanf(stamp, "%d-%d-%d %d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6) return false;
  t.tm_year -= 1900;
  t.tm_mon -= 1;
  return true;
}

/// Kennung aus Gerät und Uhrzeit: derselbe Bezug hat live und von der SD-Karte dieselbe.
String shotId(const struct tm& t) {
  char id[40];
  snprintf(id, sizeof(id), "ct-%06lx-%04d%02d%02d-%02d%02d%02d", (unsigned long)(ESP.getEfuseMac() >> 24) & 0xFFFFFF,
           t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
  return id;
}

/// Stand sichern, damit das Hochladen einen Neustart übersteht.
void saveImport() {
  Preferences p;
  p.begin("brewdb", false);
  p.putUInt("impDone", imp.done);
  p.putUInt("impTotal", imp.running ? imp.total : 0);
  p.putUInt("impSkip", imp.skipped);
  p.end();
}

/// Platz (ab 1) zum Namen, unter dem der Bezug auf der SD-Karte steht. Unbekannt: der aktive.
uint8_t slotNamed(const char* name) {
  static SlotSummary list[cfg::kProfileSlots];
  uint8_t active = 0;
  app().slots(list, active);
  if (strcmp(list[active].name, name) == 0) return active + 1;
  for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) {
    if (list[i].stored && strcmp(list[i].name, name) == 0) return i + 1;
  }
  return active + 1;
}

/// Nächsten Bezug von der SD-Karte in die Warteschlange (einer nach dem anderen, der älteste zuerst).
void importNext() {
  const size_t count = shotlog::count();
  if (imp.done >= imp.total || (count && imp.done >= count)) {
    imp.running = false;
    saveImport();
    Serial.printf("[brewdb] SD-Karte: %u Bezüge bearbeitet, %u übersprungen\n", (unsigned)imp.done, (unsigned)imp.skipped);
    return;
  }
  if (!count) return;  // Karte fehlt gerade
  warmMs = millis();  // gleich kommt der nächste: Verbindung offen lassen
  std::unique_ptr<shotlog::Entry> e(new shotlog::Entry);
  struct tm t = {};
  const bool ok = shotlog::list(count - 1 - imp.done, e.get(), 1) == 1 && !isnan(e->durationS) &&
                  parseStamp(e->stamp, t);
  if (ok) {
    const String id = shotId(t);
    t.tm_isdst = -1;
    const time_t ended = mktime(&t);
    constexpr size_t kRead = 2 * kMaxPoints;  // readCurve() dünnt auf mindestens die Hälfte aus
    std::unique_ptr<shotlog::Point[]> pts(new (std::nothrow) shotlog::Point[kRead]);
    const size_t n = pts ? shotlog::readCurve(e->curve, pts.get(), kRead) : 0;
    if (!enqueue(id, slotNamed(e->profile), ended, lroundf(e->durationS * 1000.0f), e->kind, e->doseG, e->yieldG,
                 isnan(e->coffeeTarget) ? e->coffeeTemp : e->coffeeTarget, isnan(e->grindS) ? 0 : lroundf(e->grindS * 1000.0f), e->machine, pts.get(), n)) {
      imp.running = false;  // Flash voll: nicht endlos weiter versuchen
      saveImport();
      return;
    }
  } else {
    ++imp.skipped;  // ohne Uhrzeit bekäme er auf brewdb das heutige Datum
  }
  ++imp.done;
  saveImport();
}

void task(void*) {
  {
    lmcloud::tlsInPsram();
    Link link;
    link.tls.useBuiltinCACertBundle();  // Zertifikat wirklich prüfen, sonst ginge der Schlüssel an jeden
    link.http.setConnectTimeout(10000);
    link.http.setTimeout(15000);
    link.http.setReuse(true);
    link.http.setUserAgent("CoffeeTimer/1");
    for (;;) {
      work(link);
      lastTryMs = millis();
      linkOpen = link.tls.connected();
      running = false;
      // Mit offener Verbindung auf den nächsten Auftrag warten. Braucht die La-Marzocco-Cloud
      // den Speicher oder ist die Verbindung weg, ist Schluss.
      while (!running && linkOpen && millis() - warmMs < kKeepWarmMs && !machine::fetchingCloudToken() && !machine::startingBackflush()) {
        vTaskDelay(pdMS_TO_TICKS(20));
        linkOpen = link.tls.connected();
      }
      std::lock_guard<std::mutex> lock(mtx);
      if (!running) {
        linkOpen = false;
        taskAlive = false;
        break;
      }
    }
  }
  vTaskDelete(nullptr);
}

}  // namespace

namespace {

/// Auftrag verwerfen, damit niemand ewig auf ihn wartet.
void dropJob() {
  std::lock_guard<std::mutex> lock(mtx);
  if (!jobWaiting) return;
  job = Job{};
  jobOk = false;
  jobWaiting = false;
  list_.loading = false;
  jobResult = TR("Zu wenig Speicher", "Not enough memory", "Mémoire insuffisante", "Memoria insuficiente", "Memoria insufficiente");
  ++jobSeq;
}

/// Auftrag anlegen; loop() startet ihn.
bool startJob(const Job& j) {
  if (!net::connected()) return false;
  std::lock_guard<std::mutex> lock(mtx);
  if (!cfg_.enabled || !cfg_.key[0] || jobWaiting || jobBusy) return false;
  job = j;
  if (j.kind == Job::Kind::List) {
    list_.kind = j.list;
    list_.items.clear();
    list_.loading = true;
    ++list_.seq;
  }
  jobWaiting = true;
  return true;
}

/// Änderung für das aktive Erkennungsprofil, oder forSlot (ab 1) einem Setup zuordnen.
bool change(JsonDocument& doc, const char* path = "/setup", uint8_t forSlot = 0, const String& adopt = String(), bool silent = false, bool clear = false) {
  Job j;
  j.kind = Job::Kind::Change;
  j.path = path;
  j.slot = forSlot ? forSlot : slot.load();
  j.adopt = adopt;
  j.adoptId = doc["setup"] | 0u;
  j.silent = silent;
  j.clear = clear;
  j.shot = !doc["save_shot"].isNull();
  doc["slot"] = j.slot;
  serializeJson(doc, j.body);
  return startJob(j);
}

/// So heißt ein Platz: der Name des Setups, gekürzt auf die Länge am Gerät.
String slotLabel(const String& name) {
  char n[ProfileSlot::kNameLen];
  slotpick::copyName(n, sizeof(n), name.c_str());
  return n;
}

void fillSlots(slotpick::Slot* out, const SlotSummary* list) {
  for (size_t i = 0; i < cfg::kProfileSlots; ++i) out[i] = {list[i].setupId, list[i].stored, list[i].recordings};
}

/// Gewählte Setups aktivieren, Zuordnung und Namen mit brewdb abgleichen, gelöschte Plätze merken. Alle 500 ms aus loop().
void syncSlots(const StatusSnapshot& snap) {
  static SlotSummary list[cfg::kProfileSlots];
  static uint32_t storedBefore = 0;
  uint8_t active = 0;
  app().slots(list, active);
  uint32_t stored = 0;
  // Neu Eingelerntes sichern, sobald eine Weile nichts mehr geändert wurde
  static uint32_t changes = 0, changedMs = 0;
  if (settings::soundChanges() != changes) {
    changes = settings::soundChanges();
    changedMs = millis() | 1;
  }
  if (changedMs && millis() - changedMs >= kSoundQuietMs && !snap.timerRunning && snap.teachPhase == TeachPhase::Idle) {
    changedMs = 0;
    soundsWanted = true;
  }
  for (size_t i = 0; i < cfg::kProfileSlots; ++i) stored |= list[i].stored ? 1u << i : 0;
  const uint32_t dropped = storedBefore & ~stored & ~(1u << active);  // der aktive bleibt bei seinem Setup, nur die Aufnahmen sind weg
  storedBefore = stored;
  if (dropped) {
    goneSlots |= dropped;
    setupWanted = true;
  }
  if (snap.timerRunning || snap.teachPhase != TeachPhase::Idle) return;  // nicht mitten im Bezug ins Flash schreiben

  uint8_t to = 0;
  uint32_t id = 0;
  String name;
  static brewdb::Setup bd;
  bool compare = false, clear = false;
  {
    std::lock_guard<std::mutex> lock(mtx);
    to = adoptSlot;
    id = adoptId;
    name = adoptName;
    adoptSlot = 0;
    clear = adoptClear;
    adoptClear = false;
    if (to) {
      namesWanted = false;  // nach dem Wechsel kommen neue Angaben von brewdb
      bd = setup_;
    }
    else if (setup_.known && !jobWaiting && !jobBusy && namesWanted.exchange(false)) {
      compare = true;
      bd = setup_;
    }
  }
  const auto linkOf = [&](uint32_t setupId) {
    settings::GearLink l;
    l.setupId = setupId;
    for (const brewdb::Gear& g : bd.setups) {
      if (g.id != setupId) continue;
      l.machineId = g.machineId;
      l.grinderId = g.grinderId;
      slotpick::copyName(l.machine, sizeof(l.machine), g.machine.c_str());
      slotpick::copyName(l.grinder, sizeof(l.grinder), g.grinder.c_str());
    }
    return l;
  };
  // Neu am Gerät: gleich holen, was auf brewdb dazu eingelernt ist und hier fehlt
  const auto fetch = [&](uint32_t setupId) {
    std::lock_guard<std::mutex> lock(mtx);
    soundJob = {SoundJob::Mode::First, setupId};
    soundsWanted = true;
  };
  if (to) {
    const bool fresh = clear || list[to - 1].setupId != id;
    if (clear) {
      app().cmdDeleteSlot(to - 1, false);
      storedBefore &= ~(1u << (to - 1));  // auf brewdb gehört der Platz schon dem neuen Setup
    }
    if (!app().cmdLinkSlot(to - 1, linkOf(id), slotLabel(name))) Serial.println("[brewdb] Setup nicht gespeichert");
    else if (fresh) fetch(id);
    for (const brewdb::Gear& g : bd.setups) {
      if (g.id == id && g.kindKnown) app().cmdSetKind(to - 1, g.kind);
    }
    if (to - 1 != active) app().cmdSelectSlot(to - 1);
    return;
  }
  if (!compare || bd.setups.empty()) return;

  const auto nameOf = [&](uint32_t setupId) {
    for (const brewdb::Gear& g : bd.setups) {
      if (g.id == setupId) return g.name;
    }
    return String();
  };
  slotpick::Slot slots[cfg::kProfileSlots];
  fillSlots(slots, list);
  const slotpick::Step step = slotpick::reconcile(slots, bd.slotSetup, cfg::kProfileSlots, active, [&](uint32_t setupId) {
    return nameOf(setupId).length() || bd.setups.size() >= kMaxListed;  // brewdb nennt nur die neuesten
  });
  switch (step.todo) {
    case slotpick::Todo::Take:
    case slotpick::Todo::Drop:
      // Schlägt das Speichern fehl, erst mit den nächsten Angaben von brewdb wieder versuchen
      if (app().cmdLinkSlot(step.slot, linkOf(step.id), slotLabel(nameOf(step.id)))) {
        namesWanted = true;
        if (step.id) fetch(step.id);
      }
      return;
    case slotpick::Todo::Follow: brewdb::chooseSetup(step.id); return;
    case slotpick::Todo::Repair: {
      JsonDocument d;
      d["setup"] = step.id;
      change(d, "/setup", step.slot + 1, "", true);
      return;
    }
    default: break;
  }
  for (size_t i = 0; i < cfg::kProfileSlots; ++i) {  // auf brewdb umbenannt oder andere Maschine, andere Mühle?
    const String n = slots[i].setupId ? slotLabel(nameOf(slots[i].setupId)) : String();
    if (n.isEmpty()) continue;
    app().cmdLinkSlot(i, linkOf(slots[i].setupId), n != list[i].name ? n : String());
  }
}

/// Zubereitungsart und Rezept des aktiven Setups von brewdb übernehmen. Ändert sich nichts, passiert nichts.
void syncGuide(const StatusSnapshot& snap) {
  if (snap.timerRunning || snap.teachPhase != TeachPhase::Idle || !snap.setupId) return;
  bool guided;
  filter::Kind kind;
  filter::Recipe guide;
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!cfg_.enabled || !setup_.known || !setup_.kindKnown || setup_.setupId != snap.setupId || slot != snap.activeSlot + 1) return;
    guided = setup_.guided;
    kind = setup_.kind;
    guide = setup_.guide;
  }
  if (kind != snap.kind && !app().cmdSetKind(snap.activeSlot, kind)) return;
  if (guided) app().cmdFilterRecipe(snap.activeSlot, guide);
}

/// Gewicht des leeren Siebträgers mit dem eigenen Brühprofil abgleichen (portafilter_sync.h). Alle 500 ms aus loop().
void syncPortafilter(const StatusSnapshot& snap) {
  static pfsync::Sync sync;
  static bool loaded = false;
  static uint32_t weighedBefore = 0, stableMs = 0, sentMs = 0;
  static float lastG = NAN;
  if (snap.timerRunning || snap.teachPhase != TeachPhase::Idle || !snap.setupId) return;
  uint32_t recipe = 0;
  float profileG;
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!cfg_.enabled || !setup_.known || setup_.setupId != snap.setupId || slot != snap.activeSlot + 1) return;
    if (setup_.kind == filter::Kind::Espresso && setup_.recipeMine && !setup_.recipeElsewhere) recipe = setup_.recipeId;
    profileG = setup_.portafilterG;
  }
  if (!loaded) {
    loaded = true;
    Preferences p;
    if (p.begin("brewdb", true)) {
      pfsync::State s;
      if (p.getBytes("pfSync", &s, sizeof(s)) == sizeof(s)) sync.s = s;
      p.end();
    }
  }
  const uint32_t weighed = scale::portafilterWeighed();  // vor dem Gewicht lesen, es wird davor gespeichert
  const float deviceG = scale::config().portafilterG;
  if (!pfsync::same(deviceG, lastG)) {
    lastG = deviceG;
    stableMs = millis();
    sentMs = 0;
  }
  bool changed;
  const pfsync::Do todo = sync.step(recipe, profileG, deviceG, weighed != weighedBefore, changed);
  weighedBefore = weighed;
  if (changed) {
    Preferences p;
    p.begin("brewdb", false);
    p.putBytes("pfSync", &sync.s, sizeof(sync.s));
    p.end();
  }
  if (todo == pfsync::Do::Take) scale::setPortafilter(round1(profileG));
  if (todo != pfsync::Do::Send || millis() - stableMs < kPortafilterQuietMs || (sentMs && millis() - sentMs < kPortafilterRetryMs)) return;
  JsonDocument d;
  d["portafilter"] = round1(deviceG);
  d["of"] = recipe;
  if (!change(d, "/setup", 0, String(), true)) return;  // kein WLAN oder gerade beschäftigt: gleich noch einmal
  sync.sentG = round1(deviceG);
  sentMs = millis() | 1;
}

cfgsync::Settings deviceSettings(const StatusSnapshot& snap) {
  const scale::Config sc = scale::config();
  const machine::Config ma = machine::config();
  cfgsync::Settings s;
  s.scaleOn = sc.enabled;
  s.autoTare = sc.autoTare;
  s.scaleTimer = sc.syncTimer;
  s.grindTare = sc.grindTare;
  s.scale = cfgsync::bound(sc.boundAddr, sc.boundName);
  s.machineOn = ma.enabled;
  s.machineShot = ma.shotSource;
  s.machine = cfgsync::bound(ma.boundAddr, ma.boundName);
  s.lang = static_cast<uint8_t>(i18n::lang());
  s.screenOffMin = ui::screenOffMin();
  s.micGain = snap.micGain;
  return s;
}

/// Zurückgeholte Einstellungen anwenden und damit auch im Gerät speichern.
void applySettings(const cfgsync::Settings& s) {
  scale::Config sc = scale::config();
  sc.enabled = s.scaleOn;
  sc.autoTare = s.autoTare;
  sc.syncTimer = s.scaleTimer;
  sc.grindTare = s.grindTare;
  strlcpy(sc.boundAddr, s.scale.addr, sizeof(sc.boundAddr));
  strlcpy(sc.boundName, s.scale.name, sizeof(sc.boundName));
  scale::setConfig(sc);
  machine::Config ma = machine::config();
  ma.enabled = s.machineOn;
  ma.shotSource = s.machineShot;
  strlcpy(ma.boundAddr, s.machine.addr, sizeof(ma.boundAddr));
  strlcpy(ma.boundName, s.machine.name, sizeof(ma.boundName));
  machine::setConfig(ma);
  i18n::setLang(static_cast<i18n::Lang>(s.lang));
  ui::setScreenOffMin(s.screenOffMin);
  app().cmdSetMicGain(s.micGain);
}

/// Einstellungen sichern, nach dem Löschen zurückholen (settings_sync.h). Alle 500 ms aus loop().
void syncSettings(const StatusSnapshot& snap) {
  using Step = SettingsJob::Step;
  static bool loaded = false;
  static uint32_t synced = cfgsync::kNever, refused = 0, lastHash = 0, stableMs = 0;
  if (snap.timerRunning || snap.teachPhase != TeachPhase::Idle) return;
  char key[sizeof(brewdb::Config::key)];
  SettingsJob result;
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!cfg_.enabled || !cfg_.key[0]) return;
    strlcpy(key, cfg_.key, sizeof(key));
    if (settingsJob.done()) {
      result = settingsJob;
      settingsJob = SettingsJob{};
    }
  }
  Preferences p;
  if (!loaded) {
    loaded = true;
    if (p.begin("brewdb", true)) {
      synced = p.getUInt("cfgSync", cfgsync::kNever);
      p.end();
    }
  }
  cfgsync::Settings now = deviceSettings(snap);
  if (result.step == Step::Refused) refused = result.hash;
  if (result.step == Step::Loaded || result.step == Step::Sent) {
    if (result.found && result.step == Step::Loaded) {
      const cfgsync::Settings merged = cfgsync::merge(now, result.data, factorySettings());
      if (cfgsync::hashOf(merged, key) != cfgsync::hashOf(now, key)) {
        applySettings(merged);
        now = merged;
        Serial.println("[brewdb] Einstellungen zurückgeholt");
        std::lock_guard<std::mutex> lock(mtx);
        jobResult = TR("Einstellungen von Open Coffee Lab zurückgeholt", "Settings restored from Open Coffee Lab", "Réglages restaurés depuis Open Coffee Lab", "Ajustes recuperados de Open Coffee Lab", "Impostazioni ripristinate da Open Coffee Lab");
        jobOk = true;
        ++jobSeq;
      }
    }
    synced = result.step == Step::Sent ? result.hash : cfgsync::kLoaded;  // erst anwenden, dann merken: Fällt dazwischen der Strom aus, holt das Gerät sie noch einmal
    p.begin("brewdb", false);
    p.putUInt("cfgSync", synced);
    p.end();
  }
  const uint32_t hash = cfgsync::hashOf(now, key);
  if (hash != lastHash) {
    lastHash = hash;
    stableMs = millis();
  }
  const cfgsync::Do todo = cfgsync::decide(synced, hash, refused);
  if (todo == cfgsync::Do::Send && millis() - stableMs < kSettingsQuietMs) return;
  std::lock_guard<std::mutex> lock(mtx);
  if (strcmp(key, cfg_.key) != 0 || settingsJob.done()) return;  // Schlüssel geändert oder gerade fertig geworden: nächste Runde
  settingsJob = SettingsJob{};
  if (todo != cfgsync::Do::Nothing) {
    settingsJob.step = todo == cfgsync::Do::Load ? Step::Load : Step::Send;
    settingsJob.data = now;
    settingsJob.hash = hash;
  }
  settingsWanted = todo != cfgsync::Do::Nothing;
}

}  // namespace

namespace brewdb {

void begin() {
  Preferences p;
  if (p.begin("brewdb", true)) {
    cfg_.enabled = p.getBool("on", false);
    p.getString("key", cfg_.key, sizeof(cfg_.key));
    imp.total = p.getUInt("impTotal", 0);
    imp.done = p.getUInt("impDone", 0);
    imp.skipped = p.getUInt("impSkip", 0);
    imp.running = imp.total > 0;
    p.end();
  }
  setupWanted = true;
  LittleFS.mkdir(kDir);
  uint32_t oldest, newest;
  waiting = scan(oldest, newest);
  nextNo = newest + 1;
  if (waiting) Serial.printf("[brewdb] %u Bezüge warten auf den Versand\n", (unsigned)waiting.load());
}

void loop() {
  // Erkennungsprofil gewechselt oder umbenannt: dessen Einstellung holen
  static uint32_t lastSlotMs = 0;
  static bool quiet = false;  ///< weder Bezug noch Einlernen: Eingelerntes darf übertragen werden
  if (!lastSlotMs || millis() - lastSlotMs >= 500) {
    lastSlotMs = millis();
    static StatusSnapshot snap;
    app().snapshot(snap);
    if (!snap.timerRunning && millis() - firmwareMs >= firmwareEveryMs) firmwareWanted = true;
    syncSlots(snap);
    syncGuide(snap);
    syncPortafilter(snap);
    syncSettings(snap);
    quiet = !snap.timerRunning && snap.teachPhase == TeachPhase::Idle;
    app().snapshot(snap);  // Platz und Name können sich gerade geändert haben
    std::lock_guard<std::mutex> lock(mtx);
    if (snap.activeSlot + 1 != slot || slotName != snap.profileName) {
      if (snap.activeSlot + 1 != slot) {  // bis brewdb antwortet, gilt nur, was am Gerät bekannt ist
        const uint8_t i = snap.activeSlot;
        brewdb::Setup n;
        n.setups = setup_.setups;
        for (size_t k = 0; k < cfg::kProfileSlots; ++k) {
          n.slotCoffee[k] = setup_.slotCoffee[k];
          n.slotSetup[k] = setup_.slotSetup[k];
        }
        n.coffee = n.slotCoffee[i];
        setup_ = n;
      }
      slot = snap.activeSlot + 1;
      slotName = snap.profileName;
      setupWanted = true;
      retryMs = 0;
    }
    if (!setup_.known) {
      setup_.setupId = snap.setupId;
      setup_.setupName = snap.setupId ? snap.profileName : "";
    }
  }
  const bool sounds = (soundsWanted || settingsWanted) && quiet;
  if (running || (!waiting && !testWanted && !setupWanted && !jobWaiting && !imp.running && !firmwareWanted && !sounds)) return;
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!cfg_.enabled || !cfg_.key[0]) return;
  }
  if (!testWanted && !jobWaiting && retryMs && millis() - lastTryMs < retryMs) return;
  // Die Zertifikatsprüfung braucht die Uhrzeit. Neben der La-Marzocco-Cloud wird es eng im Speicher.
  if (!net::connected() || time(nullptr) < cfg::kValidEpoch || machine::fetchingCloudToken() || machine::startingBackflush() || fwupdate::active()) return;
  if (!waiting && !testWanted && !setupWanted && !jobWaiting && !firmwareWanted && !sounds) {  // nur noch die SD-Karte: nicht während eines Bezugs lesen
    static StatusSnapshot snap;
    app().snapshot(snap);
    if (!snap.timerRunning) importNext();
    if (!waiting) return;
  }
  bool started = true;
  {
    std::lock_guard<std::mutex> lock(mtx);
    running = true;  // ein wartender Task macht damit weiter
    if (!taskAlive) {
      started = xTaskCreatePinnedToCore(task, "brewdb", kStack, nullptr, 1, nullptr, 0) == pdPASS;
      taskAlive = started;
    }
  }
  if (!started) {
    running = false;
    testWanted = false;
    dropJob();
    state = State::NoMemory;
    retryMs = kRetryMinMs;
    lastTryMs = millis();
  }
}

Config config() {
  std::lock_guard<std::mutex> lock(mtx);
  return cfg_;
}

void setConfig(const Config& c) {
  {
    std::lock_guard<std::mutex> lock(mtx);
    cfg_ = c;
    setup_ = Setup{};
    adoptSlot = 0;
    soundJob = SoundJob{};
    settingsJob = SettingsJob{};
    ++generation;
  }
  goneSlots = 0;
  for (auto& s : soundStates) s = 0;
  setupWanted = true;
  state = State::Idle;
  retryMs = 0;
  saveConfig(c);
}

void saveConfig(const Config& c) {
  Preferences p;
  p.begin("brewdb", false);
  p.putBool("on", c.enabled);
  p.putString("key", c.key);
  p.end();
}

bool validKey(const char* key) {
  const size_t n = strlen(key);
  if (n < 24 || n >= sizeof(Config::key) || strncmp(key, "bdb_", 4) != 0) return false;
  return std::all_of(key, key + n, [](char ch) { return isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-'; });
}

void add(const ShotRecord& rec, const shotlog::ShotInfo& info, const shotlog::Point* pts, size_t n) {
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!cfg_.enabled || !cfg_.key[0]) return;
  }
  String id;
  if (rec.endEpoch > cfg::kValidEpoch) {
    struct tm t;
    localtime_r(&rec.endEpoch, &t);
    id = shotId(t);
  } else {
    char r[32];
    snprintf(r, sizeof(r), "ct-%06lx-%08lx", (unsigned long)(ESP.getEfuseMac() >> 24) & 0xFFFFFF, (unsigned long)esp_random());
    id = r;
  }
  enqueue(id, slot, rec.endEpoch, rec.durationMs, rec.kind, rec.doseG, rec.weightG, isnan(info.coffeeTarget) ? info.coffeeTemp : info.coffeeTarget,
          rec.grindMs, info.machine, pts, n);
}

size_t startImport() {
  const Config c = config();
  if (!c.enabled || !c.key[0] || !shotlog::check()) return 0;
  if (imp.running) return imp.total;
  imp = Import{};
  imp.total = shotlog::count();
  imp.running = imp.total > 0;
  saveImport();
  return imp.total;
}

void stopImport() {
  imp.running = false;
  saveImport();
}

Import importStatus() { return imp; }

Setup setup() {
  std::lock_guard<std::mutex> lock(mtx);
  return setup_;
}

void refresh() {
  if (state == State::Ok && millis() - setupMs > 60000) {
    setupMs = millis();
    setupWanted = true;
  }
}

void keepWarm() {
  warmMs = millis();
  // Noch keine Verbindung: die Einstellung zu lesen baut sie nebenbei auf
  if (!linkOpen && !running && state == State::Ok && millis() - lastTryMs > 5000) setupWanted = true;
}

ChoiceList choices() {
  std::lock_guard<std::mutex> lock(mtx);
  return list_;
}

void choicesState(ListKind& kind, bool& loading, uint32_t& seq) {
  std::lock_guard<std::mutex> lock(mtx);
  kind = list_.kind;
  loading = list_.loading;
  seq = list_.seq;
}

bool loadRecipes() {
  Job j;
  j.kind = Job::Kind::List;
  j.list = ListKind::Recipes;
  j.path = String("/recipes?method=") + methodName(setup().kind);
  return startJob(j);
}

bool searchCoffees(const String& text) {
  Job j;
  j.kind = Job::Kind::List;
  j.list = ListKind::Coffees;
  j.path = "/coffees?q=" + urlEncode(text);
  return startJob(j);
}

bool chooseRecipe(uint32_t id) {
  JsonDocument d;
  d["recipe"] = id;
  return change(d);
}

bool chooseCoffee(uint32_t id) {
  JsonDocument d;
  d["coffee"] = id;
  return change(d);
}

SetupChoice chooseSetup(uint32_t id, int into) {
  static SlotSummary list[cfg::kProfileSlots];
  uint8_t active = 0;
  app().slots(list, active);
  const Setup s = setup();
  String name;
  for (const Gear& g : s.setups) {
    if (g.id == id) name = g.name;
  }
  if (name.isEmpty()) return SetupChoice::Busy;
  slotpick::Slot slots[cfg::kProfileSlots];
  fillSlots(slots, list);
  slotpick::Pick p = slotpick::pick(slots, cfg::kProfileSlots, active, id);
  const bool clear = into >= 0 && into < static_cast<int>(cfg::kProfileSlots) && (p.slot < 0 || p.assign);
  if (clear) p = {into, true};
  if (p.slot < 0) return SetupChoice::Full;
  if (!p.assign) {
    std::lock_guard<std::mutex> lock(mtx);
    adoptSlot = p.slot + 1;  // loop() wechselt und benennt
    adoptId = id;
    adoptName = name;
    adoptClear = false;
    return SetupChoice::Switched;
  }
  JsonDocument d;
  d["setup"] = id;
  d["name"] = name;
  if (!change(d, "/setup", p.slot + 1, name, false, clear)) return SetupChoice::Busy;
  goneSlots &= ~(1u << p.slot);  // der Platz ist wieder vergeben
  return SetupChoice::Assigning;
}

soundsync::State soundState(uint8_t slot) {
  return slot < cfg::kProfileSlots ? static_cast<soundsync::State>(soundStates[slot].load()) : soundsync::State::Unknown;
}

static bool startSounds(SoundJob::Mode mode, uint32_t setupId) {
  if (!setupId || !net::connected() || !app().idle()) return false;
  std::lock_guard<std::mutex> lock(mtx);
  if (!cfg_.enabled || !cfg_.key[0] || soundJob.mode != SoundJob::Mode::None) return false;
  soundJob = {mode, setupId};
  soundsWanted = true;
  retryMs = 0;
  return true;
}
bool loadSounds(uint32_t setupId) { return startSounds(SoundJob::Mode::Load, setupId); }
bool saveSounds(uint32_t setupId) { return startSounds(SoundJob::Mode::Save, setupId); }

String commaGrind(const String& grind) {
  String out = grind;
  const int n = out.length();
  const auto digit = [&](int i) { return i >= 0 && i < n && isdigit(static_cast<unsigned char>(grind[i])); };
  for (int i = 0; i < n; ++i) {
    if (grind[i] != '.' || !digit(i - 1) || !digit(i + 1)) continue;
    // Nur eine einzelne Dezimalzahl: bei "2.5.1" (Umdrehung.Zahl.Klick) sind die Punkte keine Kommas
    int a = i - 1, b = i + 1;
    while (digit(a)) --a;
    while (digit(b)) ++b;
    if ((a >= 0 && grind[a] == '.') || (b < n && grind[b] == '.')) continue;
    out.setCharAt(i, ',');
  }
  return out;
}

bool setGrind(const String& grind) {
  JsonDocument d;
  d["grind"] = commaGrind(grind);
  return change(d);
}

bool setGrindTime(float seconds) {
  JsonDocument d;
  if (isnan(seconds)) d["grind_time"] = nullptr;
  else d["grind_time"] = round2(seconds);
  return change(d);
}

bool saveGrind() {
  JsonDocument d;
  d["save_grind"] = true;
  return change(d);
}

bool saveShot(const char* stamp) {
  struct tm t;
  if (!parseStamp(stamp, t)) return false;
  JsonDocument d;
  d["save_shot"] = shotId(t);
  return change(d);
}

bool createRecipe(const Draft& r) {
  JsonDocument d;
  const auto put = [&](const char* key, float v) {
    if (isnan(v)) d[key] = nullptr;  // ausdrücklich leer, nicht aus der Vorlage
    else d[key] = round1(v);
  };
  if (r.copyOf) d["copy"] = r.copyOf;
  d["coffee"] = r.coffeeId;
  d["title"] = r.title;
  d["grind"] = commaGrind(r.grind);
  put("dose", r.doseG);
  if (r.kind == filter::Kind::Espresso) {
    put("yield", r.yieldG);
  } else {
    put("water", r.yieldG);
    put("bloom_water", r.pour.bloomG);
    put("bloom_time", r.pour.bloomS);
    put("pours", r.pour.pours);
    if (r.kind == filter::Kind::Timed) put("press_time", r.pour.pressS);
    else if (!isnan(r.pour.rateGs)) put("pour_rate", r.pour.rateGs);
  }
  put("time", r.timeS);
  if (isnan(r.grindTimeS)) d["grind_time"] = nullptr;
  else d["grind_time"] = round2(r.grindTimeS);
  return change(d, "/recipes");
}

bool lastOk() { return jobOk; }

bool working() { return jobWaiting || jobBusy; }

String result(uint32_t& seq) {
  std::lock_guard<std::mutex> lock(mtx);
  seq = jobSeq;
  return jobResult;
}

void test() { testWanted = true; }

bool busy() { return running || testWanted; }
size_t pending() { return waiting; }

String stateText() {
  const Config c = config();
  if (!c.key[0]) return TR("Kein Schlüssel eingetragen", "No key entered", "Aucune clé saisie", "Sin clave", "Nessuna chiave inserita");
  if (!c.enabled) return TR("ausgeschaltet", "switched off", "désactivé", "desactivado", "disattivato");
  if (running) return TR("wird gesendet …", "sending …", "envoi …", "enviando …", "invio …");
  switch (state.load()) {
    case State::Idle: break;
    case State::Ok: {
      std::lock_guard<std::mutex> lock(mtx);
      if (!setup_.known) return TR("verbunden", "connected", "connecté", "conectado", "connesso");
      if (setup_.coffee.isEmpty()) return TR("verbunden, auf Open Coffee Lab ist noch kein Kaffee eingestellt", "connected, no coffee selected on Open Coffee Lab yet", "connecté, aucun café choisi sur Open Coffee Lab", "conectado, aún sin café elegido en Open Coffee Lab", "connesso, nessun caffè scelto su Open Coffee Lab");
      return String(TR("verbunden, Kaffee: ", "connected, coffee: ", "connecté, café : ", "conectado, café: ", "connesso, caffè: ")) + setup_.coffee;
    }
    case State::BadKey: return TR("Schlüssel ungültig oder widerrufen", "Key invalid or revoked", "Clé invalide ou révoquée", "Clave no válida o revocada", "Chiave non valida o revocata");
    case State::Blocked: return TR("Das Konto auf Open Coffee Lab ist nicht freigeschaltet", "The Open Coffee Lab account is not active", "Le compte Open Coffee Lab n’est pas actif", "La cuenta de Open Coffee Lab no está activa", "L’account Open Coffee Lab non è attivo");
    case State::Network: return TR("opencoffeelab.com nicht erreichbar, neuer Versuch folgt", "opencoffeelab.com not reachable, will retry", "opencoffeelab.com injoignable, nouvel essai à suivre", "opencoffeelab.com no accesible, se reintentará", "opencoffeelab.com non raggiungibile, nuovo tentativo a breve");
    case State::Server: return String(TR("Fehler am Server, neuer Versuch folgt", "Server error, will retry", "Erreur du serveur, nouvel essai à suivre", "Error del servidor, se reintentará", "Errore del server, nuovo tentativo a breve")) + " (HTTP " + httpCode.load() + ")";
    case State::NoMemory: return TR("Zu wenig Speicher, neuer Versuch folgt", "Not enough memory, will retry", "Mémoire insuffisante, nouvel essai à suivre", "Memoria insuficiente, se reintentará", "Memoria insufficiente, nuovo tentativo a breve");
  }
  if (!net::connected()) return TR("wartet auf WLAN", "waiting for Wi-Fi", "en attente du Wi-Fi", "esperando Wi-Fi", "in attesa del Wi-Fi");
  return TR("bereit", "ready", "prêt", "listo", "pronto");
}

}  // namespace brewdb
