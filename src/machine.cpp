// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file machine.cpp
 * @brief Anbindung von La-Marzocco-Maschinen über Bluetooth (NimBLE).
 *
 * Protokoll (nachimplementiert nach pylamarzocco, MIT-Lizenz):
 *  - Anmelden: Token (UTF-8, ohne Abschluss) auf 0d0b… schreiben, danach liest
 *    sich dort 0x01, wenn er stimmt.
 *  - Lesen: Name des Werts mit abschließendem '\0' auf 0a0b… schreiben, dann
 *    0a0b… lesen -> JSON (z. B. "boilers", "machineMode", "tankStatus").
 *  - Befehle: {"name": …, "parameter": {…}} mit '\0' auf 0b0b… schreiben, dann
 *    0b0b… lesen -> {"id": …, "message": …, "status": …}.
 *  - Token lesen: 0c0b… (nur im Pairing-Modus der Maschine).
 *  - Bezugsmeldungen: Notifications auf 0e0b…, je ein kleines JSON-Objekt, z. B.
 *    {"BrewingStartedGroup1DoseIndex":"DoseA"},
 *    {"BrewingUpdateGroup1Time":12.3,"BrewingUpdateGroup1Ev":true},
 *    {"BrewingStoppedGroup1Time":27.4}, {"CoffeeBoiler1UpdateTemperature":93.1}.
 *    Direkt nach dem Abonnieren wiederholt die Maschine ihre letzte Meldung
 *    (kann Stunden alt sein) – die wird verworfen.
 */
#include "machine.h"
#include "i18n.h"

#include <ArduinoJson.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <WiFi.h>
#include <freertos/queue.h>
#include <math.h>

#include <atomic>

#include "ble_bus.h"
#include "lm_cloud.h"

