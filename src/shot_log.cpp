// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file shot_log.cpp
 * @brief Implementierung der Bezugs-Aufzeichnung auf microSD.
 */
#include "shot_log.h"

namespace shotlog {
void formatStamp(time_t epoch, char* out, size_t size) {
  out[0] = 0;
  if (epoch <= cfg::kValidEpoch) return;
  struct tm t;
  localtime_r(&epoch, &t);
  strftime(out, size, "%Y-%m-%d %H:%M:%S", &t);
}
}  // namespace shotlog

#ifdef COFFEE_TAB5

#include <FS.h>
#include <Preferences.h>
#include <SD.h>
#include <SPI.h>

#include <algorithm>
#include <vector>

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
constexpr const char* kSummaryNew = "/coffeetimer/bezuege.neu";  ///< entsteht beim Löschen eines Bezugs

/// Kopfzeile von bezuege.csv. zeit_von: maschine, erkennung, filter oder aeropress. Bei "filter" steht unter ertrag_g das aufgegossene Wasser. Neue Spalten nur hinten anfügen, list() zählt von vorn.
constexpr char kHeader[] =
    "zeitpunkt,bezugszeit_s,dosis_g,ertrag_g,verhaeltnis,profil,maschine,kessel_c,kessel_soll_c,zeit_von,kurve,mahldauer_s\n";
/// Vor der Mahldauer. Gleich lang, damit sie sich an Ort und Stelle ersetzen lässt.
constexpr char kOldHeader[] =
    "zeitpunkt,bezugszeit_s,dosis_g,ertrag_g,verhaeltnis,profil,maschine,kaffeekessel_c,kaffeekessel_soll_c,zeit_von,kurve\n";
static_assert(sizeof(kHeader) == sizeof(kOldHeader), "Kopfzeilen müssen gleich lang sein");

/// Dateiposition jeder Bezugszeile in bezuege.csv (Index für die Liste).
std::vector<uint32_t> lineStarts;
size_t indexedSize = 0;  ///< bis hierher ist die Datei indiziert (0 = neu aufbauen)

bool mounted = false;
bool spiStarted = false;
uint32_t saved = 0;
uint32_t rev = 0;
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
  if (SD.exists(kSummaryNew)) {  // Strom weg beim Löschen eines Bezugs
    if (SD.exists(kSummary)) SD.remove(kSummaryNew);
    else SD.rename(kSummaryNew, kSummary);  // war schon vollständig, nur das Umbenennen fehlte
  }
  Serial.printf("[sd] Karte bereit: %llu MB\n", SD.cardSize() / (1024ULL * 1024ULL));
  return true;
}

/**
 * Schickt der Karte einen einzelnen Befehl ohne Parameter, an der SD-Bibliothek vorbei: deren
 * Prüfung hält ohne Karte rund eine Sekunde auf.
 * @return erstes Antwortbyte, 0xFF = keine Karte
 */
uint8_t askCard(uint8_t cmd, uint8_t crc) {
  SPI.beginTransaction(SPISettings(400000, MSBFIRST, SPI_MODE0));
  pinMode(kPinCs, OUTPUT);
  digitalWrite(kPinCs, HIGH);
  for (int i = 0; i < 10; ++i) SPI.transfer(0xFF);  // mindestens 74 Takte nach dem Einschalten
  digitalWrite(kPinCs, LOW);
  SPI.transfer(0xFF);
  const uint8_t packet[6] = {static_cast<uint8_t>(0x40 | cmd), 0, 0, 0, 0, crc};
  SPI.writeBytes(packet, sizeof(packet));
  uint8_t r = 0xFF;
  for (int i = 0; i < 9 && (r & 0x80); ++i) r = SPI.transfer(0xFF);
  SPI.transfer(0xFF);  // zweites Antwortbyte von SEND_STATUS
  digitalWrite(kPinCs, HIGH);
  SPI.transfer(0xFF);  // Karte gibt die Datenleitung frei
  SPI.endTransaction();
  return (r & 0x80) ? 0xFF : r;
}

/// Steckt eine (noch nicht eingehängte) Karte? GO_IDLE_STATE, die erste Antwort darf ausbleiben.
bool cardInserted() { return askCard(0, 0x95) == 0x01 || askCard(0, 0x95) == 0x01; }

