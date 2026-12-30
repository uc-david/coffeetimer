// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file scale.cpp
 * @brief Anbindung von Bluetooth-Kaffeewaagen über NimBLE.
 */
#include "scale.h"
#include "config.h"

#include <algorithm>
#include "i18n.h"

#include <NimBLEDevice.h>
#include <Preferences.h>
#include <math.h>

#include <atomic>
#include <vector>

#include "ble_bus.h"

namespace {

using Bytes = std::vector<uint8_t>;

enum class Cmd : uint8_t { Tare, TimerStart, TimerStop, TimerReset };

/// Ausgewerteter Inhalt eines Datenpakets.
struct Reading {
  bool hasWeight = false;
  float g = 0.0f;
  int battery = -1;  ///< -1 = Paket enthält keinen Akkuwert
};

/// Sendet Bytes an die verbundene Waage (nur aus dem Waagen-Task).
void send(const Bytes& b);

// =============================================================================
// Protokolle
// =============================================================================

/// Protokoll einer Waagen-Familie: Characteristics, Datenformat, Befehle.
class Protocol {
 public:
  virtual ~Protocol() = default;
  virtual const char* name() const = 0;
  virtual NimBLEUUID notifyUuid() const = 0;
  virtual NimBLEUUID writeUuid() const = 0;
  /// Wertet ein Notification-Paket aus. false = unbekanntes/ungültiges Paket.
  virtual bool parse(const uint8_t* d, size_t len, Reading& r) const = 0;
  virtual Bytes command(Cmd c) const = 0;
  /// Nach dem Abonnieren (z. B. Anmeldung bei Acaia).
  virtual void start() const {}
  /// Intervall für Lebenszeichen an die Waage, 0 = keine nötig.
  virtual uint32_t heartbeatMs() const { return 0; }
  virtual Bytes heartbeat() const { return {}; }
};

/**
 * Felicita Arc / Incline / Parallel: eine Characteristic 0xFFE1 für beides.
 * Paket (18 Byte): [2] '+'/'-', [3..8] sechs ASCII-Ziffern in 0,01 g,
 * [15] Akku-Rohwert 129..158. Befehle: ein ASCII-Zeichen.
 */
class Felicita : public Protocol {
 public:
  const char* name() const override { return "Felicita"; }
  NimBLEUUID notifyUuid() const override { return NimBLEUUID((uint16_t)0xFFE1); }
  NimBLEUUID writeUuid() const override { return NimBLEUUID((uint16_t)0xFFE1); }

  bool parse(const uint8_t* d, size_t len, Reading& r) const override {
    if (len < 9 || (d[2] != '+' && d[2] != '-')) return false;
    int32_t centi = 0;
    for (size_t i = 3; i < 9; ++i) {
      if (d[i] < '0' || d[i] > '9') return false;
      centi = centi * 10 + (d[i] - '0');
    }
    r.hasWeight = true;
    r.g = (d[2] == '-' ? -centi : centi) / 100.0f;
    if (len >= 16) r.battery = constrain((d[15] - kBatteryRawMin) * 100 / (kBatteryRawMax - kBatteryRawMin), 0, 100);
    return true;
  }

  Bytes command(Cmd c) const override {
    switch (c) {
      case Cmd::Tare:       return {'T'};
      case Cmd::TimerStart: return {'R'};
      case Cmd::TimerStop:  return {'S'};
      case Cmd::TimerReset: return {'C'};
    }
    return {};
  }

 private:
  static constexpr int kBatteryRawMin = 129;
  static constexpr int kBatteryRawMax = 158;
};

/**
 * Acaia (Lunar, Pearl, Pyxis, Cinco …). Nach dem Verbinden muss sich der
 * Client anmelden (IDENTIFY) und Gewichtsdaten anfordern; danach alle ~3 s
 * ein Lebenszeichen, sonst trennt die Waage.
 *  - alte Firmware (vor 2021): Characteristic 0x2A80, Gewicht ab Byte 2
 *  - neue Firmware: ISSC-UUIDs, Paket "EF DD 0C .. 05", Gewicht ab Byte 5
 * Gewicht: 16 Bit little endian, danach (+4) Nachkommastellen, (+5) Bit 1 = negativ.
 */
class Acaia : public Protocol {
 public:
  explicit Acaia(bool oldFirmware) : old_(oldFirmware) {}

  const char* name() const override { return old_ ? "Acaia (alt)" : "Acaia"; }
  NimBLEUUID notifyUuid() const override {
    return old_ ? NimBLEUUID((uint16_t)0x2A80) : NimBLEUUID("49535343-1e4d-4bd9-ba61-23c647249616");
  }
  NimBLEUUID writeUuid() const override {
    return old_ ? NimBLEUUID((uint16_t)0x2A80) : NimBLEUUID("49535343-8841-43f4-a8d4-ecbe34729bb3");
  }

  bool parse(const uint8_t* d, size_t len, Reading& r) const override {
    size_t at;
    if (old_) {
      if (len != 10 && len != 14) return false;
      at = 2;
    } else {
      if ((len != 13 && len != 17) || d[4] != 0x05) return false;
      at = 5;
    }
    const int raw = d[at] | (d[at + 1] << 8);
    const uint8_t decimals = d[at + 4];
    if (decimals > 4) return false;
    r.hasWeight = true;
    r.g = raw / powf(10.0f, decimals) * ((d[at + 5] & 0x02) ? -1.0f : 1.0f);
    return true;
  }

  Bytes command(Cmd c) const override {
    switch (c) {
      case Cmd::Tare:       return {0xEF, 0xDD, 0x04, 0x00, 0x00, 0x00};
      case Cmd::TimerStart: return {0xEF, 0xDD, 0x0D, 0x00, 0x00, 0x00, 0x00};
      case Cmd::TimerStop:  return {0xEF, 0xDD, 0x0D, 0x00, 0x02, 0x00, 0x02};
      case Cmd::TimerReset: return {0xEF, 0xDD, 0x0D, 0x00, 0x01, 0x00, 0x01};
    }
    return {};
  }

  void start() const override {
    send({0xEF, 0xDD, 0x0B, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37,  // IDENTIFY
          0x38, 0x39, 0x30, 0x31, 0x32, 0x33, 0x34, 0x9A, 0x6D});
    vTaskDelay(pdMS_TO_TICKS(100));
    send({0xEF, 0xDD, 0x0C, 0x09, 0x00, 0x01, 0x01, 0x02, 0x02, 0x05, 0x03, 0x04,  // Daten anfordern
          0x15, 0x06});
  }
  uint32_t heartbeatMs() const override { return 2750; }
  Bytes heartbeat() const override { return {0xEF, 0xDD, 0x00, 0x02, 0x00, 0x02, 0x00}; }

 private:
  bool old_;
};

/**
 * Bookoo Themis Mini / Ultra: Gewicht auf 0xFF11, Befehle auf 0xFF12.
 * Paket (20 Byte): [0]=0x03 [1]=0x0B, [6] '-' = negativ, [7..9] Gewicht in
 * 0,01 g (big endian), [13] Akku in %.
 */
class Bookoo : public Protocol {
 public:
  const char* name() const override { return "Bookoo"; }
  NimBLEUUID notifyUuid() const override { return NimBLEUUID((uint16_t)0xFF11); }
  NimBLEUUID writeUuid() const override { return NimBLEUUID((uint16_t)0xFF12); }

  bool parse(const uint8_t* d, size_t len, Reading& r) const override {
    if (len < 14 || d[0] != 0x03 || d[1] != 0x0B) return false;
    const int32_t centi = (d[7] << 16) | (d[8] << 8) | d[9];
    r.hasWeight = true;
    r.g = (d[6] == '-' ? -centi : centi) / 100.0f;
    if (d[13] <= 100) r.battery = d[13];
    return true;
  }