namespace {

// --- Protokoll -------------------------------------------------------------------
const NimBLEUUID kReadUuid("0a0b7847-e12b-09a8-b04b-8e0922a9abab");
const NimBLEUUID kWriteUuid("0b0b7847-e12b-09a8-b04b-8e0922a9abab");
const NimBLEUUID kTokenUuid("0c0b7847-e12b-09a8-b04b-8e0922a9abab");
const NimBLEUUID kAuthUuid("0d0b7847-e12b-09a8-b04b-8e0922a9abab");
const NimBLEUUID kShotUuid("0e0b7847-e12b-09a8-b04b-8e0922a9abab");

/// Namensanfänge der Maschinen mit Bluetooth.
const char* const kNamePrefixes[] = {"MICRA", "MINI", "LINEA", "GS3"};

/// Dampfstufen der Micra / Mini R als Soll-Temperatur (wie in der App).
constexpr float kSteamLevelTemp[] = {126.0f, 128.0f, 131.0f};

// --- Zeitverhalten ----------------------------------------------------------------
constexpr uint32_t kScanSeconds = 4;       ///< Dauer eines Suchlaufs
constexpr uint32_t kSearchSeconds = 5;     ///< vom Benutzer gestartete Suche
constexpr uint32_t kRetryMs = 3000;        ///< Pause zwischen Verbindungsversuchen
constexpr uint32_t kAuthRetryMs = 30000;   ///< nach falschem Token seltener versuchen
/// Nach so vielen Ablehnungen in Folge nur noch selten versuchen (wie pylamarzocco: 3).
constexpr uint32_t kMaxAuthFailures = 3;
constexpr uint32_t kAuthGiveUpMs = 2 * 60 * 1000;
constexpr uint32_t kPollMs = 10000;        ///< Zustand (Kessel, Modus, Tank) so oft lesen
/// Nach einem Befehl meldet die Maschine den neuen Zustand oft erst nach ein paar
/// Sekunden: so lange schneller nachfragen, damit die Anzeige sofort folgt.
constexpr uint32_t kFastPollMs = 1000;
constexpr uint32_t kFastPollWindowMs = 10000;
/// Token automatisch aus der Cloud höchstens so oft holen (abgelehnt bzw. fehlt).
constexpr uint32_t kCloudRetryMs = 15 * 60 * 1000;
/// Stack des Cloud-Tasks (TLS-Verbindung); nur während der Abfrage belegt.
constexpr uint32_t kCloudStack = 10240;
/// Kommt während eines Bezugs so lange keine Meldung, gilt er als beendet.
constexpr uint32_t kBrewTimeoutMs = 60000;
constexpr size_t kMaxFound = 8;

// --- Zustand (von mehreren Tasks genutzt, geschützt durch mux) ---------------------
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
machine::Config cfg;
machine::Status st;
std::atomic<machine::State> state{machine::State::Off};
QueueHandle_t events = nullptr;  ///< machine::Event für die App

machine::Found foundList[kMaxFound];
size_t foundCount = 0;
std::atomic<bool> searchRequested{false};
std::atomic<bool> searchRunning{false};
std::atomic<bool> reconnectRequested{false};
std::atomic<bool> tokenRequested{false};
std::atomic<bool> configChanged{false};  ///< z. B. neuer Token -> sofort neu versuchen
std::atomic<bool> cloudRequested{false};  ///< Token aus der Cloud holen (vom Benutzer)
std::atomic<bool> cloudRunning{false};    ///< Cloud-Task läuft
std::atomic<bool> backflushRequested{false};  ///< Rückspülen über die Cloud starten (vom Benutzer)
std::atomic<bool> backflushJob{false};        ///< laufender Cloud-Task startet das Rückspülen
std::atomic<bool> cloudLoginBad{false};   ///< E-Mail/Passwort falsch -> nicht automatisch wiederholen
uint32_t lastCloudMs = 0;                 ///< letzter Cloud-Versuch (nur Maschinen-Task)
uint32_t cloudFetches = 0;                ///< Diagnose: erneuerte Tokens
char seenName[machine::kNameLen] = "";    ///< zuletzt gefundene Maschine (unter mux)
char result[112] = "";                    ///< Rückmeldung des letzten Befehls

// Vorgemerkte Befehle (Bits) und ihre Werte
enum : uint8_t { kCmdPower = 1, kCmdSteam = 2, kCmdCoffee = 4, kCmdSteamLevel = 8, kCmdStandby = 16 };
std::atomic<uint8_t> pendingCmds{0};
bool wantPower = false, wantSteam = false, wantStandby = false, wantAfterBrew = true;
float wantCoffee = 93.0f;
uint8_t wantLevel = 1;
uint16_t wantMinutes = 30;

// Diagnose
uint32_t notifyCount = 0, invalidCount = 0, shotCount = 0, authFailures = 0;
char lastNotify[96] = "";
char authInfo[96] = "";  ///< Ablauf der letzten Anmeldung (Schreiben, MTU, Antwort der Maschine)

// --- Bezug aus den Meldungen ableiten (nur im Bluetooth-Callback, unter mux) ---
/// Zusammengeführte Felder der Meldungen seit Bezugsbeginn (wie pylamarzocco).
struct Brew {
  bool started = false;      ///< BrewingStartedGroup1DoseIndex
  int8_t ev = -1;            ///< BrewingUpdateGroup1Ev (Brühventil), -1 = unbekannt
  bool backflush = false;
  float time = NAN;          ///< BrewingUpdateGroup1Time
  bool stopped = false;      ///< eines der BrewingStopped…-Felder
  float stoppedTime = NAN;
  bool flushed = false;      ///< FlushStopped…
};
Brew brew;
bool active = false;          ///< Bezug läuft (Start an die App gemeldet)
uint32_t activeStartMs = 0;
uint32_t lastNotifyMs = 0;
bool replayPending = false;   ///< erste Meldung nach dem Abonnieren verwerfen

// --- Nur im Maschinen-Task ----------------------------------------------------------
Preferences prefs;
NimBLEClient* client = nullptr;
NimBLERemoteCharacteristic* readChr = nullptr;
NimBLERemoteCharacteristic* writeChr = nullptr;
NimBLERemoteCharacteristic* shotChr = nullptr;
uint32_t lastPollMs = 0;
uint32_t fastPollUntilMs = 0;  ///< bis dahin alle kFastPollMs abfragen (nach einem Befehl)
uint32_t authFailedAtMs = 0;
uint32_t authFailStreak = 0;  ///< Ablehnungen in Folge (seit letztem Erfolg bzw. neuem Token)
TaskHandle_t task = nullptr;  ///< erst angelegt, wenn die Maschine eingeschaltet wird
std::atomic<bool> shotSubscribed{false};  ///< Bezugsmeldungen abonniert (von der App gelesen)

template <size_t N>
void copyStr(char (&dst)[N], const char* src) {
  strlcpy(dst, src ? src : "", N);
}

void setResult(const char* text) {
  portENTER_CRITICAL(&mux);
  copyStr(result, text);
  portEXIT_CRITICAL(&mux);
  Serial.printf("[machine] %s\n", text);
}

bool isMachineName(String name) {
  name.toUpperCase();
  for (const char* prefix : kNamePrefixes) {
    if (name.startsWith(prefix)) return true;
  }
  return false;
}

machine::Mode parseMode(const char* m) {
  if (!m) return machine::Mode::Unknown;
  if (!strcmp(m, "BrewingMode")) return machine::Mode::On;
  if (!strcmp(m, "EcoMode")) return machine::Mode::Eco;
  if (!strcmp(m, "StandBy")) return machine::Mode::Standby;
  return machine::Mode::Unknown;
}

/// Wahrheitswert, den die Maschine als JSON-Bool oder als Text schickt.
bool parseBool(JsonVariantConst v) {
  if (v.is<bool>()) return v.as<bool>();
  const char* s = v.as<const char*>();
  return s && !strcasecmp(s, "true");
}

/// Zahl, die als JSON-Zahl oder Text kommen kann; NAN = keine gültige Zahl.
float parseNumber(JsonVariantConst v) {
  if (v.is<float>()) return v.as<float>();
  const char* s = v.as<const char*>();
  if (!s) return NAN;
  char* end = nullptr;
  const float f = strtof(s, &end);
  return end != s && *end == '\0' ? f : NAN;
}

/// Ereignisse werden unter mux gesammelt und erst danach in die Warteschlange gelegt
/// (keine Queue-Aufrufe innerhalb des kritischen Abschnitts).
machine::Event outbox[4];
size_t outboxCount = 0;

void pushEvent(bool started, uint32_t atMs, bool flush) {
  if (outboxCount < sizeof(outbox) / sizeof(outbox[0])) outbox[outboxCount++] = {started, atMs, flush};
}

/// Gesammelte Ereignisse an die App übergeben (außerhalb von mux aufrufen).
void flushEvents() {
  machine::Event out[sizeof(outbox) / sizeof(outbox[0])];
  portENTER_CRITICAL(&mux);
  const size_t n = outboxCount;
  memcpy(out, outbox, sizeof(machine::Event) * n);
  outboxCount = 0;
  portEXIT_CRITICAL(&mux);
  for (size_t i = 0; i < n; ++i) {
    if (events) xQueueSend(events, &out[i], 0);  // voll -> verwerfen (App holt alle 32 ms ab)
  }
}

/// Bezug beenden (unter mux). endMs: Ende laut Maschine bzw. letzte Meldung.
void endBrewLocked(uint32_t endMs, bool flush) {
  if (active) {
    pushEvent(false, endMs, flush || brew.backflush);
    if (!flush && !brew.backflush) ++shotCount;
  }
  active = false;
  st.brewing = st.backflush = false;
  brew = Brew{};
}

/// Wertet die Bezugsfelder einer Meldung aus (unter mux).
void processBrewLocked(JsonObjectConst o, uint32_t now) {
  bool any = false;
  if (o["BrewingStartedGroup1DoseIndex"].is<const char*>()) {
    // Neuer Bezug oder Spülvorgang. Lief noch einer (Stopp-Meldung verloren), endet er hier.
    if (active) endBrewLocked(now, false);
    brew = Brew{};
    brew.started = any = true;
  }
  if (!o["BrewingUpdateGroup1Ev"].isNull()) {
    brew.ev = parseBool(o["BrewingUpdateGroup1Ev"]);
    any = true;
  }
  if (!o["BrewingUpdateGroup1Backflush"].isNull()) {
    brew.backflush = parseBool(o["BrewingUpdateGroup1Backflush"]);
    any = true;
  }
  if (!o["BrewingUpdateGroup1Time"].isNull()) {
    const float t = parseNumber(o["BrewingUpdateGroup1Time"]);
    if (!isnan(t)) {
      brew.time = t;
      any = true;
    }
  }
  for (const char* key : {"BrewingStoppedGroup1Time", "BrewingStoppedGroup1DoseIndex",
                          "BrewingStoppedGroup1StopType", "BrewingStoppedGroup1StopReason"}) {
    if (!o[key].isNull()) brew.stopped = any = true;
  }
  if (!o["BrewingStoppedGroup1Time"].isNull()) brew.stoppedTime = parseNumber(o["BrewingStoppedGroup1Time"]);
  if (!o["FlushStoppedGroup1Time"].isNull() || !o["FlushStoppedGroup1DoseIndex"].isNull()) brew.flushed = any = true;
  if (!any) return;

  // Zustand wie pylamarzocco: gestoppt > gespült > Rückspülen > Bezug
  if (brew.stopped || brew.ev == 0) {
    if (!isnan(brew.stoppedTime)) st.lastShotS = brew.stoppedTime;
    const uint32_t end = active && !isnan(brew.stoppedTime)
                             ? activeStartMs + static_cast<uint32_t>(brew.stoppedTime * 1000.0f)
                             : now;
    endBrewLocked(end, false);
  } else if (brew.flushed) {
    endBrewLocked(now, true);
  } else if (brew.backflush || brew.started || (brew.ev == 1 && !isnan(brew.time))) {
    if (!active) {
      // Start auf den Beginn zurückdatieren (Meldungen kommen nur verspätet an)
      const uint32_t back = isnan(brew.time) ? 0 : static_cast<uint32_t>(brew.time * 1000.0f);
      activeStartMs = now - back;
      active = true;
      pushEvent(true, activeStartMs, false);
    }
    st.brewing = true;
    st.backflush = brew.backflush;
  }
}

/// Bezugsmeldung der Maschine (NimBLE-Task).
void onShotNotify(NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
  size_t n = 0;
  while (n < len && data[n]) ++n;  // Text endet am ersten '\0'
  const uint32_t now = millis();

  JsonDocument doc;
  const bool ok = !deserializeJson(doc, reinterpret_cast<const char*>(data), n) && doc.is<JsonObject>();
  portENTER_CRITICAL(&mux);
  ++notifyCount;
  const size_t copy = n < sizeof(lastNotify) - 1 ? n : sizeof(lastNotify) - 1;
  memcpy(lastNotify, data, copy);
  lastNotify[copy] = '\0';
  if (replayPending) {
    replayPending = false;  // alte Meldung vom Abonnieren (auch wenn sie unlesbar ist)
  } else if (!ok) {
    ++invalidCount;
  } else {
    lastNotifyMs = now;
    JsonObjectConst o = doc.as<JsonObjectConst>();
    const float coffee = parseNumber(o["CoffeeBoiler1UpdateTemperature"]);
    const float steam = parseNumber(o["SteamBoilerUpdateTemperature"]);
    if (!isnan(coffee)) st.coffeeTemp = coffee;
    if (!isnan(steam)) st.steamTemp = steam;
    const machine::Mode m = parseMode(o["MachineMode"] | (const char*)nullptr);
    if (m != machine::Mode::Unknown) st.mode = m;
    processBrewLocked(o, now);
  }
  portEXIT_CRITICAL(&mux);
  flushEvents();
}

// --- Verbindung ---------------------------------------------------------------------

/// Sucht eine Characteristic in allen Services der verbundenen Maschine.
NimBLERemoteCharacteristic* findChar(const NimBLEUUID& uuid) {
  auto* services = blebus::services(client, false);
  if (!services) return nullptr;
  for (NimBLERemoteService* svc : *services) {
    if (NimBLERemoteCharacteristic* c = svc->getCharacteristic(uuid)) return c;
  }
  return nullptr;
}

/// Liest einen Text (bis zum ersten '\0') aus einer Characteristic.
bool readText(NimBLERemoteCharacteristic* chr, String& out) {
  if (!chr || !client || !client->isConnected()) return false;
  const auto v = chr->readValue();
  const char* p = reinterpret_cast<const char*>(v.data());
  size_t n = 0;
  while (n < v.length() && p[n]) ++n;
  out = String(p, n);
  return true;
}

/// Schreibt einen Text mit abschließendem '\0' (mit Bestätigung).
bool writeText(NimBLERemoteCharacteristic* chr, const String& text) {
  if (!chr || !client || !client->isConnected()) return false;
  return chr->writeValue(reinterpret_cast<const uint8_t*>(text.c_str()), text.length() + 1, true);
}

/// Liest einen Wert der Maschine als JSON ("boilers", "machineMode" …).
bool readSetting(const char* name, JsonDocument& doc) {
  String text;
  if (!writeText(readChr, name) || !readText(readChr, text)) return false;
  return !deserializeJson(doc, text);
}

/// Sendet einen Befehl und meldet das Ergebnis.
bool sendCommand(const char* label, const char* name, JsonDocument& param) {
  JsonDocument msg;
  msg["name"] = name;
  msg["parameter"] = param;
  String text;
  serializeJson(msg, text);
  String answer;
  if (!writeText(writeChr, text) || !readText(writeChr, answer)) {
    setResult((String(label) + TR(": keine Antwort", ": no response", " : pas de réponse", ": sin respuesta", ": nessuna risposta")).c_str());
    return false;
  }
  JsonDocument res;
  deserializeJson(res, answer);
  const char* status = res["status"] | "?";
  const bool ok = !strcasecmp(status, "success") || !strcasecmp(status, "ok");
  String text2 = String(label) + (ok ? TR(" – OK", " – OK", " – OK", " – OK", " – OK") : String(" – ") + status);
  const char* message = res["message"] | "";
  if (!ok && message[0]) text2 += String(" (") + message + ")";
  setResult(text2.c_str());
  return ok;
}

void disconnect() {
  shotSubscribed = false;
  readChr = writeChr = shotChr = nullptr;
  if (client && client->isConnected()) client->disconnect();
  portENTER_CRITICAL(&mux);
  // Lief ein Bezug, endet er mit der letzten Meldung.
  if (active) endBrewLocked(lastNotifyMs, false);
  st.mode = machine::Mode::Unknown;
  st.coffeeTemp = st.coffeeTarget = st.steamTemp = st.steamTarget = NAN;
  st.steamEnabled = st.waterOk = st.standbyEnabled = -1;
  portEXIT_CRITICAL(&mux);
  flushEvents();
}

/// Übernimmt die Maschinen aus einem Suchlauf in die Liste (stärkstes Signal zuerst).
void collectFound(NimBLEScanResults& results) {
  machine::Found list[kMaxFound];
  size_t n = 0;
  for (int i = 0; i < results.getCount(); ++i) {
    auto&& dev = blebus::device(results, i);
    const String name = dev.getName().c_str();
    if (!isMachineName(name)) continue;
    machine::Found f;
    copyStr(f.name, name.c_str());
    copyStr(f.addr, dev.getAddress().toString().c_str());
    f.rssi = dev.getRSSI();
    size_t pos = 0;
    while (pos < n && list[pos].rssi >= f.rssi) ++pos;
    if (pos >= kMaxFound) continue;
    for (size_t k = (n < kMaxFound ? n : kMaxFound - 1); k > pos; --k) list[k] = list[k - 1];
    list[pos] = f;
    if (n < kMaxFound) ++n;
  }
  portENTER_CRITICAL(&mux);
  memcpy(foundList, list, sizeof(list));
  foundCount = n;
  portEXIT_CRITICAL(&mux);
}

/// Liest den Token (Pairing-Modus) und speichert ihn. Verbindung besteht bereits.
void fetchToken() {
  NimBLERemoteCharacteristic* chr = findChar(kTokenUuid);
  String token;
  if (!readText(chr, token)) {
    setResult(TR("Token lesen fehlgeschlagen", "Reading token failed", "Échec de lecture du jeton", "Error al leer el token", "Lettura token non riuscita"));
    return;
  }
  if (token.isEmpty() && client->secureConnection()) {
    // Manche Maschinen geben den Token womöglich nur über eine verschlüsselte Verbindung heraus.
    readText(chr, token);
  }
  token.trim();
  if (token.length() < 4 || token.length() >= machine::kTokenLen) {
    // Länge mit ausgeben: 0 = Maschine nicht im Pairing-Modus, sonst unerwartetes Format
    char msg[112];
    snprintf(msg, sizeof(msg), TR("Kein Token erhalten (Antwort %u Zeichen) – Pairing-Modus? Sonst Token eintragen", "No token received (reply %u chars) – pairing mode? Otherwise enter the token", "Aucun jeton reçu (réponse %u car.) – mode appairage ? Sinon saisir le jeton", "No se recibió token (respuesta %u car.) – ¿modo emparejamiento? Si no, introducir el token", "Nessun token ricevuto (risposta %u car.) – modalità abbinamento? Altrimenti inserisci il token"),
             (unsigned)token.length());
    setResult(msg);
    return;
  }
  machine::Config c = machine::config();
  copyStr(c.token, token.c_str());
  machine::setConfig(c);
  setResult(TR("Token gelesen und gespeichert", "Token read and saved", "Jeton lu et enregistré", "Token leído y guardado", "Token letto e salvato"));
}

/// Meldet sich mit dem Token an. true = angenommen.
bool authenticate(const char* token) {
  char info[sizeof(authInfo)];
  auto note = [&](const char* text) {
    portENTER_CRITICAL(&mux);
    copyStr(authInfo, info);
    portEXIT_CRITICAL(&mux);
    Serial.printf("[machine] Anmeldung: %s\n", text);
  };
  NimBLERemoteCharacteristic* chr = findChar(kAuthUuid);
  const size_t len = strlen(token);
  if (!chr) {
    snprintf(info, sizeof(info), "Anmelde-Kennung fehlt (Token %u Z.)", (unsigned)len);
    note(info);
    return false;
  }
  const uint16_t mtu = client->getMTU();
  if (!chr->writeValue(reinterpret_cast<const uint8_t*>(token), len, true)) {
    snprintf(info, sizeof(info), "Schreiben fehlgeschlagen (Token %u Z., MTU %u, verschl. %d)", (unsigned)len,
             (unsigned)mtu, client->getConnInfo().isEncrypted() ? 1 : 0);
    note(info);
    return false;
  }
  String answer;
  for (int i = 0; i < 10; ++i) {  // die Maschine bestätigt mit 0x01
    if (i) vTaskDelay(pdMS_TO_TICKS(50));
    const auto v = chr->readValue();
    answer = "";
    for (size_t k = 0; k < v.length() && k < 8; ++k) {
      char hex[4];
      snprintf(hex, sizeof(hex), "%02x ", v.data()[k]);
      answer += hex;
    }
    if (v.length() >= 1 && v.data()[0] == 0x01) {
      snprintf(info, sizeof(info), "ok nach %d Lesungen (Token %u Z., MTU %u)", i + 1, (unsigned)len, (unsigned)mtu);
      note(info);
      return true;
    }
  }
  snprintf(info, sizeof(info), "abgelehnt, Antwort [%s] (Token %u Z., MTU %u)",
           answer.isEmpty() ? "leer" : answer.c_str(), (unsigned)len, (unsigned)mtu);
  note(info);
  return false;
}

/// Liest Kessel, Betriebsart und Wassertank. false = Verbindung gestört.
bool pollState(bool full) {
  JsonDocument doc;
  if (!readSetting("machineMode", doc)) return false;
  const machine::Mode mode = parseMode(doc.as<const char*>());

  doc.clear();
  if (!readSetting("boilers", doc)) return false;
  float coffee = NAN, coffeeTarget = NAN, steam = NAN, steamTarget = NAN;
  int8_t steamOn = -1;
  for (JsonObjectConst b : doc.as<JsonArrayConst>()) {
    const char* id = b["id"] | "";
    if (!strcmp(id, "CoffeeBoiler1")) {
      coffee = parseNumber(b["current"]);
      coffeeTarget = parseNumber(b["target"]);
    } else if (!strcmp(id, "SteamBoiler")) {
      steam = parseNumber(b["current"]);
      steamTarget = parseNumber(b["target"]);
      steamOn = parseBool(b["isEnabled"]);
    }
  }

  doc.clear();
  int8_t water = -1;
  if (readSetting("tankStatus", doc)) water = parseBool(doc.as<JsonVariantConst>());
  if (water == 0) {
    // Festwasseranschluss: Tank-Meldung zählt dann nicht (ältere Firmware kennt den Wert nicht)
    doc.clear();
    if (readSetting("isPlumbedIn", doc) && parseBool(doc.as<JsonVariantConst>())) water = 1;
  }

  int8_t standby = -1;
  uint16_t minutes = 0;
  bool afterBrew = true;
  if (full) {
    doc.clear();
    if (readSetting("smartStandBy", doc)) {
      standby = parseBool(doc["enabled"]);
      minutes = doc["minutes"] | 0;
      afterBrew = strcmp(doc["mode"] | "LastBrewing", "PowerOn") != 0;
    }
  }

  portENTER_CRITICAL(&mux);
  if (mode != machine::Mode::Unknown) st.mode = mode;
  if (!isnan(coffee)) st.coffeeTemp = coffee;
  if (!isnan(coffeeTarget)) st.coffeeTarget = coffeeTarget;
  if (!isnan(steam)) st.steamTemp = steam;
  if (!isnan(steamTarget)) st.steamTarget = steamTarget;
  if (steamOn >= 0) st.steamEnabled = steamOn;
  if (water >= 0) st.waterOk = water;
  if (standby >= 0) {
    st.standbyEnabled = standby;
    st.standbyMinutes = minutes;
    st.standbyAfterBrew = afterBrew;
  }
  portEXIT_CRITICAL(&mux);
  return true;
}

/// Sucht die Maschine, verbindet sich und meldet sich an. true = verbunden.
bool findAndConnect() {
  const machine::Config c = machine::config();
  const bool fetch = tokenRequested.load();
  if (!c.token[0] && !fetch) {
    state = machine::State::NoToken;
    return false;
  }
  state = machine::State::Scanning;
  blebus::Guard lock;  // Suche und Verbindungsaufbau nicht parallel zur Waage
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);  // Name steht oft erst in der Scan-Antwort
  scan->setInterval(100);
  scan->setWindow(99);
  NimBLEScanResults results = blebus::scan(scan, kScanSeconds, c.boundAddr);
  collectFound(results);