/// Ist die eingehängte Karte noch da? SEND_STATUS; eine frisch gesteckte andere Karte antwortet darauf nicht.
bool cardStillThere() {
  for (int i = 0; i < 3; ++i) {
    if (askCard(13, 0x0D) == 0x00) return true;
  }
  return false;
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

/// Index der Zeilen von bezuege.csv aktualisieren (neue Zeilen werden nur angehängt).
/// indexedSize zeigt immer hinter ein Zeilenende (oder auf 0 = Dateianfang mit Kopfzeile).
void updateIndex() {
  File f = SD.open(kSummary, FILE_READ);
  if (!f) {
    lineStarts.clear();
    indexedSize = 0;
    return;
  }
  const size_t size = f.size();
  if (size < indexedSize) {  // ersetzt: von vorn
    lineStarts.clear();
    indexedSize = 0;
  }
  if (size > indexedSize) {
    f.seek(indexedSize);
    uint8_t buf[512];
    size_t pos = indexedSize, cur = pos;
    bool header = indexedSize == 0;
    while (pos < size) {
      const int n = f.read(buf, sizeof(buf));
      if (n <= 0) break;
      for (int i = 0; i < n; ++i, ++pos) {
        if (buf[i] != '\n') continue;
        // nur Zeilen mit Zeilenende zählen (die letzte wird evtl. noch geschrieben)
        if (!header) lineStarts.push_back(cur);
        header = false;
        cur = pos + 1;
        indexedSize = cur;
      }
    }
  }
  f.close();
}

/// Kopfzeile einer älteren bezuege.csv um die Mahldauer ergänzen. Die Bezüge darunter bleiben unberührt.
void upgradeHeader() {
  constexpr size_t len = sizeof(kOldHeader) - 1;
  char buf[len];
  File f = SD.open(kSummary, FILE_READ);
  const bool old = f && f.read(reinterpret_cast<uint8_t*>(buf), len) == len && !memcmp(buf, kOldHeader, len);
  f.close();
  if (!old) return;
  f = SD.open(kSummary, "r+");
  if (f) f.write(reinterpret_cast<const uint8_t*>(kHeader), len);
  f.close();
}

/// Zerlegt eine CSV-Zeile (Felder in "" dürfen Kommas enthalten).
size_t splitCsv(const String& line, String* out, size_t max) {
  size_t n = 0;
  String cur;
  bool quoted = false;
  for (size_t i = 0; i < line.length(); ++i) {
    const char c = line[i];
    if (c == '"') {
      quoted = !quoted;
    } else if (c == ',' && !quoted) {
      if (n < max) out[n] = cur;
      ++n;
      cur = "";
    } else if (c != '\r' && c != '\n') {
      cur += c;
    }
  }
  if (n < max) out[n] = cur;
  return n + 1;
}

/// Kopiert den Bereich [from, to) ans Ende von out.
bool copyRange(File& in, File& out, size_t from, size_t to) {
  uint8_t buf[512];
  if (!in.seek(from)) return false;
  while (from < to) {
    const size_t want = std::min(sizeof(buf), to - from);
    if (in.read(buf, want) != static_cast<int>(want) || out.write(buf, want) != want) return false;
    from += want;
  }
  return true;
}

/// Nur Kurvendateien direkt in kurven/.
bool isCurveName(const String& n) {
  return n.startsWith("kurven/") && n.endsWith(".csv") && n.indexOf("..") < 0 && n.indexOf('/', 7) < 0 &&
         n.indexOf('\\') < 0;
}

float toFloat(const String& s) { return s.length() ? s.toFloat() : NAN; }

}  // namespace

namespace shotlog {

void begin() {
  mounted = mount();
  ++rev;
}

CardEvent poll() {
  constexpr uint32_t kPollMs = 1500;
  constexpr uint8_t kMaxTries = 3;
  static uint32_t lastMs = 0;
  static uint8_t failed = 0;  // Versuche mit der steckenden Karte
  if (millis() - lastMs < kPollMs) return CardEvent::None;
  lastMs = millis();
  if (mounted) {
    failed = 0;
    if (cardStillThere()) return CardEvent::None;
    SD.end();
    mounted = false;
    Serial.println("[sd] Karte entfernt");
    return CardEvent::Removed;
  }
  if (!cardInserted()) {
    failed = 0;
    return CardEvent::None;
  }
  if (failed >= kMaxTries) return CardEvent::None;  // nicht lesbar: erst nach dem Herausziehen wieder versuchen
  indexedSize = 0;
  lineStarts.clear();
  mounted = mount();
  if (mounted) {
    ++rev;
    return CardEvent::Inserted;
  }
  return ++failed == kMaxTries ? CardEvent::Unreadable : CardEvent::None;
}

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
  indexedSize = 0;  // andere Karte? Index neu aufbauen
  lineStarts.clear();
  mounted = mount();
  if (mounted) ++rev;
  return mounted;
}