  Bytes command(Cmd c) const override {
    switch (c) {
      case Cmd::Tare:       return {0x03, 0x0A, 0x01, 0x00, 0x00, 0x08};
      case Cmd::TimerStart: return {0x03, 0x0A, 0x04, 0x00, 0x00, 0x0A};
      case Cmd::TimerStop:  return {0x03, 0x0A, 0x05, 0x00, 0x00, 0x0D};
      case Cmd::TimerReset: return {0x03, 0x0A, 0x06, 0x00, 0x00, 0x0C};
    }
    return {};
  }
};

/**
 * Decent Scale / Half Decent Scale: Daten auf 0xFFF4, Befehle auf 0x36F5.
 * Pakete: 03 <Typ> d1..d4 XOR (7 Byte, ab Firmware 1.2 Gewicht mit 10 Byte).
 * Gewicht: Typ 0xCE (ruhig) / 0xCA (ändert sich), int16 big endian in 0,1 g.
 * Antwort auf "LED an": 03 0A 00 <Einheit> <Akku> <Firmware> XOR.
 */
class Decent : public Protocol {
 public:
  const char* name() const override { return "Decent"; }
  NimBLEUUID notifyUuid() const override { return NimBLEUUID((uint16_t)0xFFF4); }
  NimBLEUUID writeUuid() const override { return NimBLEUUID((uint16_t)0x36F5); }

  bool parse(const uint8_t* d, size_t len, Reading& r) const override {
    if (len < 7 || d[0] != 0x03) return false;
    if (d[1] == 0xCE || d[1] == 0xCA) {
      r.hasWeight = true;
      r.g = static_cast<int16_t>((d[2] << 8) | d[3]) / 10.0f;
      return true;
    }
    if (d[1] == 0x0A) {
      if (d[4] <= 100) r.battery = d[4];  // 0xFF = USB-Betrieb
      return true;
    }
    return false;
  }

  Bytes command(Cmd c) const override {
    switch (c) {
      case Cmd::Tare:       return packet(0x0F, 0x00, 0x00, 0x00, 0x00);
      case Cmd::TimerStart: return packet(0x0B, 0x03, 0x00, 0x00, 0x00);
      case Cmd::TimerStop:  return packet(0x0B, 0x00, 0x00, 0x00, 0x00);
      case Cmd::TimerReset: return packet(0x0B, 0x02, 0x00, 0x00, 0x00);
    }
    return {};
  }

  /// Anzeige einschalten (Gramm); die Antwort enthält den Akkustand.
  void start() const override { send(packet(0x0A, 0x01, 0x01, 0x00, 0x00)); }
  /// Half Decent Scale trennt ohne Lebenszeichen nach 5 s (ältere ignorieren es).
  uint32_t heartbeatMs() const override { return 4000; }
  Bytes heartbeat() const override { return packet(0x0A, 0x03, 0xFF, 0xFF, 0x00); }