  // Gekoppelt: nur genau diese Adresse. Sonst die erste Maschine mit passendem Namen.
  NimBLEAddress address;
  String name;
  bool found = false;
  for (int i = 0; i < results.getCount() && !found; ++i) {
    auto&& dev = blebus::device(results, i);
    const String n = dev.getName().c_str();
    const String a = dev.getAddress().toString().c_str();
    if (c.boundAddr[0] ? a.equalsIgnoreCase(c.boundAddr) : isMachineName(n)) {
      address = dev.getAddress();
      name = n.isEmpty() ? String(c.boundName) : n;
      found = true;
      portENTER_CRITICAL(&mux);
      copyStr(seenName, name.c_str());
      portEXIT_CRITICAL(&mux);
    }
  }
  scan->clearResults();
  if (!found) {
    if (fetch) {
      tokenRequested = false;
      setResult(TR("Keine Maschine gefunden – Bluetooth an der Maschine aktiv?", "No machine found – is Bluetooth enabled on the machine?", "Aucune machine trouvée – Bluetooth activé sur la machine ?", "No se encontró máquina – ¿Bluetooth activo en la máquina?", "Nessuna macchina trovata – Bluetooth attivo sulla macchina?"));
    }
    return false;
  }

  state = machine::State::Connecting;
  if (!client) {
    client = NimBLEDevice::createClient();
    client->setConnectTimeout(5000);  // Millisekunden (esp-nimble-cpp 2.x)
  }
  if (!client->connect(address)) return false;
  client->getServices(true);