bool available() { return mounted; }

uint32_t usedMb() { return mounted ? SD.usedBytes() / (1024ULL * 1024ULL) : 0; }
uint32_t totalMb() { return mounted ? SD.totalBytes() / (1024ULL * 1024ULL) : 0; }

uint32_t revision() { return rev; }
uint32_t savedCount() { return saved; }

const char* lastFile() { return last; }

size_t count() {
  if (!mounted) return 0;
  updateIndex();
  return lineStarts.size();
}

size_t list(size_t first, Entry* out, size_t max) {
  if (!mounted) return 0;
  updateIndex();
  const size_t total = lineStarts.size();
  if (first >= total) return 0;
  File f = SD.open(kSummary, FILE_READ);
  if (!f) return 0;
  size_t n = 0;
  for (size_t k = first; k < total && n < max; ++k) {
    f.seek(lineStarts[total - 1 - k]);
    const String line = f.readStringUntil('\n');
    String fld[12];
    if (splitCsv(line, fld, 12) < 11) continue;  // ältere Zeilen haben keine Mahldauer
    Entry& e = out[n++];
    e = Entry{};
    strlcpy(e.stamp, fld[0].c_str(), sizeof(e.stamp));
    e.durationS = toFloat(fld[1]);
    e.doseG = toFloat(fld[2]);
    e.yieldG = toFloat(fld[3]);
    e.ratio = toFloat(fld[4]);
    strlcpy(e.profile, fld[5].c_str(), sizeof(e.profile));
    strlcpy(e.machine, fld[6].c_str(), sizeof(e.machine));
    e.coffeeTemp = toFloat(fld[7]);
    e.coffeeTarget = toFloat(fld[8]);
    e.fromMachine = fld[9] == "maschine";
    e.kind = fld[9] == "filter" ? filter::Kind::Filter : fld[9] == "aeropress" ? filter::Kind::Timed : filter::Kind::Espresso;
    strlcpy(e.curve, fld[10].c_str(), sizeof(e.curve));
    e.grindS = toFloat(fld[11]);
  }
  f.close();
  return n;
}

bool remove(const char* curve, char* stamp, size_t stampSize) {
  if (stampSize) stamp[0] = 0;
  if (!curve || !isCurveName(curve) || !check()) return false;
  updateIndex();
  File in = SD.open(kSummary, FILE_READ);
  if (!in) return false;
  const size_t size = in.size();
  size_t from = 0, to = 0;
  for (size_t k = lineStarts.size(); k-- > 0 && !to;) {
    in.seek(lineStarts[k]);
    String fld[11];
    if (splitCsv(in.readStringUntil('\n'), fld, 11) < 11 || fld[10] != curve) continue;
    from = lineStarts[k];
    to = k + 1 < lineStarts.size() ? lineStarts[k + 1] : indexedSize;
    strlcpy(stamp, fld[0].c_str(), stampSize);
  }
  // Erst die neue Übersicht vollständig schreiben, dann die alte ersetzen
  bool ok = to > from;
  if (ok) {
    File out = SD.open(kSummaryNew, FILE_WRITE);
    ok = out && copyRange(in, out, 0, from) && copyRange(in, out, to, size);
    out.close();
    if (ok) {
      File chk = SD.open(kSummaryNew, FILE_READ);
      ok = chk && chk.size() == size - (to - from);
      chk.close();
    }
  }
  in.close();
  if (!ok) {
    if (SD.exists(kSummaryNew)) SD.remove(kSummaryNew);
    return false;
  }
  ok = SD.remove(kSummary) && SD.rename(kSummaryNew, kSummary);
  indexedSize = 0;
  lineStarts.clear();
  ++rev;
  if (!ok) return false;
  const String path = String(kDir) + "/" + curve;
  if (SD.exists(path)) SD.remove(path);
  Serial.printf("[sd] Bezug geloescht: %s\n", curve);
  return true;
}