 private:
  static Bytes packet(uint8_t type, uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    Bytes p = {0x03, type, a, b, c, d, 0};
    for (size_t i = 0; i < 6; ++i) p[6] ^= p[i];
    return p;
  }
};

const Felicita kFelicita;
const Acaia kAcaiaOld(true);
const Acaia kAcaiaNew(false);
const Bookoo kBookoo;
const Decent kDecent;

/// Reihenfolge der Erkennung nach dem Verbinden (erste passende Characteristic gewinnt).
const Protocol* const kProtocols[] = {&kAcaiaOld, &kAcaiaNew, &kBookoo, &kDecent, &kFelicita};

/// Namensanfänge (Großbuchstaben) der unterstützten Waagen.
const char* const kNamePrefixes[] = {"FELICITA", "ACAIA", "LUNAR", "PEARL", "PYXIS", "CINCO",
                                     "PROCH",    "ORION", "BOOKOO", "DECENT"};

// =============================================================================
// Verbindung und Zustand
// =============================================================================

// --- Zeitverhalten ------------------------------------------------------------
constexpr uint32_t kScanSeconds = 4;      ///< Dauer eines Suchlaufs
constexpr uint32_t kRetryMs = 2000;       ///< Pause zwischen Versuchen
constexpr uint32_t kStaleMs = 3000;       ///< ohne Daten: Gewicht gilt als unbekannt
constexpr uint32_t kSilentMs = 8000;      ///< so lange ohne Daten -> neu verbinden
constexpr uint32_t kFlowWindowMs = 1000;  ///< Zeitfenster für den Durchfluss
constexpr uint32_t kStableWindowMs = 1000;  ///< Zeitfenster für "Gewicht ruhig"
constexpr float kStableRangeG = 0.3f;       ///< max. Schwankung für "ruhig"
constexpr float kMinPortafilterG = 50.0f;   ///< leichter = kein Siebträger
/// Tara prüfen: Manche Waagen (z. B. Felicita) ignorieren Tara, solange sich das
/// Gewicht bewegt. Nach dieser Zeit wird geprüft und ggf. erneut tariert.
constexpr uint32_t kTareCheckMs = 800;
constexpr uint8_t kTareRetries = 5;
/// Ändert sich das Gewicht seit der Tara um mehr als das, wurde etwas
/// abgestellt/abgenommen (Tara angekommen). Ein laufender Bezug legt in
/// kTareCheckMs nur wenige Gramm zu.
constexpr float kTareChangedG = 5.0f;

// --- Zustand (von mehreren Tasks genutzt) -------------------------------------
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
scale::Config conf;  ///< geschützt durch mux – sonst nur über scale::config() lesen
std::atomic<scale::State> state{scale::State::Off};
std::atomic<uint8_t> pendingCmds{0};  ///< Bitmaske vorgemerkter Befehle
std::atomic<const Protocol*> proto{nullptr};  ///< Protokoll der verbundenen Waage
std::atomic<uint32_t> tares{0};               ///< Anzahl angeforderter Tara-Befehle

float lastWeight = NAN;   ///< Rohgewicht der Waage
// Siebträger erkennen: Die Waage misst relativ zur letzten Tara (z. B. mit Tasse
// darauf). Gezählt wird daher der Sprung zwischen zwei ruhigen Gewichten.
float plateauG = NAN;       ///< letztes ruhiges Gewicht (roh)
bool pfPlaced = false;      ///< letzter Sprung entsprach dem Siebträger
float pfBaseG = NAN;        ///< ruhiges Gewicht vor dem Auflegen (roh)
latedose::Weighed filled;   ///< zuletzt gewogener voller Siebträger
std::atomic<uint32_t> pfWeighed{0};  ///< siehe portafilterWeighed()

/// Letzte Taras für den Diagnosebericht (wer, wann, Gewicht davor).
struct TareEvent {
  uint32_t ms;
  const char* kind;
  float raw;      ///< Rohgewicht der Waage vor der Tara
  float shown;    ///< angezeigtes Gewicht vor der Tara
  bool pfPlaced;  ///< Siebträger war per Gewichtssprung erkannt
};
constexpr size_t kTareLog = 8;
TareEvent tareLog[kTareLog];
size_t tareLogN = 0;
constexpr float kPlateauStepG = 2.0f;  ///< ab dieser Änderung gilt ein neues ruhiges Gewicht
constexpr float kPfTolG = 5.0f;        ///< Siebträger erkannt: gespeichertes Gewicht ±kPfTolG
/// Taste übernimmt das gemessene Siebträgergewicht nur bei kleiner Abweichung – sonst
/// könnte es mit Kaffeeresten im Sieb über viele Tage schleichend wandern.
constexpr float kPfLearnTolG = 1.5f;

// Taste "Siebträger tarieren" bei unruhigem Gewicht: erst tarieren (und das
// Siebträgergewicht übernehmen), wenn die Waage ruhig ist – höchstens so lange warten.
constexpr uint32_t kPfTareWaitMs = 3000;
uint32_t pfTareUntilMs = 0;  ///< 0 = keine wartende Siebträger-Tara
float pfTareRefG = NAN;      ///< Rohgewicht beim Drücken der Taste (Siebträger liegt auf)
// Mühlenstart: Der Siebträger wurde oft erst eine Sekunde vorher abgenommen, die Waage schwingt noch.
// Eine Tara träfe dann einen falschen Nullpunkt -> auf Ruhe warten, höchstens so lange.
constexpr uint32_t kGrindTareWaitMs = 3000;
uint32_t grindTareUntilMs = 0;  ///< 0 = keine offene Mühlen-Tara
float learnedPfG = NAN;      ///< dabei gemessenes Siebträgergewicht (holt takeLearnedPortafilter ab)

// Hinweise an die Oberflächen (Waage hat nicht tariert, Siebträger gespeichert …)
char noticeText[96] = "";
uint32_t noticeCount = 0;
float doseOffset = 0.0f;  ///< Dosier-Tara: wird zum Rohgewicht addiert
/// Neuer Dosier-Offset, der erst gilt, wenn die Waage die Tara ausgeführt hat – sonst
/// stünde bis dahin z. B. -Siebträger zusätzlich zum alten Gewicht (doppelt) da.
float pendingOffset = 0.0f;
bool offsetPending = false;
bool doseActive = false;
uint32_t lastPacketMs = 0;
int batteryPct = -1;
uint32_t packetCount = 0;
uint32_t invalidCount = 0;
uint32_t sentCount = 0;    ///< Diagnose: gesendete Befehle
uint32_t failedCount = 0;  ///< Diagnose: fehlgeschlagene Schreibvorgänge
char lastCmd[24] = "";     ///< Diagnose: zuletzt gesendete Befehlsfolge
uint8_t lastRaw[20];
size_t lastRawLen = 0;
char connectedName[scale::kNameLen] = "";   ///< geschützt durch mux (feste Puffer: kein
char connectedAddr[scale::kAddrLen] = "";   ///< malloc innerhalb der kritischen Abschnitte)

// --- Suche / Kopplung ---------------------------------------------------------
constexpr uint32_t kSearchSeconds = 5;      ///< Dauer einer vom Benutzer gestarteten Suche
constexpr size_t kMaxFound = 8;
std::atomic<bool> searchRequested{false};
std::atomic<bool> searchRunning{false};
std::atomic<bool> reconnectRequested{false};  ///< Kopplung geändert -> neu verbinden
scale::Found foundList[kMaxFound];          ///< geschützt durch mux
size_t foundCount = 0;

/// Ringpuffer (Zeit, Rohgewicht) für Durchfluss und Ruhe-Erkennung.
struct Sample { uint32_t ms; float g; };
constexpr size_t kSamples = 64;  ///< ~6 s bei 10 Messwerten/s (Brühkurve ab Bezugsbeginn)
Sample samples[kSamples];
size_t sampleHead = 0, sampleCount = 0;

// Befehls-Bits für pendingCmds
enum : uint8_t { kBitTare = 1, kBitStart = 2, kBitStop = 4, kBitReset = 8 };

Preferences prefs;
NimBLEClient* client = nullptr;
NimBLERemoteCharacteristic* notifyChr = nullptr;
NimBLERemoteCharacteristic* writeChr = nullptr;
uint32_t connectedAtMs = 0;
uint32_t lastHeartbeatMs = 0;
uint32_t tareCheckAtMs = 0;  ///< 0 = keine Tara-Prüfung offen
float weightAtTare = 0.0f;   ///< Rohgewicht beim Senden der Tara
uint8_t tareTries = 0;
uint32_t tareSentMs = 0;     ///< zuletzt gesendet (Warten auf ruhiges Gewicht)
/// So lange wird auf ruhiges Gewicht gewartet, bevor die Tara trotzdem bewertet wird.
constexpr uint32_t kTareStableWaitMs = 4000;
/// Tara zum Bezugsstart: nur so lange prüfen/wiederholen – danach läuft schon Kaffee
/// und eine späte Tara (oder rechnerischer Abzug) würde ihn aus dem Ertrag nehmen.
constexpr uint32_t kShotTareWindowMs = 2000;
std::atomic<bool> shotTareRequested{false};  ///< nächste gesendete Tara ist die zum Bezugsstart
bool tareIsShot = false;
uint32_t tareFirstSentMs = 0;
// Nach dem (Neu-)Verbinden: hat die Waage einen anderen Nullpunkt (aus- und eingeschaltet)?
bool checkReconnect = false;
float reconnectRefG = NAN;

/// Liegen aktuelle Gewichtsdaten vor? (Aufruf nur unter mux)
bool freshLocked() { return lastPacketMs && millis() - lastPacketMs < kStaleMs; }

void send(const Bytes& b) {
  if (!writeChr || b.empty()) return;
  // Mit Bestätigung, wenn die Waage das kann: ohne gehen schnell aufeinander
  // folgende Befehle (z. B. Timer stoppen + auf 0) bei der Felicita verloren.
  const bool ok = writeChr->writeValue(b.data(), b.size(), writeChr->canWrite());
  portENTER_CRITICAL(&mux);
  ++(ok ? sentCount : failedCount);
  portEXIT_CRITICAL(&mux);
}

/// Gewicht seit ~1 s ruhig (Aufruf unter mux).
bool stableLocked() {
  bool ok = freshLocked() && sampleCount >= 4;
  if (ok) {
    const Sample& last = samples[(sampleHead + kSamples - 1) % kSamples];
    float lo = last.g, hi = last.g;
    uint32_t span = 0;
    for (size_t i = 2; i <= sampleCount; ++i) {
      const Sample& s = samples[(sampleHead + kSamples - i) % kSamples];
      if (last.ms - s.ms > kStableWindowMs) break;
      lo = fminf(lo, s.g);
      hi = fmaxf(hi, s.g);
      span = last.ms - s.ms;
    }
    ok = span >= kStableWindowMs * 3 / 4 && hi - lo <= kStableRangeG;
  }
  return ok;
}
void setNotice(const char* text);
void logTare(const char* kind);

/// Wertet ein Datenpaket mit dem Protokoll der verbundenen Waage aus.
void onNotify(NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
  portENTER_CRITICAL(&mux);
  lastRawLen = len < sizeof(lastRaw) ? len : sizeof(lastRaw);
  memcpy(lastRaw, data, lastRawLen);
  portEXIT_CRITICAL(&mux);

  const Protocol* p = proto.load();
  Reading r;
  if (!p || !p->parse(data, len, r)) {
    portENTER_CRITICAL(&mux);
    ++invalidCount;
    portEXIT_CRITICAL(&mux);
    return;
  }
  const uint32_t now = millis();

  portENTER_CRITICAL(&mux);
  ++packetCount;
  if (r.battery >= 0) batteryPct = r.battery;
  bool scaleTared = false;
  if (r.hasWeight) {
    // Erster Wert nach dem (Neu-)Verbinden weit weg vom letzten: Die Waage war aus und hat
    // einen neuen Nullpunkt -> Dosier-Tara, Abzug und Siebträger-Erkennung gelten nicht mehr.
    if (checkReconnect) {
      checkReconnect = false;
      if (isnan(reconnectRefG) || fabsf(r.g - reconnectRefG) > 5.0f) {
        doseActive = false;
        doseOffset = 0.0f;
        offsetPending = false;
        pfTareUntilMs = 0;
        grindTareUntilMs = 0;
        pfPlaced = false;
        plateauG = NAN;
        filled.clear();
      }
    }
    lastWeight = r.g;
    lastPacketMs = now;
    // Tara ausgeführt (Gewicht auf ~0 gefallen) -> jetzt den neuen Dosier-Offset
    if (offsetPending && tareCheckAtMs && fabsf(r.g) < fmaxf(3.0f, fabsf(weightAtTare) * 0.5f)) {
      doseOffset = pendingOffset;
      offsetPending = false;
    }
    samples[sampleHead] = {now, r.g};
    sampleHead = (sampleHead + 1) % kSamples;
    if (sampleCount < kSamples) ++sampleCount;
    // Neues ruhiges Gewicht: Sprung gegenüber dem vorigen merken (Siebträger aufgelegt?)
    // Eigene Tara läuft (angefordert, noch nicht bestätigt oder gerade gesendet): der
    // Sprung auf 0 ist kein Auflegen -> erst danach neu anfangen.
    const bool ownTare = (pendingCmds.load() & kBitTare) || tareCheckAtMs || pfTareUntilMs ||
                         now - tareSentMs < 1500;
    if (ownTare) {
      plateauG = NAN;
    } else if (stableLocked()) {
      // Ruhig bei roh ≈ −Siebträger trotz Siebträger-Abzug (Anzeige ≈ −2 × Siebträger):
      // An der Waage wurde mit aufgelegtem Siebträger tariert, sie zieht ihn also schon
      // selbst ab -> nicht noch einmal abziehen.
      const float pf = conf.portafilterG;
      if (doseActive && !offsetPending && pf >= kMinPortafilterG && fabsf(doseOffset + pf) <= 1.0f &&
          fabsf(r.g + pf) <= kPfTolG) {
        doseOffset = 0.0f;
        plateauG = NAN;
        pfPlaced = false;
        scaleTared = true;
      }
      const bool canFill = conf.portafilterG >= kMinPortafilterG;
      if (isnan(plateauG)) {
        plateauG = r.g;
        if (canFill) filled.settled(NAN, r.g, conf.portafilterG, now);
      } else if (fabsf(r.g - plateauG) > kPlateauStepG) {
        pfPlaced = conf.portafilterG >= kMinPortafilterG && fabsf(r.g - plateauG - conf.portafilterG) <= 5.0f;
        if (canFill) filled.settled(r.g - plateauG, r.g, conf.portafilterG, now);
        pfBaseG = plateauG;
        plateauG = r.g;
      }
    }
  }
  portEXIT_CRITICAL(&mux);
  if (scaleTared) {
    Serial.printf("[scale] Tara an der Waage mit Siebträger erkannt (roh %.1f g) – Abzug entfernt\n", r.g);
    logTare("Tara an der Waage erkannt: Abzug entfernt");
    setNotice(TR("Tara an der Waage erkannt – Siebträger nicht doppelt abgezogen",
                 "Tare on the scale detected – portafilter not subtracted twice",
                 "Tare sur la balance détectée – porte-filtre pas soustrait deux fois",
                 "Tara en la báscula detectada – portafiltro no restado dos veces",
                 "Tara sulla bilancia rilevata – portafiltro non sottratto due volte"));
  }
}

/// Hinweis für Display und Webseite (wird dort kurz eingeblendet).
void setNotice(const char* text) {
  portENTER_CRITICAL(&mux);
  strlcpy(noticeText, text, sizeof(noticeText));
  ++noticeCount;
  portEXIT_CRITICAL(&mux);
}

/**
 * Gewicht des aufgelegten leeren Siebträgers (Aufruf unter mux, Gewicht ruhig):
 * auf leerer Waage tariert das Gewicht selbst, sonst der Sprung beim Auflegen.
 * @return Gewicht in g oder NAN, wenn es nicht zum gespeicherten passt
 */
float measurePortafilterLocked() {
  const float pf = conf.portafilterG;
  if (pf < kMinPortafilterG || isnan(lastWeight)) return NAN;
  float g = NAN;
  if (fabsf(lastWeight - pf) <= kPfTolG) g = lastWeight;
  else if (pfPlaced && !isnan(pfBaseG) && fabsf(lastWeight - pfBaseG - pf) <= kPfTolG) g = lastWeight - pfBaseG;
  return isnan(g) ? NAN : roundf(g * 10.0f) / 10.0f;
}

/// Nach einer Tara gilt die bisherige Siebträger-Erkennung nicht mehr (neuer Nullpunkt).
void forgetPlateau() {
  portENTER_CRITICAL(&mux);
  plateauG = NAN;
  pfPlaced = false;
  filled.clear();
  portEXIT_CRITICAL(&mux);
}

/// Wartenden Dosier-Offset übernehmen (Tara erledigt oder nicht mehr zu erwarten).
void applyPendingOffset() {
  portENTER_CRITICAL(&mux);
  if (offsetPending) {
    doseOffset = pendingOffset;
    offsetPending = false;
  }
  portEXIT_CRITICAL(&mux);
}

/// Merkt das Rohgewicht beim Tarieren, um den Erfolg später zu prüfen.
void armTareCheck(uint32_t now) {
  portENTER_CRITICAL(&mux);
  weightAtTare = isnan(lastWeight) ? 0.0f : lastWeight;
  portEXIT_CRITICAL(&mux);
  tareSentMs = now;
  tareFirstSentMs = now;
  tareIsShot = shotTareRequested.exchange(false);
  tareCheckAtMs = now + kTareCheckMs;
}

/// Tara im Diagnose-Verlauf festhalten (vor dem Ändern des Offsets aufrufen).
void logTare(const char* kind) {
  portENTER_CRITICAL(&mux);
  TareEvent& e = tareLog[tareLogN % kTareLog];
  e = {millis(), kind, lastWeight, lastWeight + doseOffset, pfPlaced};
  ++tareLogN;
  portEXIT_CRITICAL(&mux);
}


/**
 * Hat die Waage die Tara übernommen? Bewertet wird erst, wenn das Gewicht ruhig
 * ist (höchstens kTareStableWaitMs gewartet) – sonst sähe ein Finger auf der Waage
 * aus wie "inzwischen etwas abgestellt". Erneut gesendet wird nur, wenn die Waage
 * den Befehl offensichtlich ignoriert hat: Gewicht weder nahe 0 noch deutlich
 * verändert. Hilft auch das nicht, wird rechnerisch tariert.
 */
void checkTare(const Protocol* p, uint32_t now) {
  if (!tareCheckAtMs || static_cast<int32_t>(now - tareCheckAtMs) < 0) return;
  portENTER_CRITICAL(&mux);
  const float w = freshLocked() ? lastWeight : NAN;
  const bool calm = stableLocked();
  portEXIT_CRITICAL(&mux);
  if (isnan(w)) {  // keine Daten: nichts zu prüfen
    applyPendingOffset();
    tareCheckAtMs = 0;
    return;
  }
  const bool lateShot = tareIsShot && now - tareFirstSentMs > kShotTareWindowMs;
  if (!calm && now - tareSentMs < kTareStableWaitMs && !lateShot) {
    tareCheckAtMs = now + 200;  // Gewicht bewegt sich noch
    return;
  }
  const bool zeroed = fabsf(w) < fmaxf(3.0f, fabsf(weightAtTare) * 0.5f);
  const bool changed = calm && fabsf(w - weightAtTare) > kTareChangedG;
  if (zeroed || changed) {
    applyPendingOffset();
    tareCheckAtMs = 0;
    return;
  }
  if (lateShot) {
    // Bezug läuft schon: lieber nichts mehr tun als den ersten Kaffee abzuziehen
    Serial.printf("[scale] Tara zum Bezugsstart nicht bestätigt (%.1f g) – keine weitere Tara\n", w);
    applyPendingOffset();
    tareCheckAtMs = 0;
    return;
  }
  if (tareTries >= kTareRetries) {
    // Waage tariert nicht: das jetzige Gewicht rechnerisch abziehen
    logTare("Waage tarierte nicht: rechnerisch");
    applyPendingOffset();
    portENTER_CRITICAL(&mux);
    doseOffset -= lastWeight;
    portEXIT_CRITICAL(&mux);
    forgetPlateau();
    Serial.printf("[scale] Tara nicht übernommen – %.1f g werden rechnerisch abgezogen\n", w);
    setNotice(TR("Waage hat nicht tariert – Gewicht wird abgezogen", "Scale did not tare – weight is subtracted", "La balance n’a pas taré – poids soustrait", "La báscula no taró – se resta el peso", "La bilancia non ha tarato – peso sottratto"));
    tareCheckAtMs = 0;
    return;
  }
  ++tareTries;
  Serial.printf("[scale] Tara nicht übernommen (%.1f g) – Versuch %u\n", w, tareTries + 1);
  send(p->command(Cmd::Tare));
  tareSentMs = now;
  tareCheckAtMs = now + kTareCheckMs;
}

/// Wartende Siebträger-Tara: sobald ruhig (oder nach kPfTareWaitMs) Gewicht übernehmen und tarieren.
void handlePfTare(uint32_t now) {
  if (!pfTareUntilMs) return;
  portENTER_CRITICAL(&mux);
  const bool calm = stableLocked();
  const bool timeout = static_cast<int32_t>(now - pfTareUntilMs) >= 0;
  // Siebträger schon wieder abgenommen: Die leere Waage zu tarieren, ließe ihn später als Kaffeemehl zählen
  const bool gone = lastWeight < pfTareRefG - conf.portafilterG * 0.5f;
  float g = NAN;
  if (calm && !gone) g = measurePortafilterLocked();
  if (calm || timeout || gone) {
    pfTareUntilMs = 0;
    if (!isnan(g) && fabsf(g - conf.portafilterG) <= kPfLearnTolG) learnedPfG = g;
  }
  portEXIT_CRITICAL(&mux);
  if (pfTareUntilMs) return;
  if (!calm || gone) {
    // Nie ruhig geworden (Siebträger bewegt) oder abgenommen: lieber nicht tarieren –
    // sonst wird z. B. mit angehobenem Siebträger auf 0 gesetzt.
    portENTER_CRITICAL(&mux);
    doseActive = false;
    doseOffset = 0.0f;
    offsetPending = false;
    portEXIT_CRITICAL(&mux);
    if (gone) setNotice(TR("Siebträger zu früh abgenommen – nicht tariert", "Portafilter removed too early – not tared", "Porte-filtre retiré trop tôt – pas tarée", "Portafiltro retirado demasiado pronto – sin tarar", "Portafiltro tolto troppo presto – non tarata"));
    else setNotice(TR("Waage nicht ruhig – nicht tariert, bitte erneut drücken", "Scale not steady – not tared, please press again", "Balance instable – pas tarée, réessayer", "Báscula inestable – sin tarar, pulsa de nuevo", "Bilancia instabile – non tarata, premi di nuovo"));
    return;
  }
  logTare("Siebtraeger aufgelegt: 0 (nach Warten)");
  forgetPlateau();
  ++tares;
  pendingCmds |= kBitTare;
}

/**
 * Wurde eben mit aufgelegtem Siebträger tariert, zeigt die Waage ohne ihn schon -Siebträger, und zwar
 * den gewogenen. Dann bleibt diese Tara und nur die Dosier-Anzeige startet.
 * @return false = nicht so tariert
 */
bool keepPortafilterTare(uint32_t now) {
  portENTER_CRITICAL(&mux);
  // Dosier-Modus ohne Abzug: Der Siebträger lag sicher auf der Waage, auch wenn er etwas anders wiegt
  // als gespeichert (anderes Sieb). Nach einer gewöhnlichen Tara muss das Gewicht genauer passen.
  const float tolG = doseActive ? kPfTolG : kPfLearnTolG;
  // Angeforderte Tara noch nicht ausgeführt: Das Gewicht gilt gleich nicht mehr
  const bool open = offsetPending || (pendingCmds.load() & kBitTare) || (!doseActive && tareCheckAtMs);
  const bool keep = freshLocked() && !open && conf.portafilterG >= kMinPortafilterG && doseOffset == 0.0f &&
                    now - tareSentMs < cfg::kDoseValidMs && fabsf(lastWeight + conf.portafilterG) <= tolG;
  if (keep) doseActive = true;
  portEXIT_CRITICAL(&mux);
  if (!keep) return false;
  tareCheckAtMs = 0;  // ausgeführt, nicht wiederholen
  logTare("Muehle: Tara mit Siebtraeger bleibt");
  return true;
}

/// Offene Mühlen-Tara (tareForGrinder): entscheiden, sobald klar ist, was auf der Waage liegt.
void handleGrindTare(uint32_t now) {
  if (!grindTareUntilMs) return;
  if (keepPortafilterTare(now)) {
    grindTareUntilMs = 0;
    return;
  }
  // Leerer Siebträger liegt auf (oder die Taste wartet noch auf Ruhe – die Mühle vibriert): sofort auf 0,
  // der Kaffee fällt gleich darauf
  if (scale::pfTarePending() || scale::portafilterOnScale(kPfTolG)) {
    scale::tareWithPortafilter();
    return;
  }
  portENTER_CRITICAL(&mux);
  const bool wait = conf.portafilterG >= kMinPortafilterG && !stableLocked();
  portEXIT_CRITICAL(&mux);
  if (wait && static_cast<int32_t>(now - grindTareUntilMs) < 0) return;
  scale::tareForDose();
}

/// Sendet vorgemerkte Befehle und ggf. das Lebenszeichen an die Waage.
void sendPending() {
  const Protocol* p = proto.load();
  if (!p || !writeChr) return;
  const uint32_t now = millis();
  if (p->heartbeatMs() && now - lastHeartbeatMs >= p->heartbeatMs()) {
    send(p->heartbeat());
    lastHeartbeatMs = now;
  }
  checkTare(p, now);
  handlePfTare(now);
  handleGrindTare(now);

  const uint8_t cmds = pendingCmds.exchange(0);
  if (!cmds) return;
  // Reihenfolge: tarieren, Timer stoppen, auf 0 setzen, starten
  const struct { uint8_t bit; Cmd cmd; } order[] = {
      {kBitTare, Cmd::Tare}, {kBitStop, Cmd::TimerStop},
      {kBitReset, Cmd::TimerReset}, {kBitStart, Cmd::TimerStart}};
  static const char* const kCmdNames[] = {"Tara", "Start", "Stopp", "Null"};
  String names;
  for (const auto& o : order) {
    if (cmds & o.bit) {
      names += names.isEmpty() ? "" : "+";
      names += kCmdNames[static_cast<int>(o.cmd)];
      if (o.cmd == Cmd::Tare) {
        tareTries = 0;
        armTareCheck(now);
      }
      send(p->command(o.cmd));
      vTaskDelay(pdMS_TO_TICKS(200));  // Waage braucht Zeit zwischen Befehlen
    }
  }
  Serial.printf("[scale] gesendet: %s\n", names.c_str());
  portENTER_CRITICAL(&mux);
  strlcpy(lastCmd, names.c_str(), sizeof(lastCmd));
  portEXIT_CRITICAL(&mux);
}

/// Kopiert einen Text sicher in einen festen Puffer.
template <size_t N>
void copyStr(char (&dst)[N], const char* src) {
  strlcpy(dst, src ? src : "", N);
}

/// Übernimmt die Waagen aus einem Suchlauf in die Liste (stärkstes Signal zuerst).
void collectFound(NimBLEScanResults& results);

bool isScaleName(String name) {
  name.toUpperCase();
  for (const char* prefix : kNamePrefixes) {
    if (name.startsWith(prefix)) return true;
  }
  return false;
}

/// Sucht eine Characteristic in allen Services der verbundenen Waage.
/// Fragt nicht per Funk nach (getCharacteristic() täte das für jede unbekannte Kennung,
/// bei allen Protokollen zusammen dauert das bis zu 30 s): vorher readChars() aufrufen.
NimBLERemoteCharacteristic* findChar(const NimBLEUUID& uuid) {
  for (NimBLERemoteService* svc : *blebus::services(client, false)) {
    for (NimBLERemoteCharacteristic* c : svc->getCharacteristics(false)) {
      if (c->getUUID() == uuid) return c;
    }
  }
  return nullptr;
}

/// Liest alle Dienste und Characteristics der verbundenen Waage einmal.
void readChars() {
  for (NimBLERemoteService* svc : *blebus::services(client, true)) svc->getCharacteristics(true);
}

void disconnect() {
  proto = nullptr;
  notifyChr = writeChr = nullptr;
  if (client && client->isConnected()) client->disconnect();
}

void collectFound(NimBLEScanResults& results) {
  scale::Found list[kMaxFound];
  size_t n = 0;
  for (int i = 0; i < results.getCount(); ++i) {
    auto&& dev = blebus::device(results, i);
    const String name = dev.getName().c_str();
    if (!isScaleName(name)) continue;
    scale::Found f;
    copyStr(f.name, name.c_str());
    copyStr(f.addr, dev.getAddress().toString().c_str());
    f.rssi = dev.getRSSI();
    // nach Signalstärke einsortieren (stärkstes zuerst), höchstens kMaxFound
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

/// Sucht eine unterstützte Waage und verbindet sich. true = verbunden.
bool findAndConnect() {
  state = scale::State::Scanning;
  blebus::Guard lock;  // Suche und Verbindungsaufbau nicht parallel zur Maschine
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);  // Name steht oft erst in der Scan-Antwort
  scan->setInterval(100);
  scan->setWindow(99);
  // Gekoppelt: nur genau diese Adresse. Sonst die erste Waage mit passendem Namen.
  const scale::Config c = scale::config();
  const String bound = c.boundAddr;
  const uint32_t scanMs = millis();
  NimBLEScanResults results = blebus::scan(scan, kScanSeconds, c.boundAddr);
  collectFound(results);

  NimBLEAddress address;
  String name;
  bool found = false;
  for (int i = 0; i < results.getCount() && !found; ++i) {
    auto&& dev = blebus::device(results, i);
    const String n = dev.getName().c_str();
    const String a = dev.getAddress().toString().c_str();
    if (bound.isEmpty() ? isScaleName(n) : a.equalsIgnoreCase(bound)) {
      address = dev.getAddress();
      name = n.isEmpty() ? String(c.boundName) : n;
      found = true;
    }
  }
  scan->clearResults();
  if (!found || !scale::config().enabled) return false;  // während der Suche abgeschaltet?

  state = scale::State::Connecting;
  if (!client) {
    client = NimBLEDevice::createClient();
    client->setConnectTimeout(5000);  // Millisekunden (esp-nimble-cpp 2.x)
  }
  const uint32_t connectMs = millis();
  if (!client->connect(address)) return false;

  // Protokoll an den vorhandenen Characteristics erkennen.
  const uint32_t readMs = millis();
  readChars();
  const Protocol* p = nullptr;
  for (const Protocol* cand : kProtocols) {
    NimBLERemoteCharacteristic* n = findChar(cand->notifyUuid());
    NimBLERemoteCharacteristic* w = findChar(cand->writeUuid());
    if (n && w && (n->canNotify() || n->canIndicate())) {
      p = cand;
      notifyChr = n;
      writeChr = w;
      break;
    }
  }
  if (!p || !notifyChr->subscribe(notifyChr->canNotify(), onNotify)) {
    Serial.printf("[scale] %s: unbekanntes Protokoll / kein Datenkanal\n", name.c_str());
    disconnect();
    return false;
  }
  portENTER_CRITICAL(&mux);
  copyStr(connectedName, name.c_str());
  copyStr(connectedAddr, address.toString().c_str());
  sampleCount = 0;
  batteryPct = -1;
  lastPacketMs = 0;
  reconnectRefG = lastWeight;  // letzter Wert vor der Trennung
  checkReconnect = true;
  portEXIT_CRITICAL(&mux);
  proto = p;
  p->start();
  connectedAtMs = lastHeartbeatMs = millis();
  Serial.printf("[scale] verbunden mit %s (%s, Protokoll %s), Suche %.1f s, Verbindung %.1f s, Abfrage %.1f s\n",
                name.c_str(), address.toString().c_str(), p->name(), (connectMs - scanMs) / 1000.0f,
                (readMs - connectMs) / 1000.0f, (millis() - readMs) / 1000.0f);
  return true;
}

/// Waagen-Task: Verbindung halten, Befehle senden.
void scaleTask(void*) {
  for (;;) {
    if (!scale::config().enabled) {
      disconnect();
      searchRequested = false;  // ohne Bluetooth keine Suche
      state = scale::State::Off;
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (!blebus::init()) {
      vTaskDelay(pdMS_TO_TICKS(5000));
      continue;
    }
    // Vom Benutzer gestartete Suche (auch während einer Verbindung möglich)
    if (searchRequested.exchange(false)) {
      searchRunning = true;
      blebus::Guard lock;
      NimBLEScan* scan = NimBLEDevice::getScan();
      scan->setActiveScan(true);
      scan->setInterval(100);
      scan->setWindow(99);
      NimBLEScanResults results = blebus::scan(scan, kSearchSeconds);
      collectFound(results);
      scan->clearResults();
      searchRunning = false;
    }
    // Kopplung geändert: bestehende Verbindung trennen, neu (gezielt) verbinden
    if (reconnectRequested.exchange(false)) disconnect();
    if (client && client->isConnected() && proto.load()) {
      // Verbunden, aber keine Daten mehr (z. B. Anmeldung verloren) -> neu verbinden
      portENTER_CRITICAL(&mux);
      const uint32_t since = lastPacketMs ? lastPacketMs : connectedAtMs;
      portEXIT_CRITICAL(&mux);
      if (millis() - since > kSilentMs) {
        Serial.println("[scale] keine Daten – verbinde neu");
        disconnect();
        continue;
      }
      state = scale::State::Connected;
      sendPending();
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    disconnect();
    if (!findAndConnect()) vTaskDelay(pdMS_TO_TICKS(kRetryMs));
  }
}

}  // namespace

namespace scale {

void begin() {
  prefs.begin("scale", false);
  conf.enabled = prefs.getBool("enabled", false);
  conf.autoTare = prefs.getBool("autoTare", true);
  conf.syncTimer = prefs.getBool("syncTimer", false);
  conf.grindTare = prefs.getBool("grindTare", false);
  conf.portafilterG = prefs.getFloat("pfG", 0.0f);
  prefs.getString("bAddr", conf.boundAddr, sizeof(conf.boundAddr));
  prefs.getString("bName", conf.boundName, sizeof(conf.boundName));
  // Eigener Task auf Core 0 (niedrige Priorität): Suche/Verbindungsaufbau
  // blockieren einige Sekunden und dürfen Display und Erkennung nicht stören.
  xTaskCreatePinnedToCore(scaleTask, "scale", 6144, nullptr, 1, nullptr, 0);
}

Config config() {
  portENTER_CRITICAL(&mux);
  const Config c = conf;
  portEXIT_CRITICAL(&mux);
  return c;
}

void setConfig(const Config& in) {
  Config c = in;
  c.portafilterG = isfinite(in.portafilterG) ? constrain(in.portafilterG, 0.0f, 2000.0f) : 0.0f;
  portENTER_CRITICAL(&mux);
  conf = c;
  portEXIT_CRITICAL(&mux);
  // Speichern außerhalb des kritischen Abschnitts (NVS-Zugriff, malloc)
  prefs.putBool("enabled", c.enabled);
  prefs.putBool("autoTare", c.autoTare);
  prefs.putBool("syncTimer", c.syncTimer);
  prefs.putBool("grindTare", c.grindTare);
  prefs.putFloat("pfG", c.portafilterG);
  prefs.putString("bAddr", c.boundAddr);
  prefs.putString("bName", c.boundName);
}

const char* stateText() {
  if (blebus::blockedAfterCrash()) return TR("Bluetooth-Fehler", "Bluetooth error", "Erreur Bluetooth", "Error de Bluetooth", "Errore Bluetooth");
  switch (::state.load()) {
    case State::Off:        return TR("aus", "off", "arrêt", "apagado", "spento");
    case State::Scanning:   return TR("sucht …", "searching …", "recherche …", "buscando …", "ricerca …");
    case State::Connecting: return TR("verbindet …", "connecting …", "connexion …", "conectando …", "connessione …");
    case State::Connected:  return TR("verbunden", "connected", "connecté", "conectado", "collegato");
  }
  return "?";
}

bool connected() { return ::state.load() == State::Connected; }

float weight() {
  portENTER_CRITICAL(&mux);
  const float w = freshLocked() ? lastWeight + doseOffset : NAN;
  portEXIT_CRITICAL(&mux);
  return connected() ? w : NAN;
}

bool stable() {
  portENTER_CRITICAL(&mux);
  const bool ok = stableLocked();
  portEXIT_CRITICAL(&mux);
  return ok && connected();
}

float flowRate(float maxGs) {
  // Steigung zwischen dem neuesten Wert und dem Wert vor ~1 s
  portENTER_CRITICAL(&mux);
  float rate = 0.0f;
  if (sampleCount >= 2) {
    const Sample& last = samples[(sampleHead + kSamples - 1) % kSamples];
    for (size_t i = 2; i <= sampleCount; ++i) {
      const Sample& s = samples[(sampleHead + kSamples - i) % kSamples];
      if (last.ms - s.ms >= kFlowWindowMs || i == sampleCount) {
        const uint32_t dt = last.ms - s.ms;
        if (dt > 200) rate = (last.g - s.g) * 1000.0f / dt;
        // Sprünge (Tara, Tasse aufgestellt) sind kein Durchfluss
        if (rate < 0.0f || rate > maxGs) rate = 0.0f;
        break;
      }
    }
  }
  const bool fresh = freshLocked();
  portEXIT_CRITICAL(&mux);
  return fresh && connected() ? rate : 0.0f;
}

size_t samplesSince(uint32_t afterMs, WeightSample* out, size_t max) {
  size_t n = 0;
  portENTER_CRITICAL(&mux);
  if (freshLocked()) {
    for (size_t i = sampleCount; i > 0 && n < max; --i) {  // älteste zuerst
      const Sample& s = samples[(sampleHead + kSamples - i) % kSamples];
      if (static_cast<int32_t>(s.ms - afterMs) > 0) out[n++] = {s.ms, s.g + doseOffset};
    }
  }
  portEXIT_CRITICAL(&mux);
  return connected() ? n : 0;
}

int battery() {
  portENTER_CRITICAL(&mux);
  const int b = batteryPct;
  portEXIT_CRITICAL(&mux);
  return connected() ? b : -1;
}

String deviceName() {
  char n[kNameLen];
  portENTER_CRITICAL(&mux);
  memcpy(n, connectedName, sizeof(n));
  portEXIT_CRITICAL(&mux);
  return n;
}

String deviceAddress() {
  char a[kAddrLen];
  portENTER_CRITICAL(&mux);
  memcpy(a, connectedAddr, sizeof(a));
  portEXIT_CRITICAL(&mux);
  return a;
}

void startSearch() { searchRequested = true; }

bool searching() { return searchRequested.load() || searchRunning.load(); }

std::vector<Found> found() {
  Found list[kMaxFound];
  size_t n;
  Found current;
  portENTER_CRITICAL(&mux);
  memcpy(list, foundList, sizeof(list));
  n = foundCount;
  memcpy(current.name, connectedName, sizeof(current.name));
  memcpy(current.addr, connectedAddr, sizeof(current.addr));
  portEXIT_CRITICAL(&mux);
  std::vector<Found> out(list, list + n);
  // Eine verbundene Waage kündigt sich nicht mehr an und fehlt deshalb in der
  // Suche -> vorne einfügen (rssi 0 = "verbunden").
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
  // Mit einer anderen Waage verbunden? -> trennen, der Task verbindet gezielt neu
  if (connected() && !deviceAddress().equalsIgnoreCase(addr)) reconnectRequested = true;
  Serial.printf("[scale] gekoppelt mit %s (%s)\n", name, addr);
}

void unbind() {
  Config c = config();
  c.boundAddr[0] = c.boundName[0] = '\0';
  setConfig(c);
  Serial.println("[scale] Kopplung gelöst – erste passende Waage");
}

const char* model() {
  const Protocol* p = proto.load();
  return p && connected() ? p->name() : "";
}

void tare() {
  logTare("Tara");
  forgetPlateau();
  pfTareUntilMs = 0;
  clearDoseOffset();
  ++tares;
  pendingCmds |= kBitTare;
}

void tareForShot() {
  shotTareRequested = true;
  tare();
}

bool pfTarePending() { return pfTareUntilMs != 0; }

bool tarePending() {
  portENTER_CRITICAL(&mux);
  const bool p = offsetPending || pfTareUntilMs;
  portEXIT_CRITICAL(&mux);
  return p;
}

void tareForDose() {
  logTare("Muehle: -Siebtraeger");
  forgetPlateau();
  portENTER_CRITICAL(&mux);
  pfTareUntilMs = 0;
  grindTareUntilMs = 0;
  pendingOffset = -conf.portafilterG;  // gilt erst, wenn die Waage tariert hat
  offsetPending = true;
  doseActive = true;
  portEXIT_CRITICAL(&mux);
  ++tares;
  pendingCmds |= kBitTare;
}

void tareForGrinder() {
  const uint32_t until = millis() + kGrindTareWaitMs;
  grindTareUntilMs = until ? until : 1;
}

void tareWithPortafilterWhenStable() {
  portENTER_CRITICAL(&mux);
  pendingOffset = 0.0f;
  offsetPending = true;
  doseActive = true;
  pfTareRefG = lastWeight;
  grindTareUntilMs = 0;
  pfTareUntilMs = millis() + kPfTareWaitMs;
  if (!pfTareUntilMs) pfTareUntilMs = 1;
  portEXIT_CRITICAL(&mux);
}

bool takeLearnedPortafilter(float& g) {
  portENTER_CRITICAL(&mux);
  g = learnedPfG;
  learnedPfG = NAN;
  portEXIT_CRITICAL(&mux);
  return !isnan(g);
}

uint32_t noticeSeq() {
  portENTER_CRITICAL(&mux);
  const uint32_t n = noticeCount;
  portEXIT_CRITICAL(&mux);
  return n;
}

String notice() {
  char buf[sizeof(noticeText)];
  portENTER_CRITICAL(&mux);
  memcpy(buf, noticeText, sizeof(buf));
  portEXIT_CRITICAL(&mux);
  return buf;
}

void notify(const char* text) { setNotice(text); }

void tareWithPortafilter() {
  logTare("Siebtraeger aufgelegt: 0");
  forgetPlateau();
  portENTER_CRITICAL(&mux);
  pfTareUntilMs = 0;
  grindTareUntilMs = 0;
  pendingOffset = 0.0f;
  offsetPending = true;
  doseActive = true;
  portEXIT_CRITICAL(&mux);
  ++tares;
  pendingCmds |= kBitTare;
}

float storePortafilterOnScale(float tolG) {
  (void)tolG;  // Toleranz: kPfTolG
  if (!portafilterOnScale(kPfTolG) || !stable()) return NAN;
  portENTER_CRITICAL(&mux);
  float g = measurePortafilterLocked();
  if (!isnan(g) && fabsf(g - conf.portafilterG) > kPfLearnTolG) g = NAN;  // zu weit weg: nicht übernehmen
  portEXIT_CRITICAL(&mux);
  if (!isnan(g)) savePortafilter(g);
  return g;
}

void savePortafilter(float g) {
  Config c = config();
  if (isnan(g)) return;
  if (fabsf(g - c.portafilterG) >= 0.05f) {
    c.portafilterG = g;
    setConfig(c);
    Serial.printf("[scale] Siebträger: %.1f g (beim Tarieren übernommen)\n", g);
  }
  ++pfWeighed;  // erst nach dem Speichern: Der Abgleich mit dem Brühprofil läuft in einem anderen Aufruf
}

void setPortafilter(float g) {
  portENTER_CRITICAL(&mux);
  const float before = conf.portafilterG;
  conf.portafilterG = g;
  // Leer tariert, der Siebträger wird abgezogen: ab jetzt der andere
  if (before >= kMinPortafilterG) {
    if (doseActive && !offsetPending && fabsf(doseOffset + before) <= 1.0f) doseOffset = -g;
    if (offsetPending && fabsf(pendingOffset + before) <= 1.0f) pendingOffset = -g;
  }
  filled.portafilter(g, millis());
  portEXIT_CRITICAL(&mux);
  prefs.putFloat("pfG", g);
  Serial.printf("[scale] Siebträger: %.1f g (aus dem Brühprofil)\n", g);
}

uint32_t portafilterWeighed() { return pfWeighed; }

bool portafilterOnScale(float tolG) {
  const float pf = config().portafilterG;  // conf nur unter mux lesen
  if (!connected() || pf < kMinPortafilterG || pfTareUntilMs) return false;
  const float w = weight();
  if (isnan(w)) return false;
  // Dosier-Modus mit plausiblem Kaffeemehl (0–40 g): alles in Ordnung, nichts anbieten.
  // Sonst (Siebträger statt Mehl, -Siebträger …) ging die Tara schief -> wie ohne
  // Dosier-Modus prüfen, ob der leere Siebträger daliegt.
  if (doseMode() && w > -2.0f && w <= cfg::kMaxDoseG) return false;
  // Gewicht selbst (auf leerer Waage tariert) oder der letzte Sprung beim Auflegen
  // (z. B. nach dem Bezug mit Tasse tariert, oder mit Siebträger tariert und wieder aufgelegt)
  portENTER_CRITICAL(&mux);
  // Der Sprung zählt nur, solange das Gewicht noch dort liegt: Nach dem Abnehmen wird pfPlaced
  // erst neu bewertet, wenn die Waage wieder ruhig ist (bis zu 2 s).
  const bool placed = pfPlaced && fabsf(lastWeight - plateauG) <= kPfTolG;
  portEXIT_CRITICAL(&mux);
  return fabsf(w - pf) <= tolG || placed;
}

void clearDoseOffset() {
  portENTER_CRITICAL(&mux);
  grindTareUntilMs = 0;
  doseOffset = 0.0f;
  offsetPending = false;
  doseActive = false;
  filled.clear();
  portEXIT_CRITICAL(&mux);
}

latedose::Weighed filledPortafilter() {
  portENTER_CRITICAL(&mux);
  const latedose::Weighed w = filled;
  portEXIT_CRITICAL(&mux);
  return connected() ? w : latedose::Weighed{};
}

bool doseMode() {
  portENTER_CRITICAL(&mux);
  const bool d = doseActive;
  portEXIT_CRITICAL(&mux);
  return d;
}

uint32_t tareCount() { return tares.load(); }

bool learnPortafilter() {
  if (!stable()) return false;
  portENTER_CRITICAL(&mux);
  const float raw = lastWeight;
  filled.clear();  // galt für das alte Siebträgergewicht
  portEXIT_CRITICAL(&mux);
  if (isnan(raw) || raw < kMinPortafilterG) return false;
  Config c = config();
  c.portafilterG = roundf(raw * 10.0f) / 10.0f;
  setConfig(c);
  ++pfWeighed;
  Serial.printf("[scale] Siebträger: %.1f g\n", c.portafilterG);
  return true;
}

void timerStart() { pendingCmds |= kBitStart; }
void timerStop() { pendingCmds |= kBitStop; }
void timerReset() { pendingCmds |= kBitReset; }

void diagnostics(String& out) {
  char buf[160];
  uint8_t raw[20];
  size_t rawLen;
  uint32_t packets, invalid, sent, failed;
  char cmd[sizeof(lastCmd)];
  portENTER_CRITICAL(&mux);  // nur kopieren – String-Anhängen (malloc) erst danach
  rawLen = lastRawLen;
  memcpy(raw, lastRaw, rawLen);
  packets = packetCount;
  invalid = invalidCount;
  sent = sentCount;
  failed = failedCount;
  memcpy(cmd, lastCmd, sizeof(cmd));
  const Config c = conf;
  portEXIT_CRITICAL(&mux);

  snprintf(buf, sizeof(buf),
           "Waage: %s%s%s%s%s, Pakete %lu (ungueltig %lu), Gewicht %.2f g, Akku %d%%, "
           "Siebtraeger %.1f g%s\n",
           stateText(), connected() ? " mit " : "", connected() ? deviceName().c_str() : "",
           connected() ? " / " : "", model(), (unsigned long)packets, (unsigned long)invalid,
           weight(), battery(), c.portafilterG, doseMode() ? " (Dosier-Tara aktiv)" : "");
  out += buf;
  snprintf(buf, sizeof(buf), "  Kopplung: %s%s%s%s\n", c.boundAddr[0] ? c.boundName : "keine (erste passende Waage)",
           c.boundAddr[0] ? " (" : "", c.boundAddr, c.boundAddr[0] ? ")" : "");
  out += buf;
  snprintf(buf, sizeof(buf), "  Befehle: gesendet %lu, fehlgeschlagen %lu, zuletzt %s\n", (unsigned long)sent,
           (unsigned long)failed, cmd[0] ? cmd : "-");
  out += buf;
  {
    TareEvent log[kTareLog];
    size_t n;
    portENTER_CRITICAL(&mux);
    n = tareLogN;
    memcpy(log, tareLog, sizeof(log));
    portEXIT_CRITICAL(&mux);
    const uint32_t now = millis();
    for (size_t k = 0; k < std::min(n, kTareLog); ++k) {  // neueste zuerst
      const TareEvent& e = log[(n - 1 - k) % kTareLog];
      snprintf(buf, sizeof(buf), "  %s vor %lu s: %s (roh %.1f g, angezeigt %.1f g%s)\n", k ? "     " : "Taras:",
               (unsigned long)((now - e.ms) / 1000), e.kind, e.raw, e.shown, e.pfPlaced ? ", Siebtraeger erkannt" : "");
      out += buf;
    }
  }
  if (rawLen) {
    out += "  Letztes Paket:";
    for (size_t i = 0; i < rawLen; ++i) {
      snprintf(buf, sizeof(buf), " %02X", raw[i]);
      out += buf;
    }
    out += '\n';
  }
}

}  // namespace scale