  if (fetch) {
    tokenRequested = false;
    fetchToken();
  }
  const machine::Config now = machine::config();  // ggf. mit neuem Token
  if (!now.token[0]) {
    disconnect();
    state = machine::State::NoToken;
    return false;
  }
  if (!authenticate(now.token)) {
    Serial.printf("[machine] %s: Anmeldung abgelehnt (Token falsch?)\n", name.c_str());
    portENTER_CRITICAL(&mux);
    ++authFailures;
    portEXIT_CRITICAL(&mux);
    ++authFailStreak;
    disconnect();
    state = machine::State::AuthFailed;
    authFailedAtMs = millis();
    return false;
  }

  authFailStreak = 0;
  readChr = findChar(kReadUuid);
  writeChr = findChar(kWriteUuid);
  shotChr = findChar(kShotUuid);
  if (!readChr || !writeChr) {
    Serial.printf("[machine] %s: unbekanntes Protokoll\n", name.c_str());
    disconnect();
    return false;
  }
  portENTER_CRITICAL(&mux);
  copyStr(st.name, name.c_str());
  copyStr(st.addr, address.toString().c_str());
  brew = Brew{};
  active = false;
  replayPending = true;
  portEXIT_CRITICAL(&mux);
  // Bezugsmeldungen gibt es nicht bei jeder Firmware – dann nur Zustand und Befehle.
  if (shotChr && !(shotChr->canNotify() && shotChr->subscribe(true, onShotNotify))) shotChr = nullptr;
  shotSubscribed = shotChr != nullptr;