fs::File openFile(const char* name) {
  if (!mounted || !name) return fs::File();
  const String n = name;
  const bool summary = n == "bezuege.csv";
  if (!summary && !isCurveName(n)) return fs::File();
  return SD.open(String(kDir) + "/" + n, FILE_READ);
}

size_t readCurve(const char* name, Point* pts, size_t max) {
  if (max < 2) return 0;
  File f = openFile(name);
  if (!f) return 0;
  size_t n = 0, step = 1, seen = 0;
  while (f.available()) {
    const String line = f.readStringUntil('\n');
    if (!line.length() || line[0] == '#' || !isdigit(static_cast<uint8_t>(line[0]))) continue;
    if (seen++ % step) continue;
    if (n >= max) {  // voll: jeden zweiten Punkt verwerfen, ab jetzt halb so dicht
      for (size_t i = 0; i < max / 2; ++i) pts[i] = pts[2 * i];
      n = max / 2;
      step *= 2;
    }
    float t = 0, g = 0, fl = 0;
    if (sscanf(line.c_str(), "%f,%f,%f", &t, &g, &fl) < 2) continue;
    pts[n++] = {static_cast<uint32_t>(lroundf(t * 1000.0f)), g, fl};
  }
  f.close();
  return n;
}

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
  f.printf("# Zeit_von: %s\n", info.kind == filter::Kind::Filter ? "Filterkaffee (Waage)" : info.kind == filter::Kind::Timed ? "AeroPress (Taste)" : info.fromMachine ? "Maschine" : "Mikrofon/Vibration");
  if (!isnan(rec.doseG)) f.printf("# Dosis_g: %.1f\n", rec.doseG);
  if (!isnan(rec.weightG)) f.printf("# %s: %.1f\n", info.kind == filter::Kind::Filter ? "Wasser_g" : "Ertrag_g", rec.weightG);
  if (!isnan(ratio)) f.printf("# Verhaeltnis: 1:%.2f\n", ratio);
  if (rec.grindMs) f.printf("# Mahldauer_s: %.1f\n", rec.grindMs / 1000.0f);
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
  if (!fresh) upgradeHeader();
  File s = SD.open(kSummary, FILE_APPEND);
  bool sumOk = false;
  if (s) {
    if (fresh) s.print(kHeader);
    s.printf("%s,%.1f,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\n", rec.endEpoch > cfg::kValidEpoch ? stamp : "",
             rec.durationMs / 1000.0f, num(rec.doseG, 1).c_str(), num(rec.weightG, 1).c_str(),
             num(ratio, 2).c_str(), csvText(info.profile).c_str(), csvText(info.machine).c_str(),
             num(info.coffeeTemp, 1).c_str(), num(info.coffeeTarget, 1).c_str(),
             info.kind == filter::Kind::Filter ? "filter" : info.kind == filter::Kind::Timed ? "aeropress" : info.fromMachine ? "maschine" : "erkennung", path + strlen(kDir) + 1,
             num(rec.grindMs ? rec.grindMs / 1000.0f : NAN, 1).c_str());
    sumOk = s.getWriteError() == 0;
    s.close();
  }
  if (!curveOk || !sumOk) {
    Serial.println("[sd] Schreibfehler");
    return false;
  }
  strlcpy(last, path, sizeof(last));
  ++saved;
  ++rev;
  Serial.printf("[sd] Bezug gespeichert: %s (%u Punkte)\n", path, (unsigned)n);
  return true;
}

}  // namespace shotlog

#else  // CoreS3: keine Aufzeichnung

namespace shotlog {
void begin() {}
CardEvent poll() { return CardEvent::None; }
bool check() { return false; }
bool available() { return false; }
uint32_t usedMb() { return 0; }
uint32_t totalMb() { return 0; }
uint32_t revision() { return 0; }
uint32_t savedCount() { return 0; }
const char* lastFile() { return ""; }
bool save(const ShotRecord&, const ShotInfo&, const Point*, size_t) { return false; }
size_t count() { return 0; }
size_t list(size_t, Entry*, size_t) { return 0; }
bool remove(const char*, char*, size_t) { return false; }
size_t readCurve(const char*, Point*, size_t) { return 0; }
fs::File openFile(const char*) { return fs::File(); }
}  // namespace shotlog

#endif
