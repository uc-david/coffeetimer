// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file brewdb.cpp
 * @brief Warteschlange und Versand an brewdb.coffee (siehe brewdb.h).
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
#include "i18n.h"
#include "lm_cloud.h"
#include "machine.h"
#include "net_manager.h"

namespace {

constexpr const char* kUrl = "https://brewdb.coffee/api/v1";
constexpr const char* kDir = "/brewdb";
constexpr size_t kMaxQueue = 50;           ///< danach fällt der älteste Bezug weg
constexpr size_t kMaxPoints = 300;         ///< mehr Punkte speichert brewdb nicht
constexpr uint32_t kStack = 12288;
constexpr uint32_t kRetryMinMs = 60000;    ///< Pause nach einem Fehler, verdoppelt sich …
constexpr uint32_t kRetryMaxMs = 1800000;  ///< … bis höchstens 30 min

enum class State : uint8_t { Idle, Ok, BadKey, Blocked, Network, Server, NoMemory };

std::mutex mtx;  ///< schützt cfg und coffee
brewdb::Config cfg_;
String coffee;   ///< auf brewdb eingestellter Kaffee (aus der letzten Antwort)

std::atomic<State> state{State::Idle};
std::atomic<int> httpCode{0};
std::atomic<bool> running{false};
std::atomic<bool> testWanted{false};
std::atomic<size_t> waiting{0};
std::atomic<uint32_t> sentCount{0};
/// Zählt bei jeder Änderung der Einstellungen: Antworten auf einen alten Schlüssel zählen nicht mehr.
std::atomic<uint32_t> generation{0};
std::atomic<uint32_t> retryMs{0};    ///< Pause bis zum nächsten Versuch, 0 = sofort
std::atomic<uint32_t> lastTryMs{0};
uint32_t nextNo = 1;                 ///< nur im loop-Task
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

/// Eine Anfrage. @return HTTP-Code (negativ: keine Verbindung)
int request(const char* key, const char* path, const String* body, JsonDocument& answer) {
  lmcloud::tlsInPsram();
  WiFiClientSecure tls;
  tls.useBuiltinCACertBundle();  // Zertifikat wirklich prüfen, sonst ginge der Schlüssel an jeden
  HTTPClient http;
  http.setConnectTimeout(10000);
  http.setTimeout(15000);
  http.useHTTP10(true);  // keine Chunked-Antwort
  http.setUserAgent("CoffeeTimer/1");
  if (!http.begin(tls, String(kUrl) + path)) return HTTPC_ERROR_CONNECTION_REFUSED;
  http.addHeader("Authorization", String("Bearer ") + key);
  http.addHeader("Accept", "application/json");
  int code;
  if (body) {
    http.addHeader("Content-Type", "application/json");
    code = http.POST(*body);
  } else {
    code = http.GET();
  }
  if (code > 0 && deserializeJson(answer, http.getString())) answer.clear();
  http.end();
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

void work() {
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
  const auto good = [&](const JsonDocument& a) {
    if (gen != generation) return;
    retryMs = 0;
    state = State::Ok;
    std::lock_guard<std::mutex> lock(mtx);
    coffee = a["coffee"] | "";
  };

  if (testWanted.exchange(false)) {
    JsonDocument a;
    const int code = request(c.key, "/me", nullptr, a);
    if (code != 200 || !(a["ok"] | false)) return fail(judge(code, a), code);
    good(a);
  }
  uint32_t oldest, newest;
  while (gen == generation && net::connected() && scan(oldest, newest)) {
    const String path = pathOf(oldest);
    File f = LittleFS.open(path, "r");
    const String body = f ? f.readString() : String();
    f.close();
    JsonDocument a;
    const int code = body.length() ? request(c.key, "/shots", &body, a) : 0;
    // 200 = war schon da. 400/413 = Datei unbrauchbar, würde die Schlange für immer aufhalten.
    const bool ok = (code == 200 || code == 201) && (a["ok"] | false);
    const bool useless = !body.length() || (fromApi(a) && (code == 400 || code == 413));
    if (!ok && !useless) return fail(judge(code, a), code);
    LittleFS.remove(path);
    if (waiting) --waiting;
    if (ok) {
      ++sentCount;
      if (code == 201) {
        good(a);
      } else if (gen == generation) {  // war schon da: Verbindung steht trotzdem
        retryMs = 0;
        state = State::Ok;
      }
      Serial.printf("[brewdb] Bezug %lu gesendet\n", (unsigned long)oldest);
    } else {
      Serial.printf("[brewdb] Bezug %lu verworfen (HTTP %d)\n", (unsigned long)oldest, code);
    }
  }
}

/// Bezug als Datei in die Warteschlange legen. @return false bei Schreibfehler
bool enqueue(const String& id, uint32_t ended, uint32_t durationMs, float dose, float yield, float temp, const char* machineName,
             const shotlog::Point* pts, size_t n) {
  JsonDocument doc;
  doc["id"] = id;
  if (ended) doc["ended"] = ended;
  doc["duration_ms"] = durationMs;
  if (!isnan(dose)) doc["dose_g"] = round1(dose);
  if (!isnan(yield)) doc["yield_g"] = round1(yield);
  if (!isnan(temp)) doc["temp_c"] = round1(temp);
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
  std::unique_ptr<shotlog::Entry> e(new shotlog::Entry);
  struct tm t = {};
  const bool ok = shotlog::list(count - 1 - imp.done, e.get(), 1) == 1 && !isnan(e->durationS) &&
                  sscanf(e->stamp, "%d-%d-%d %d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) == 6;
  if (ok) {
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    const String id = shotId(t);
    t.tm_isdst = -1;
    const time_t ended = mktime(&t);
    constexpr size_t kRead = 2 * kMaxPoints;  // readCurve() dünnt auf mindestens die Hälfte aus
    std::unique_ptr<shotlog::Point[]> pts(new (std::nothrow) shotlog::Point[kRead]);
    const size_t n = pts ? shotlog::readCurve(e->curve, pts.get(), kRead) : 0;
    if (!enqueue(id, ended, lroundf(e->durationS * 1000.0f), e->doseG, e->yieldG,
                 isnan(e->coffeeTarget) ? e->coffeeTemp : e->coffeeTarget, e->machine, pts.get(), n)) {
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
  work();
  lastTryMs = millis();
  running = false;
  vTaskDelete(nullptr);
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
  LittleFS.mkdir(kDir);
  uint32_t oldest, newest;
  waiting = scan(oldest, newest);
  nextNo = newest + 1;
  if (waiting) Serial.printf("[brewdb] %u Bezüge warten auf den Versand\n", (unsigned)waiting.load());
}

void loop() {
  if (running || (!waiting && !testWanted && !imp.running)) return;
  {
    std::lock_guard<std::mutex> lock(mtx);
    if (!cfg_.enabled || !cfg_.key[0]) return;
  }
  if (!testWanted && retryMs && millis() - lastTryMs < retryMs) return;
  // Die Zertifikatsprüfung braucht die Uhrzeit. Neben der La-Marzocco-Cloud wird es eng im Speicher.
  if (!net::connected() || time(nullptr) < cfg::kValidEpoch || machine::fetchingCloudToken() || machine::startingBackflush()) return;
  if (!waiting && !testWanted) {  // nur noch die SD-Karte: nicht während eines Bezugs lesen
    static StatusSnapshot snap;
    app().snapshot(snap);
    if (!snap.timerRunning) importNext();
    if (!waiting) return;
  }
  running = true;
  if (xTaskCreatePinnedToCore(task, "brewdb", kStack, nullptr, 1, nullptr, 0) != pdPASS) {
    running = false;
    testWanted = false;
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
    coffee = "";
    ++generation;
  }
  state = State::Idle;
  retryMs = 0;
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
  enqueue(id, rec.endEpoch, rec.durationMs, rec.doseG, rec.weightG, isnan(info.coffeeTarget) ? info.coffeeTemp : info.coffeeTarget,
          info.machine, pts, n);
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
      if (coffee.isEmpty()) return TR("verbunden, auf brewdb ist noch kein Kaffee eingestellt", "connected, no coffee selected on brewdb yet", "connecté, aucun café choisi sur brewdb", "conectado, aún sin café elegido en brewdb", "connesso, nessun caffè scelto su brewdb");
      return String(TR("verbunden, Kaffee: ", "connected, coffee: ", "connecté, café : ", "conectado, café: ", "connesso, caffè: ")) + coffee;
    }
    case State::BadKey: return TR("Schlüssel ungültig oder widerrufen", "Key invalid or revoked", "Clé invalide ou révoquée", "Clave no válida o revocada", "Chiave non valida o revocata");
    case State::Blocked: return TR("Das Konto auf brewdb ist nicht freigeschaltet", "The brewdb account is not active", "Le compte brewdb n’est pas actif", "La cuenta de brewdb no está activa", "L’account brewdb non è attivo");
    case State::Network: return TR("brewdb.coffee nicht erreichbar, neuer Versuch folgt", "brewdb.coffee not reachable, will retry", "brewdb.coffee injoignable, nouvel essai à suivre", "brewdb.coffee no accesible, se reintentará", "brewdb.coffee non raggiungibile, nuovo tentativo a breve");
    case State::Server: return String(TR("Fehler am Server, neuer Versuch folgt", "Server error, will retry", "Erreur du serveur, nouvel essai à suivre", "Error del servidor, se reintentará", "Errore del server, nuovo tentativo a breve")) + " (HTTP " + httpCode.load() + ")";
    case State::NoMemory: return TR("Zu wenig Speicher, neuer Versuch folgt", "Not enough memory, will retry", "Mémoire insuffisante, nouvel essai à suivre", "Memoria insuficiente, se reintentará", "Memoria insufficiente, nuovo tentativo a breve");
  }
  if (!net::connected()) return TR("wartet auf WLAN", "waiting for Wi-Fi", "en attente du Wi-Fi", "esperando Wi-Fi", "in attesa del Wi-Fi");
  return TR("bereit", "ready", "prêt", "listo", "pronto");
}

}  // namespace brewdb