  JsonDocument caps;
  if (readSetting("machineCapabilities", caps)) {
    portENTER_CRITICAL(&mux);
    copyStr(st.model, caps[0]["family"] | "");
    portEXIT_CRITICAL(&mux);
  }
  if (!pollState(true)) {
    disconnect();
    return false;
  }
  lastPollMs = millis();
  Serial.printf("[machine] verbunden mit %s (%s)%s\n", name.c_str(), address.toString().c_str(),
                shotChr ? ", Bezugsmeldungen aktiv" : ", ohne Bezugsmeldungen");
  return true;
}

/// Sendet vorgemerkte Befehle. false = Verbindung gestört.
bool sendPending() {
  const uint8_t cmds = pendingCmds.exchange(0);
  if (!cmds) return true;
  portENTER_CRITICAL(&mux);
  const bool power = wantPower, steamOn = wantSteam, standby = wantStandby, afterBrew = wantAfterBrew;
  const float coffee = wantCoffee;
  const uint8_t level = wantLevel;
  const uint16_t minutes = wantMinutes;
  portEXIT_CRITICAL(&mux);

  JsonDocument p;
  if (cmds & kCmdPower) {
    p["mode"] = power ? "BrewingMode" : "StandBy";
    sendCommand(power ? TR("Einschalten", "Switch on", "Allumer", "Encender", "Accendi") : TR("Standby", "Standby", "Veille", "Reposo", "Standby"), "MachineChangeMode", p);
  }
  if (cmds & kCmdSteam) {
    p.clear();
    p["identifier"] = "SteamBoiler";
    p["state"] = steamOn;
    sendCommand(steamOn ? TR("Dampf an", "Steam on", "Vapeur marche", "Vapor encendido", "Vapore acceso") : TR("Dampf aus", "Steam off", "Vapeur arrêt", "Vapor apagado", "Vapore spento"), "SettingBoilerEnable", p);
  }
  if (cmds & kCmdCoffee) {
    p.clear();
    p["identifier"] = "CoffeeBoiler1";
    p["value"] = roundf(coffee * 10.0f) / 10.0f;
    char label[32];
    snprintf(label, sizeof(label), TR("Kaffee %.1f °C", "Coffee %.1f °C", "Café %.1f °C", "Café %.1f °C", "Caffè %.1f °C"), coffee);
    sendCommand(label, "SettingBoilerTarget", p);
  }
  if (cmds & kCmdSteamLevel) {
    p.clear();
    p["identifier"] = "SteamBoiler";
    p["value"] = kSteamLevelTemp[level - 1];
    char label[24];
    snprintf(label, sizeof(label), TR("Dampfstufe %u", "Steam level %u", "Niveau vapeur %u", "Nivel de vapor %u", "Livello vapore %u"), level);
    sendCommand(label, "SettingBoilerTarget", p);
  }
  if (cmds & kCmdStandby) {
    p.clear();
    p["minutes"] = minutes;
    p["mode"] = afterBrew ? "LastBrewing" : "PowerOn";
    p["enabled"] = standby;
    sendCommand(TR("Smart-Standby", "Smart standby", "Veille auto", "Reposo inteligente", "Standby smart"), "SettingSmartStandby", p);
  }
  // Änderungen sofort sichtbar machen (Standby-Einstellung nur, wenn geändert),
  // danach eine Weile schneller nachfragen, bis die Maschine umgeschaltet hat
  lastPollMs = millis();
  fastPollUntilMs = lastPollMs + kFastPollWindowMs;
  return pollState(cmds & kCmdStandby);
}

