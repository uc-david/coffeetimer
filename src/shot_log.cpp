// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file shot_log.cpp
 * @brief Implementierung der Bezugs-Aufzeichnung auf microSD.
 */
#include "shot_log.h"

#ifdef COFFEE_TAB5

#include <FS.h>
#include <Preferences.h>
#include <SD.h>
#include <SPI.h>

namespace {

// microSD des Tab5 im SPI-Modus
constexpr int kPinCs = 42;
constexpr int kPinSck = 43;
constexpr int kPinMosi = 44;
constexpr int kPinMiso = 39;
constexpr uint32_t kSpiHz = 20000000;

constexpr const char* kDir = "/coffeetimer";
constexpr const char* kCurveDir = "/coffeetimer/kurven";
constexpr const char* kSummary = "/coffeetimer/bezuege.csv";

bool mounted = false;
bool spiStarted = false;
uint32_t saved = 0;
char last[96] = "";

bool mount() {
  if (!spiStarted) {
    SPI.begin(kPinSck, kPinMiso, kPinMosi, kPinCs);
    spiStarted = true;
  }
  if (!SD.begin(kPinCs, SPI, kSpiHz, "/sd", 5)) {
    SD.end();
    return false;
  }
  if (SD.cardType() == CARD_NONE) {
    SD.end();
    return false;
  }
  Serial.printf("[sd] Karte bereit: %llu MB\n", SD.totalBytes() / (1024ULL * 1024ULL));
  return true;
}

/// Nächste laufende Nummer (bleibt über Neustarts erhalten).
uint32_t nextNumber() {
  Preferences p;
  p.begin("shotlog", false);
  const uint32_t n = p.getUInt("n", 0) + 1;
  p.putUInt("n", n);
  p.end();
  return n;
}

/// Zahl oder leer (NAN), für CSV.
String num(float v, int decimals) { return isnan(v) ? String() : String(v, decimals); }

/// Text für CSV: Trennzeichen und Anführungszeichen entschärfen.
String csvText(const char* s) {
  String t = s;
  t.replace("\"", "'");
  return "\"" + t + "\"";
}

}  // namespace

namespace shotlog {

void begin() { mounted = mount(); }

bool check() {
  if (mounted) {
    // Karte noch da? Nach dem Herausziehen (oder Wechsel) schlägt das Öffnen fehl.
    File root = SD.open("/");
    const bool ok = static_cast<bool>(root);
    root.close();
    if (ok) return true;
    SD.end();
    mounted = false;
  }
  mounted = mount();
  return mounted;
}

bool available() { return mounted; }

uint32_t usedMb() { return mounted ? SD.usedBytes() / (1024ULL * 1024ULL) : 0; }
uint32_t totalMb() { return mounted ? SD.totalBytes() / (1024ULL * 1024ULL) : 0; }

uint32_t savedCount() { return saved; }

const char* lastFile() { return last; }

bool save(const ShotRecord& rec, const ShotInfo& info, const Point* pts, size_t n) {
  if (!check()) return false;
  if (!SD.exists(kDir)) SD.mkdir(kDir);
  if (!SD.exists(kCurveDir)) SD.mkdir(kCurveDir);

  // Zeitpunkt des Bezugs (ohne NTP-Zeit nur die Nummer)
  char date[24] = "", stamp[24] = "unbekannt";
  if (rec.endEpoch > cfg::kValidEpoch) {
    struct tm t;
    localtime_r(&rec.endEpoch, &t);
    strftime(date, sizeof(date), "_%Y-%m-%d_%H-%M-%S", &t);
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &t);
  }
  char path[96];
  snprintf(path, sizeof(path), "%s/%04lu%s.csv", kCurveDir, (unsigned long)nextNumber(), date);

  const float ratio = (!isnan(rec.weightG) && !isnan(rec.doseG) && rec.doseG > 0.1f) ? rec.weightG / rec.doseG : NAN;

  File f = SD.open(path, FILE_WRITE);
  if (!f) {
    Serial.printf("[sd] %s kann nicht angelegt werden\n", path);
    SD.end();
    mounted = false;
    return false;
  }
  f.printf("# Coffee Timer - Bezug\n");
  f.printf("# Zeitpunkt: %s\n", stamp);
  f.printf("# Bezugszeit_s: %.1f\n", rec.durationMs / 1000.0f);
  f.printf("# Zeit_von: %s\n", info.fromMachine ? "Maschine" : "Mikrofon/Vibration");
  if (!isnan(rec.doseG)) f.printf("# Dosis_g: %.1f\n", rec.doseG);
  if (!isnan(rec.weightG)) f.printf("# Ertrag_g: %.1f\n", rec.weightG);
  if (!isnan(ratio)) f.printf("# Verhaeltnis: 1:%.2f\n", ratio);
  f.printf("# Profil: %s\n", info.profile);
  if (info.machine[0]) f.printf("# Maschine: %s\n", info.machine);
  if (!isnan(info.coffeeTemp)) f.printf("# Kaffeekessel_C: %.1f\n", info.coffeeTemp);
  if (!isnan(info.coffeeTarget)) f.printf("# Kaffeekessel_Soll_C: %.1f\n", info.coffeeTarget);
  f.printf("# Firmware: %s\n", cfg::kFirmwareVersion);
  f.printf("zeit_s,gewicht_g,durchfluss_g_s\n");
  for (size_t i = 0; i < n; ++i) {
    f.printf("%.2f,%.1f,%.2f\n", pts[i].t / 1000.0f, pts[i].g, pts[i].flow);
  }
  const bool curveOk = f.getWriteError() == 0;
  f.close();

  // Übersicht: Kopfzeile, wenn die Datei neu ist
  const bool fresh = !SD.exists(kSummary);
  File s = SD.open(kSummary, FILE_APPEND);
  bool sumOk = false;
  if (s) {
    if (fresh) {
      s.print("zeitpunkt,bezugszeit_s,dosis_g,ertrag_g,verhaeltnis,profil,maschine,kaffeekessel_c,"
              "kaffeekessel_soll_c,zeit_von,kurve\n");
    }
    s.printf("%s,%.1f,%s,%s,%s,%s,%s,%s,%s,%s,%s\n", rec.endEpoch > cfg::kValidEpoch ? stamp : "",
             rec.durationMs / 1000.0f, num(rec.doseG, 1).c_str(), num(rec.weightG, 1).c_str(),
             num(ratio, 2).c_str(), csvText(info.profile).c_str(), csvText(info.machine).c_str(),
             num(info.coffeeTemp, 1).c_str(), num(info.coffeeTarget, 1).c_str(),
             info.fromMachine ? "maschine" : "erkennung", path + strlen(kDir) + 1);
    sumOk = s.getWriteError() == 0;
    s.close();
  }
  if (!curveOk || !sumOk) {
    Serial.println("[sd] Schreibfehler");
    return false;
  }
  strlcpy(last, path, sizeof(last));
  ++saved;
  Serial.printf("[sd] Bezug gespeichert: %s (%u Punkte)\n", path, (unsigned)n);
  return true;
}

}  // namespace shotlog

#else  // CoreS3: keine Aufzeichnung

namespace shotlog {
void begin() {}
bool check() { return false; }
bool available() { return false; }
uint32_t usedMb() { return 0; }
uint32_t totalMb() { return 0; }
uint32_t savedCount() { return 0; }
const char* lastFile() { return ""; }
bool save(const ShotRecord&, const ShotInfo&, const Point*, size_t) { return false; }
}  // namespace shotlog

#endif