/// Holt den Token aus der Cloud (eigener Task: TLS braucht mehr Stack als der Maschinen-Task hat).
void cloudTask(void*) {
  const machine::Config c = machine::config();
  char name[machine::kNameLen];
  portENTER_CRITICAL(&mux);
  copyStr(name, seenName[0] ? seenName : c.boundName);
  portEXIT_CRITICAL(&mux);
  if (backflushJob.load()) {
    // Rückspülen starten (nur über die Cloud möglich)
    setResult(TR("Rückspülen wird über die Cloud gestartet …", "Starting backflush via the cloud …", "Lancement du rétrolavage via le cloud …", "Iniciando retrolavado por la nube …", "Avvio controlavaggio via cloud …"));
    String message;
    const lmcloud::Result r = lmcloud::startBackflush(c.cloudUser, c.cloudPass, name, message);
    if (r == lmcloud::Result::BadLogin) cloudLoginBad = true;
    setResult(message.c_str());
    backflushJob = false;
    cloudRunning = false;
    vTaskDelete(nullptr);
    return;
  }
  setResult(TR("Token wird aus der La-Marzocco-Cloud geholt …", "Fetching token from the La Marzocco cloud …", "Récupération du jeton dans le cloud La Marzocco …", "Obteniendo token de la nube La Marzocco …", "Recupero token dal cloud La Marzocco …"));
  String token, message;
  const lmcloud::Result r = lmcloud::fetchBleToken(c.cloudUser, c.cloudPass, name, token, message);
  cloudLoginBad = r == lmcloud::Result::BadLogin;
  if (r == lmcloud::Result::Ok) {
    machine::Config now = machine::config();
    if (strcmp(now.cloudUser, c.cloudUser) != 0) {  // Maschine inzwischen vergessen bzw. Konto geändert
      message = TR("Token verworfen – das Konto wurde inzwischen geändert", "Token discarded – the account was changed meanwhile", "Jeton ignoré – le compte a été modifié entre-temps", "Token descartado – la cuenta cambió entretanto", "Token scartato – l’account è cambiato nel frattempo");
    } else if (token.length() >= machine::kTokenLen) {
      message = TR("Token aus der Cloud ist zu lang", "Token from the cloud is too long", "Le jeton du cloud est trop long", "El token de la nube es demasiado largo", "Il token dal cloud è troppo lungo");
    } else if (token == now.token) {
      if (state.load() == machine::State::AuthFailed) message += TR(" – unverändert, Maschine lehnt ihn ab", " – unchanged, machine rejects it", " – inchangé, la machine le refuse", " – sin cambios, la máquina lo rechaza", " – invariato, la macchina lo rifiuta");
      else message += TR(" – unverändert", " – unchanged", " – inchangé", " – sin cambios", " – invariato");
      // gleich noch einmal anmelden (Token kann inzwischen wieder gelten)
      configChanged = true;
    } else {
      copyStr(now.token, token.c_str());
      machine::setConfig(now);  // meldet sich damit neu an
      portENTER_CRITICAL(&mux);
      ++cloudFetches;
      portEXIT_CRITICAL(&mux);
    }
  }
  token = "";
  setResult(message.c_str());
  Serial.printf("[machine] Cloud-Task Stack frei (min): %u Bytes\n", (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  cloudRunning = false;
  vTaskDelete(nullptr);
}

/// Startet bei Bedarf den Cloud-Task: auf Wunsch oder wenn der Token abgelehnt wird bzw. fehlt.
void maybeFetchCloudToken() {
  if (cloudRunning.load()) return;
  const machine::Config c = machine::config();
  const bool haveAccount = c.cloudUser[0] && c.cloudPass[0];
  if (backflushRequested.exchange(false)) {
    if (!haveAccount) {
      setResult(TR("Rückspülen geht nur über die Cloud – zuerst das La-Marzocco-Konto eintragen", "Backflush only works via the cloud – enter the La Marzocco account first", "Le rétrolavage passe par le cloud – saisir d’abord le compte La Marzocco", "El retrolavado solo funciona por la nube – introduce primero la cuenta La Marzocco", "Il controlavaggio funziona solo via cloud – inserisci prima l’account La Marzocco"));
      return;
    }
    backflushJob = true;
    cloudRunning = true;
    if (xTaskCreatePinnedToCore(cloudTask, "lmcloud", kCloudStack, nullptr, 1, nullptr, 0) != pdPASS) {
      backflushJob = false;
      cloudRunning = false;
      setResult(TR("Rückspülen: zu wenig Speicher", "Backflush: not enough memory", "Rétrolavage : mémoire insuffisante", "Retrolavado: memoria insuficiente", "Controlavaggio: memoria insufficiente"));
    }
    return;
  }
  bool start = cloudRequested.exchange(false) && haveAccount;
  if (!start) {
    const machine::State s = state.load();
    start = haveAccount && !cloudLoginBad.load() && WiFi.isConnected() &&
            (s == machine::State::AuthFailed || (s == machine::State::NoToken && !tokenRequested.load())) &&
            (!lastCloudMs || millis() - lastCloudMs >= kCloudRetryMs);
  }
  if (!start) return;
  lastCloudMs = millis();
  if (!lastCloudMs) lastCloudMs = 1;
  cloudRunning = true;
  if (xTaskCreatePinnedToCore(cloudTask, "lmcloud", kCloudStack, nullptr, 1, nullptr, 0) != pdPASS) {
    cloudRunning = false;
    setResult(TR("Token aus der Cloud: zu wenig Speicher", "Cloud token: not enough memory", "Jeton du cloud : mémoire insuffisante", "Token de la nube: memoria insuficiente", "Token dal cloud: memoria insufficiente"));
  }
}

/// Maschinen-Task: Verbindung halten, Zustand lesen, Befehle senden.
void machineTask(void*);

/// Stack des Maschinen-Tasks. Liegt im knappen internen RAM (WLAN und Bluetooth
/// brauchen ihn auch) – die JSON-Daten liegen dagegen auf dem Heap.
constexpr uint32_t kTaskStack = 5120;

/// Legt den Maschinen-Task an (einmalig, erst beim Einschalten der Maschine).
void startTask() {
  static std::atomic<bool> started{false};
  if (started.exchange(true)) return;
  // Core 0, niedrige Priorität: Suche/Verbindungsaufbau blockieren einige Sekunden.
  if (xTaskCreatePinnedToCore(machineTask, "machine", kTaskStack, nullptr, 1, &task, 0) != pdPASS) {
    started = false;
    Serial.println("[machine] Task konnte nicht angelegt werden (zu wenig Speicher)");
  }
}

void machineTask(void*) {
  for (;;) {
    if (!machine::config().enabled) {
      disconnect();
      searchRequested = false;
      tokenRequested = false;
      pendingCmds = 0;
      state = machine::State::Off;
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (!blebus::init()) {
      vTaskDelay(pdMS_TO_TICKS(5000));
      continue;
    }
    maybeFetchCloudToken();
    // Vom Benutzer gestartete Suche (auch während einer Verbindung möglich)
    if (searchRequested.exchange(false)) {
      searchRunning = true;
      {
        blebus::Guard lock;
        NimBLEScan* scan = NimBLEDevice::getScan();
        scan->setActiveScan(true);
        scan->setInterval(100);
        scan->setWindow(99);
        NimBLEScanResults results = blebus::scan(scan, kSearchSeconds);
        collectFound(results);
        scan->clearResults();
      }
      searchRunning = false;
    }
    // Kopplung geändert bzw. Token lesen: neu verbinden
    if (reconnectRequested.exchange(false) || (tokenRequested.load() && client && client->isConnected())) {
      disconnect();
    }
    if (client && client->isConnected() && readChr) {
      state = machine::State::Connected;
      bool ok = sendPending();
      const bool fast = static_cast<int32_t>(fastPollUntilMs - millis()) > 0;
      if (ok && millis() - lastPollMs >= (fast ? kFastPollMs : kPollMs)) {
        lastPollMs = millis();
        ok = pollState(false);
      }
      if (!ok) {
        Serial.println("[machine] keine Antwort – verbinde neu");
        disconnect();
        continue;
      }
      // Sicherung: bleiben während eines Bezugs die Meldungen aus, endet er.
      portENTER_CRITICAL(&mux);
      if (active && millis() - lastNotifyMs > kBrewTimeoutMs) endBrewLocked(lastNotifyMs, false);
      portEXIT_CRITICAL(&mux);
      flushEvents();
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    disconnect();
    // Während der Token aus der Cloud kommt, nicht verbinden (Ergebnis abwarten).
    if (cloudRunning.load()) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    // Nach falschem Token seltener versuchen – außer der Token wurde geändert.
    if (configChanged.exchange(false)) {
      authFailedAtMs = 0;
      authFailStreak = 0;
    }
    const uint32_t authWait = authFailStreak >= kMaxAuthFailures ? kAuthGiveUpMs : kAuthRetryMs;
    if (state == machine::State::AuthFailed && authFailedAtMs && millis() - authFailedAtMs < authWait &&
        !tokenRequested.load()) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (!findAndConnect()) vTaskDelay(pdMS_TO_TICKS(state == machine::State::NoToken ? 500 : kRetryMs));
  }
}

}  // namespace

namespace machine {

void begin() {
  prefs.begin("machine", false);
  Config c;
  c.enabled = prefs.getBool("enabled", false);
  c.shotSource = prefs.getBool("shotSrc", true);
  prefs.getString("bAddr", c.boundAddr, sizeof(c.boundAddr));
  prefs.getString("bName", c.boundName, sizeof(c.boundName));
  prefs.getString("token", c.token, sizeof(c.token));
  prefs.getString("cUser", c.cloudUser, sizeof(c.cloudUser));
  prefs.getString("cPass", c.cloudPass, sizeof(c.cloudPass));
  portENTER_CRITICAL(&mux);
  cfg = c;
  portEXIT_CRITICAL(&mux);
  events = xQueueCreate(8, sizeof(Event));
  // Ohne Maschine kein Task: spart internen RAM, den WLAN und Bluetooth brauchen.
  if (c.enabled) startTask();
}

Config config() {
  portENTER_CRITICAL(&mux);
  const Config c = cfg;
  portEXIT_CRITICAL(&mux);
  return c;
}

void setConfig(const Config& c) {
  const Config old = config();
  portENTER_CRITICAL(&mux);
  cfg = c;
  portEXIT_CRITICAL(&mux);
  prefs.putBool("enabled", c.enabled);
  prefs.putBool("shotSrc", c.shotSource);
  prefs.putString("bAddr", c.boundAddr);
  prefs.putString("bName", c.boundName);
  prefs.putString("token", c.token);
  prefs.putString("cUser", c.cloudUser);
  prefs.putString("cPass", c.cloudPass);
  if (c.enabled) startTask();
  if (strcmp(old.cloudUser, c.cloudUser) != 0 || strcmp(old.cloudPass, c.cloudPass) != 0) {
    cloudLoginBad = false;  // neues Konto -> wieder automatisch versuchen
    lastCloudMs = 0;
  }
  if (strcmp(old.token, c.token) != 0) {
    configChanged = true;
    if (connected()) reconnectRequested = true;  // mit dem neuen Token anmelden
  }
}

Status status() {
  portENTER_CRITICAL(&mux);
  Status s = st;
  portEXIT_CRITICAL(&mux);
  s.state = ::state.load();
  return s;
}

const char* stateText() {
  if (blebus::blockedAfterCrash()) return TR("Bluetooth-Fehler", "Bluetooth error", "Erreur Bluetooth", "Error de Bluetooth", "Errore Bluetooth");
  if (cloudRunning.load()) return TR("holt Token (Cloud) …", "fetching token (cloud) …", "récupère le jeton (cloud) …", "obteniendo token (nube) …", "recupero token (cloud) …");
  switch (::state.load()) {
    case State::Off:        return TR("aus", "off", "arrêt", "apagado", "spento");
    case State::NoToken:    return TR("Token fehlt", "token missing", "jeton manquant", "falta el token", "token mancante");
    case State::Scanning:   return TR("sucht …", "searching …", "recherche …", "buscando …", "ricerca …");
    case State::Connecting: return TR("verbindet …", "connecting …", "connexion …", "conectando …", "connessione …");
    case State::Connected:  return TR("verbunden", "connected", "connecté", "conectado", "collegato");
    case State::AuthFailed: return TR("Anmeldung abgelehnt", "login rejected", "connexion refusée", "acceso rechazado", "accesso rifiutato");
  }
  return "?";
}

const char* modeText(Mode m) {
  switch (m) {
    case Mode::On:      return TR("an", "on", "marche", "encendido", "acceso");
    case Mode::Eco:     return "Eco";
    case Mode::Standby: return TR("Standby", "Standby", "Veille", "Reposo", "Standby");
    default:            return "–";
  }
}

bool connected() { return ::state.load() == State::Connected; }

bool shotSourceActive() {
  return connected() && shotSubscribed.load() && config().shotSource;
}

bool pollEvent(Event& e) { return events && xQueueReceive(events, &e, 0) == pdTRUE; }

void startSearch() { searchRequested = true; }
bool searching() { return searchRequested.load() || searchRunning.load(); }

std::vector<Found> found() {
  Found list[kMaxFound];
  size_t n;
  Found current;
  portENTER_CRITICAL(&mux);
  memcpy(list, foundList, sizeof(list));
  n = foundCount;
  memcpy(current.name, st.name, sizeof(current.name));
  memcpy(current.addr, st.addr, sizeof(current.addr));
  portEXIT_CRITICAL(&mux);
  std::vector<Found> out(list, list + n);
  // Eine verbundene Maschine kündigt sich nicht mehr an -> vorne einfügen.
  if (connected() && current.addr[0]) {
    for (auto it = out.begin(); it != out.end(); ++it) {
      if (strcasecmp(it->addr, current.addr) == 0) {
        out.erase(it);
        break;
      }
    }
    current.rssi = 0;
    out.insert(out.begin(), current);
  }
  return out;
}

void bind(const char* addr, const char* name) {
  Config c = config();
  copyStr(c.boundAddr, addr);
  copyStr(c.boundName, name);
  setConfig(c);
  if (connected() && strcasecmp(status().addr, addr) != 0) reconnectRequested = true;
  Serial.printf("[machine] gekoppelt mit %s (%s)\n", name, addr);
}

void unbind() {
  Config c = config();
  c.boundAddr[0] = c.boundName[0] = '\0';
  setConfig(c);
}

void forget() {
  setConfig(Config{});  // ausgeschaltet: der Maschinen-Task trennt die Verbindung selbst
  cloudRequested = false;
  backflushRequested = false;
  portENTER_CRITICAL(&mux);
  foundCount = 0;
  seenName[0] = '\0';
  st.name[0] = st.addr[0] = st.model[0] = '\0';
  portEXIT_CRITICAL(&mux);
  setResult(TR("Maschine vergessen", "Machine forgotten", "Machine oubliée", "Máquina olvidada", "Macchina dimenticata"));
}

bool remembered() {
  const Config c = config();
  return c.boundAddr[0] || c.token[0] || c.cloudUser[0];
}

void readToken() {
  setResult(TR("Token wird gelesen …", "Reading token …", "Lecture du jeton …", "Leyendo token …", "Lettura token …"));
  tokenRequested = true;
}

bool readingToken() { return tokenRequested.load(); }

void fetchCloudToken() {
  setResult(TR("Token wird aus der La-Marzocco-Cloud geholt …", "Fetching token from the La Marzocco cloud …", "Récupération du jeton dans le cloud La Marzocco …", "Obteniendo token de la nube La Marzocco …", "Recupero token dal cloud La Marzocco …"));
  cloudRequested = true;
}

bool fetchingCloudToken() { return cloudRequested.load() || (cloudRunning.load() && !backflushJob.load()); }

bool cloudLoginRejected() { return cloudLoginBad.load(); }

void startBackflush() {
  setResult(TR("Rückspülen wird über die Cloud gestartet …", "Starting backflush via the cloud …", "Lancement du rétrolavage via le cloud …", "Iniciando retrolavado por la nube …", "Avvio controlavaggio via cloud …"));
  backflushRequested = true;
}

bool startingBackflush() { return backflushRequested.load() || backflushJob.load(); }

void setPower(bool on) {
  portENTER_CRITICAL(&mux);
  wantPower = on;
  portEXIT_CRITICAL(&mux);
  pendingCmds |= kCmdPower;
}

void setSteam(bool on) {
  portENTER_CRITICAL(&mux);
  wantSteam = on;
  portEXIT_CRITICAL(&mux);
  pendingCmds |= kCmdSteam;
}

void setCoffeeTemp(float celsius) {
  portENTER_CRITICAL(&mux);
  wantCoffee = constrain(celsius, kCoffeeTempMin, kCoffeeTempMax);
  st.coffeeTarget = wantCoffee;  // sofort anzeigen (wird beim nächsten Lesen bestätigt)
  portEXIT_CRITICAL(&mux);
  pendingCmds |= kCmdCoffee;
}

void setSteamLevel(uint8_t level) {
  portENTER_CRITICAL(&mux);
  wantLevel = constrain(level, 1, 3);
  st.steamTarget = kSteamLevelTemp[wantLevel - 1];
  portEXIT_CRITICAL(&mux);
  pendingCmds |= kCmdSteamLevel;
}

void setStandby(bool enabled, uint16_t minutes, bool afterBrew) {
  portENTER_CRITICAL(&mux);
  wantStandby = enabled;
  wantMinutes = constrain(minutes, 1, 240);
  wantAfterBrew = afterBrew;
  portEXIT_CRITICAL(&mux);
  pendingCmds |= kCmdStandby;
}

String lastResult() {
  char r[sizeof(result)];
  portENTER_CRITICAL(&mux);
  memcpy(r, result, sizeof(r));
  portEXIT_CRITICAL(&mux);
  return r;
}

void diagnostics(String& out) {
  const Status s = status();
  const Config c = config();
  char buf[600];  // Rückmeldung und Rohmeldung vollständig
  snprintf(buf, sizeof(buf),
           "Maschine: %s%s%s (%s), Modus %s, Kaffee %.1f/%.1f C, Dampf %.1f/%.1f C (%s), Wasser %s, "
           "Bezug von Maschine %s\n",
           stateText(), s.name[0] ? " mit " : "", s.name, s.model[0] ? s.model : "-", modeText(s.mode),
           s.coffeeTemp, s.coffeeTarget, s.steamTemp, s.steamTarget,
           s.steamEnabled < 0 ? "?" : s.steamEnabled ? TR("an", "on", "marche", "encendido", "acceso") : TR("aus", "off", "arrêt", "apagado", "spento"),
           s.waterOk < 0 ? "?" : s.waterOk ? "ok" : "LEER", shotSourceActive() ? "aktiv" : TR("aus", "off", "arrêt", "apagado", "spento"));
  out += buf;
  portENTER_CRITICAL(&mux);
  snprintf(buf, sizeof(buf), "  Kopplung: %s, Token %s, Meldungen %lu (ungueltig %lu), Bezuege %lu, "
           "Anmeldung abgelehnt %lu x\n  Letzte Anmeldung: %s\n  Cloud-Konto: %s, Token aus Cloud erneuert %lu x\n"
           "  Letzte Meldung: %s\n  Letzter Befehl: %s\n",
           c.boundAddr[0] ? c.boundAddr : "keine (erste passende Maschine)", c.token[0] ? "gesetzt" : "fehlt",
           (unsigned long)notifyCount, (unsigned long)invalidCount, (unsigned long)shotCount,
           (unsigned long)authFailures, authInfo[0] ? authInfo : "-",
           !(c.cloudUser[0] && c.cloudPass[0]) ? "fehlt" : cloudLoginBad.load() ? "Login abgelehnt" : "gesetzt",
           (unsigned long)cloudFetches, lastNotify[0] ? lastNotify : "-", result[0] ? result : "-");
  portEXIT_CRITICAL(&mux);
  out += buf;
  if (task) {
    snprintf(buf, sizeof(buf), "  Task-Stack frei (min): %u Bytes\n", (unsigned)uxTaskGetStackHighWaterMark(task));
    out += buf;
  }
}

}  // namespace machine
