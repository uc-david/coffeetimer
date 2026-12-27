// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file settings.cpp
 * @brief Persistenz: Profil-Slots im LittleFS, kleine Werte im NVS.
 */
#include "settings.h"
#include "i18n.h"
#include "slot_pick.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <mbedtls/base64.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>

namespace {

constexpr const char* kNamespace = "coffeetimer";

// ---------------------------------------------------------------------------
// Dateien eines Slots: je Teil eine eigene Datei (Pumpe / Störgeräusche /
// Mühlen). Gespeichert wird nur der geänderte Teil – die anderen Dateien
// werden dabei nicht angefasst.
// ---------------------------------------------------------------------------
constexpr uint32_t kPartVersion = 2;
constexpr uint32_t kPumpMagic = 0x50544350;   // "PCTP"
constexpr uint32_t kNoiseMagic = 0x4E544350;  // "PCTN"
constexpr uint32_t kGrindMagic = 0x47544350;  // "PCTG"
constexpr uint32_t kSetupMagic = 0x53544350;  // "PCTS"
constexpr uint32_t kMachineMagic = 0x4D544350;  // "PCTM"
constexpr uint32_t kGrinderMagic = 0x48544350;  // "PCTH"
constexpr uint32_t kGearVersion = 1;
constexpr uint32_t kBundleMagic = 0x42544350;  // "PCTB" Eingelerntes eines Setups für brewdb
constexpr uint32_t kBundleVersion = 1;
constexpr uint32_t kSyncMagic = 0x59544350;  // "PCTY"
constexpr uint32_t kSyncVersion = 1;
constexpr const char* kSyncPath = "/sync.bin";
constexpr uint32_t kTrainMagic = 0x54544350;  // "PCTT" Trainingsdaten des Klassifikators
/// Trainingsdaten haben ihr eigenes, unverändertes Format.
constexpr uint32_t kTrainVersion = 1;
/// Größte zulässige Teil-Datei – schützt vor defekten Dateien.
constexpr size_t kMaxPartBytes = 1024;

/// Kopf jeder Teil-Datei: Kennung, Version und Nutzdatengröße (prüft Format).
struct PartHeader {
  uint32_t magic;
  uint32_t version;
  uint32_t size;
};

// Dateiformat = die Strukturen 1:1. Die Größen sichern es gegen versehentliche
// Änderungen ab – wer eine Struktur ändert, muss kPartVersion erhöhen.
static_assert(sizeof(PumpProfile) == 24, "Profil-Format geändert: kPartVersion erhöhen");
static_assert(sizeof(DetectorSettings) == 12, "Profil-Format geändert: kPartVersion erhöhen");
static_assert(sizeof(NoiseProfile) == 40, "Profil-Format geändert: kPartVersion erhöhen");
static_assert(sizeof(GrinderProfile) == 88, "Profil-Format geändert: kPartVersion erhöhen");

Preferences prefs;
bool fsOk = false;
std::atomic<uint32_t> changeCount{1};

/// Wert begrenzen; ungültige Zahl (NaN/unendlich) -> Ersatzwert.
void fix(float& v, float lo, float hi, float fallback) {
  v = isfinite(v) ? constrain(v, lo, hi) : fallback;
}

/// Störgeräusch / Mühle: Verstärkung und Pegel plausibel.
void sanitizeEntry(NoiseProfile::Entry& e) {
  fix(e.micGain, cfg::kMicGainMin, cfg::kMicGainMax, cfg::kMicGainReference);
  fix(e.bgRmsDb, -120.0f, 0.0f, -90.0f);
  fix(e.levelDb, -120.0f, 0.0f, -90.0f);
}

/**
 * Namen terminieren, Zähler begrenzen, Werte plausibilisieren – schützt vor
 * beschädigten Dateien und Importen (Zähler werden als Array-Index genutzt).
 */
void sanitize(ProfileSlot& s) {
  s.name[sizeof(s.name) - 1] = '\0';
  PumpProfile& p = s.pump;
  fix(p.micGain, cfg::kMicGainMin, cfg::kMicGainMax, cfg::kMicGainReference);
  fix(p.steadyThreshold, 0.5f, 20.0f, 3.0f);
  fix(p.bgRmsDb, -120.0f, 0.0f, cfg::kDefaultBgDb);
  fix(p.pumpRmsDb, -120.0f, 0.0f, cfg::kDefaultPumpDb);
  fix(p.quality, 0.0f, 100.0f, 0.0f);
  s.noise.count = std::min<uint8_t>(s.noise.count, cfg::kMaxNoises);
  for (size_t i = 0; i < s.noise.count; ++i) sanitizeEntry(s.noise.entries[i]);
  s.grinders.count = std::min<uint8_t>(s.grinders.count, cfg::kMaxGrinders);
  for (size_t i = 0; i < s.grinders.count; ++i) sanitizeEntry(s.grinders.entries[i]);
  for (auto& n : s.grinders.names) n[GrinderProfile::kNameLen - 1] = '\0';
  settings::clamp(s.settings);
}

/// Ein Datenblock einer Teil-Datei (Zeiger + Größe).
struct Chunk {
  void* data;
  size_t size;
};

/**
 * Aufbau eines Teils – EINE Stelle für Speichern, Laden, Export und Import.
 * @return Anzahl der Blöcke in chunks (0 = unbekannter Teil)
 */
size_t partLayout(ProfileSlot& s, uint8_t part, Chunk (&chunks)[3], uint32_t& magic) {
  switch (part) {
    case settings::kPartPump:
      magic = kPumpMagic;
      chunks[0] = {s.name, sizeof(s.name)};
      chunks[1] = {&s.pump, sizeof(s.pump)};
      chunks[2] = {&s.settings, sizeof(s.settings)};
      return 3;
    case settings::kPartNoise:
      magic = kNoiseMagic;
      chunks[0] = {&s.noise, sizeof(s.noise)};
      return 1;
    case settings::kPartGrinders:
      magic = kGrindMagic;
      chunks[0] = {&s.grinders, sizeof(s.grinders)};
      return 1;
  }
  return 0;
}

/// Teil -> Bytes (Kopf + Daten, aktuelles Format). Gemeinsam für Datei und Export.
bool serializePart(const ProfileSlot& in, uint8_t part, std::vector<uint8_t>& out) {
  Chunk c[3];
  uint32_t magic = 0;
  const size_t n = partLayout(const_cast<ProfileSlot&>(in), part, c, magic);  // nur gelesen
  if (!n) return false;
  PartHeader h{magic, kPartVersion, 0};
  for (size_t i = 0; i < n; ++i) h.size += c[i].size;
  out.resize(sizeof(h) + h.size);
  memcpy(out.data(), &h, sizeof(h));
  size_t pos = sizeof(h);
  for (size_t i = 0; i < n; ++i) {
    memcpy(out.data() + pos, c[i].data, c[i].size);
    pos += c[i].size;
  }
  return true;
}

/// Bytes (Kopf + Daten) -> Teil. Schreibt nur den angegebenen Teil von out.
bool parsePart(const uint8_t* data, size_t len, uint8_t part, ProfileSlot& out) {
  Chunk c[3];
  uint32_t magic = 0;
  const size_t n = partLayout(out, part, c, magic);
  PartHeader h{};
  if (!n || len < sizeof(h)) return false;
  memcpy(&h, data, sizeof(h));
  if (h.magic != magic || h.version != kPartVersion || h.size != len - sizeof(h)) return false;
  data += sizeof(h);
  size_t expected = 0;
  for (size_t i = 0; i < n; ++i) expected += c[i].size;
  if (h.size != expected) return false;
  for (size_t i = 0; i < n; ++i) {
    memcpy(c[i].data, data, c[i].size);
    data += c[i].size;
  }
  return true;
}

String slotBase(uint8_t slot) { return "/slot" + String(slot + 1); }
String trainPath(uint8_t slot) { return slotBase(slot) + "_train.bin"; }

String setupPath(uint8_t slot) { return slotBase(slot) + "_setup.bin"; }

String partPath(uint8_t slot, uint8_t part) {
  switch (part) {
    case settings::kPartPump:     return slotBase(slot) + "_pump.bin";
    case settings::kPartNoise:    return slotBase(slot) + "_noise.bin";
    case settings::kPartGrinders: return slotBase(slot) + "_grinder.bin";
  }
  return "";
}

/**
 * Schreibt eine Datei: erst vollständig als .tmp, dann über die alte
 * umbenennen (LittleFS ersetzt atomar). Bei Stromausfall bleibt immer eine
 * vollständige Datei übrig (siehe recoverTempFiles).
 */
bool writeFile(const String& path, const std::vector<uint8_t>& data) {
  if (path != kSyncPath) ++changeCount;
  const String tmp = path + ".tmp";
  File f = LittleFS.open(tmp, "w");
  if (!f) return false;
  const size_t written = f.write(data.data(), data.size());
  f.close();
  if (written != data.size()) {
    LittleFS.remove(tmp);
    Serial.printf("[settings] FEHLER beim Schreiben von %s\n", path.c_str());
    return false;
  }
  if (LittleFS.rename(tmp, path)) return true;
  // Falls das Dateisystem das Überschreiben ablehnt: alte Datei weg, dann umbenennen
  LittleFS.remove(path);
  return LittleFS.rename(tmp, path);
}

/// Liest eine ganze Datei (höchstens maxBytes). false = fehlt oder zu groß.
bool readFile(const String& path, std::vector<uint8_t>& out, size_t maxBytes) {
  out.clear();
  if (!LittleFS.exists(path)) return false;
  File f = LittleFS.open(path, "r");
  if (!f) return false;
  const size_t size = f.size();
  bool ok = size <= maxBytes;
  if (ok) {
    out.resize(size);  // > 4 kB -> PSRAM
    ok = f.read(out.data(), size) == size;
  }
  f.close();
  return ok;
}

/// Liest eine Teil-Datei. false = fehlt oder falsches Format (Teil dann unbrauchbar).
bool readPart(uint8_t slot, uint8_t part, ProfileSlot& out) {
  std::vector<uint8_t> buf;
  if (!readFile(partPath(slot, part), buf, kMaxPartBytes)) return false;
  const bool ok = parsePart(buf.data(), buf.size(), part, out);
  if (!ok) Serial.printf("[settings] %s ungültig (Größe/Version)\n", partPath(slot, part).c_str());
  return ok;
}

/**
 * Speichern läuft über temporäre Dateien. Wurde es unterbrochen, bevor die
 * fertige .tmp-Datei an ihren Platz kam, wird das hier nachgeholt. Existiert
 * die eigentliche Datei noch, ist die .tmp evtl. unvollständig -> verwerfen.
 */
void recoverTempFiles() {
  for (uint8_t slot = 0; slot < cfg::kProfileSlots; ++slot) {
    for (const String& path : {partPath(slot, settings::kPartPump), partPath(slot, settings::kPartNoise),
                               partPath(slot, settings::kPartGrinders), trainPath(slot), setupPath(slot)}) {
      const String tmp = path + ".tmp";
      if (!LittleFS.exists(tmp)) continue;
      if (LittleFS.exists(path)) {
        LittleFS.remove(tmp);
      } else if (LittleFS.rename(tmp, path)) {
        Serial.printf("[settings] %s aus temporärer Datei wiederhergestellt\n", path.c_str());
      }
    }
  }
  std::vector<String> left;
  File root = LittleFS.open("/");
  for (File f = root ? root.openNextFile() : File(); f; f = root.openNextFile()) {
    const String name = f.name();
    if (name.startsWith("gear_") && name.endsWith(".tmp")) left.push_back("/" + name);
  }
  for (const String& tmp : left) {
    const String path = tmp.substring(0, tmp.length() - 4);
    if (LittleFS.exists(path)) LittleFS.remove(tmp);
    else LittleFS.rename(tmp, path);
  }
}

}  // namespace

namespace settings {

void begin() {
  prefs.begin(kNamespace, false);
  // KI-Erkennung ist seit Firmware 2.0 immer an. Nur löschen, wenn vorhanden –
  // remove() auf einen fehlenden Schlüssel meldet bei jedem Start einen NVS-Fehler.
  if (prefs.isKey("useCls")) prefs.remove("useCls");
  // Partition "spiffs" aus default_16MB.csv; beim ersten Start formatieren.
  fsOk = LittleFS.begin(true, "/littlefs", 5, "spiffs");
  if (!fsOk) Serial.println("[settings] FEHLER: Dateisystem nicht verfügbar");
  if (fsOk) recoverTempFiles();
}

void defaultSlot(uint8_t slot, ProfileSlot& out) {
  resetInPlace(out);
  snprintf(out.name, sizeof(out.name), "Setup %u", (unsigned)(slot + 1));

  // Standardprofil: erkannt wird jedes gleichmäßige Geräusch deutlich über
  // dem (automatisch nachgeführten) Hintergrund.
  PumpProfile& p = out.pump;
  p.valid = true;
  p.recordings = 0;
  p.bgRmsDb = cfg::kDefaultBgDb;
  p.pumpRmsDb = cfg::kDefaultPumpDb;
  p.steadyThreshold = cfg::kDefaultSteadyDb;
  p.micGain = cfg::kMicGainReference;  // Startpegel gelten für diese Verstärkung
}

bool slotExists(uint8_t slot) {
  return fsOk && slot < cfg::kProfileSlots && LittleFS.exists(partPath(slot, kPartPump));
}

namespace {
/// Nur die Dateien des Slots, ohne die Aufnahmen von Maschine und Mühle.
bool loadRaw(uint8_t slot, ProfileSlot& out) {
  defaultSlot(slot, out);
  if (!slotExists(slot)) return false;
  // Fehlt bzw. defekt eine Mühlen- oder Störgeräusch-Datei, ist dieser Teil
  // leer – der Rest bleibt nutzbar.
  if (!readPart(slot, kPartPump, out)) {
    defaultSlot(slot, out);
    return false;
  }
  if (!readPart(slot, kPartNoise, out)) resetInPlace(out.noise);
  if (!readPart(slot, kPartGrinders, out)) resetInPlace(out.grinders);
  sanitize(out);
  return true;
}

bool saveRaw(uint8_t slot, const ProfileSlot& in, uint8_t parts) {
  if (!fsOk || slot >= cfg::kProfileSlots) return false;
  // Die Pumpen-Datei kennzeichnet einen belegten Slot: beim ersten Speichern
  // (z. B. zuerst eine Mühle eingelernt) immer mitschreiben.
  if (!LittleFS.exists(partPath(slot, kPartPump))) parts |= kPartPump;
  bool ok = true;
  for (uint8_t part : {kPartPump, kPartNoise, kPartGrinders}) {
    if (!(parts & part)) continue;
    std::vector<uint8_t> buf;
    ok = serializePart(in, part, buf) && writeFile(partPath(slot, part), buf) && ok;
  }
  return ok;
}

}  // namespace

// ---------------------------------------------------------------------------
// Trainingsdaten: Kopf (Kennung, Version, Anzahl Aufnahmen), dann je Aufnahme
// Art, Index, Anzahl Klangbilder und die Klangbilder (int8 × kNumBands).
// ---------------------------------------------------------------------------
struct TrainRecordHeader {
  uint8_t kind;
  uint8_t index;
  uint16_t count;
};

/// Trainingsdaten -> Bytes (Datei-Format). Gemeinsam für Datei und Export.
void serializeTraining(const classifier::TrainingSet& set, std::vector<uint8_t>& out) {
  const PartHeader h{kTrainMagic, kTrainVersion, static_cast<uint32_t>(set.records.size())};
  size_t total = sizeof(h);
  for (const classifier::Record& r : set.records) total += sizeof(TrainRecordHeader) + r.frames.size();
  out.resize(total);  // > 4 kB -> PSRAM
  uint8_t* p = out.data();
  memcpy(p, &h, sizeof(h));
  p += sizeof(h);
  for (const classifier::Record& r : set.records) {
    const TrainRecordHeader rh{static_cast<uint8_t>(r.kind), r.index, static_cast<uint16_t>(r.count())};
    memcpy(p, &rh, sizeof(rh));
    p += sizeof(rh);
    memcpy(p, r.frames.data(), r.frames.size());
    p += r.frames.size();
  }
}

/// Bytes -> Trainingsdaten. Prüft Kennung, Version und jede Längenangabe.
bool parseTraining(const uint8_t* data, size_t len, classifier::TrainingSet& set) {
  set.records.clear();
  PartHeader h{};
  if (len < sizeof(h)) return false;
  memcpy(&h, data, sizeof(h));
  if (h.magic != kTrainMagic || h.version != kTrainVersion || h.size > 128) return false;
  size_t pos = sizeof(h);
  for (uint32_t i = 0; i < h.size; ++i) {
    TrainRecordHeader rh{};
    if (pos + sizeof(rh) > len) return false;
    memcpy(&rh, data + pos, sizeof(rh));
    pos += sizeof(rh);
    const size_t bytes = static_cast<size_t>(rh.count) * cfg::kNumBands;
    if (rh.kind > 3 || rh.count > classifier::kMaxFramesPerRecord || pos + bytes > len) return false;
    classifier::Record r;
    r.kind = static_cast<classifier::Kind>(rh.kind);
    r.index = rh.index;
    r.frames.assign(data + pos, data + pos + bytes);
    pos += bytes;
    set.records.push_back(std::move(r));
  }
  return pos == len;
}

namespace {
bool loadTrainFile(const String& path, classifier::TrainingSet& set) {
  set.records.clear();
  std::vector<uint8_t> buf;
  if (!fsOk || !readFile(path, buf, 1024 * 1024)) return false;
  if (!parseTraining(buf.data(), buf.size(), set)) {
    set.records.clear();
    Serial.printf("[settings] %s ungültig – Trainingsdaten verworfen\n", path.c_str());
    return false;
  }
  return true;
}

bool saveTrainFile(const String& path, const classifier::TrainingSet& set) {
  if (!fsOk) return false;
  if (set.records.empty()) {
    if (!LittleFS.exists(path)) return true;
    ++changeCount;
    return LittleFS.remove(path);
  }
  std::vector<uint8_t> buf;
  serializeTraining(set, buf);
  return writeFile(path, buf);
}

// ---------------------------------------------------------------------------
// Aufnahmen je Maschine und Mühle
// ---------------------------------------------------------------------------
using classifier::Kind;
using classifier::TrainingSet;

struct MachinePart {
  PumpProfile pump;
  DetectorSettings settings;
  uint32_t hasVib = 0;
  uint32_t vibMode = 0;
  float vibDb = 0.0f;
};
static_assert(sizeof(MachinePart) == 48, "Format geändert: kGearVersion erhöhen");

/// Kleine Datei mit Kopf und einer Struktur.
template <typename T>
bool readStruct(const String& path, uint32_t magic, uint32_t version, T& out) {
  std::vector<uint8_t> buf;
  PartHeader h{};
  if (!fsOk || !readFile(path, buf, kMaxPartBytes) || buf.size() != sizeof(h) + sizeof(T)) return false;
  memcpy(&h, buf.data(), sizeof(h));
  if (h.magic != magic || h.version != version || h.size != sizeof(T)) return false;
  memcpy(static_cast<void*>(&out), buf.data() + sizeof(h), sizeof(T));
  return true;
}
template <typename T>
bool writeStruct(const String& path, uint32_t magic, uint32_t version, const T& in) {
  if (!fsOk) return false;
  const PartHeader h{magic, version, sizeof(T)};
  std::vector<uint8_t> buf(sizeof(h) + sizeof(T));
  memcpy(buf.data(), &h, sizeof(h));
  memcpy(buf.data() + sizeof(h), &in, sizeof(T));
  std::vector<uint8_t> old;
  if (readFile(path, old, kMaxPartBytes) && old == buf) return true;  // unverändert: Flash schonen
  return writeFile(path, buf);
}

String gearPath(uint32_t id) { return "/gear_" + String(id) + ".bin"; }
String gearTrainPath(uint32_t id) { return "/gear_" + String(id) + "_train.bin"; }

bool readMachine(uint32_t id, MachinePart& m) {
  if (!id || !readStruct(gearPath(id), kMachineMagic, kGearVersion, m)) return false;
  ProfileSlot s;  // Werte wie bei einem Slot plausibilisieren
  s.pump = m.pump;
  s.settings = m.settings;
  sanitize(s);
  m.pump = s.pump;
  m.settings = s.settings;
  return true;
}
bool writeMachine(uint32_t id, const MachinePart& m) { return writeStruct(gearPath(id), kMachineMagic, kGearVersion, m); }
bool readGrinder(uint32_t id, NoiseProfile::Entry& e) {
  if (!id || !readStruct(gearPath(id), kGrinderMagic, kGearVersion, e)) return false;
  sanitizeEntry(e);
  return true;
}
bool writeGrinder(uint32_t id, const NoiseProfile::Entry& e) { return writeStruct(gearPath(id), kGrinderMagic, kGearVersion, e); }

bool saveLink(uint8_t slot, const settings::GearLink& l) { return writeStruct(setupPath(slot), kSetupMagic, 2, l); }

/// Aufnahmen einer Art, bei Mühlen eines Eintrags.
size_t countOf(const TrainingSet& set, Kind kind, int index = -1) {
  size_t n = 0;
  for (const classifier::Record& r : set.records) n += r.kind == kind && (index < 0 || r.index == index);
  return n;
}
void copyOf(const TrainingSet& from, TrainingSet& to, Kind kind, int index = -1, uint8_t newIndex = 0) {
  for (const classifier::Record& r : from.records) {
    if (r.kind != kind || (index >= 0 && r.index != index)) continue;
    to.records.push_back(r);
    to.records.back().index = newIndex;
  }
}
bool sameRecords(const TrainingSet& a, const TrainingSet& b, Kind kind) {
  std::vector<const classifier::Record*> x, y;
  for (const classifier::Record& r : a.records) if (r.kind == kind) x.push_back(&r);
  for (const classifier::Record& r : b.records) if (r.kind == kind) y.push_back(&r);
  if (x.size() != y.size()) return false;
  for (size_t i = 0; i < x.size(); ++i) if (x[i]->frames != y[i]->frames) return false;
  return true;
}
/// Klangbilder eines Geräts samt Ruhe (sie hilft, wenn ein Setup selbst noch keine hat). Nur bei Änderung.
bool saveGearTraining(uint32_t id, const TrainingSet& set, Kind kind) {
  TrainingSet out, old;
  copyOf(set, out, kind, kind == Kind::Grinder ? 0 : -1);
  loadTrainFile(gearTrainPath(id), old);
  if (sameRecords(out, old, kind)) return true;
  if (!out.records.empty()) copyOf(set, out, Kind::Background);
  return saveTrainFile(gearTrainPath(id), out);
}

void nameFirstGrinder(ProfileSlot& s, const settings::GearLink& l) {
  slotpick::copyName(s.grinders.names[0], GrinderProfile::kNameLen, l.grinder[0] ? l.grinder : "?");
}

/// Aufnahmen von Maschine und Mühle über die des Slots legen.
void compose(const settings::GearLink& l, ProfileSlot& s) {
  MachinePart m;
  if (readMachine(l.machineId, m)) {
    s.pump = m.pump;
    s.settings = m.settings;
  }
  NoiseProfile::Entry e;
  if (l.grinderLinked && readGrinder(l.grinderId, e)) {
    s.grinders.entries[0] = e;
    s.grinders.count = std::max<uint8_t>(s.grinders.count, 1);
    nameFirstGrinder(s, l);
  }
}
void compose(const settings::GearLink& l, TrainingSet& set) {
  MachinePart m;
  NoiseProfile::Entry e;
  TrainingSet machine, grinder;
  if (readMachine(l.machineId, m)) {
    loadTrainFile(gearTrainPath(l.machineId), machine);
    set.removeKind(Kind::Pump);
    copyOf(machine, set, Kind::Pump);
  }
  if (l.grinderLinked && readGrinder(l.grinderId, e)) {
    loadTrainFile(gearTrainPath(l.grinderId), grinder);
    auto& r = set.records;
    r.erase(std::remove_if(r.begin(), r.end(), [](const classifier::Record& x) { return x.kind == Kind::Grinder && x.index == 0; }), r.end());
    copyOf(grinder, set, Kind::Grinder);
  }
  // Ruhe gehört zum Standort: die eigene zuerst, sonst die von der Maschine oder Mühle
  if (!countOf(set, Kind::Background)) copyOf(machine, set, Kind::Background);
  if (!countOf(set, Kind::Background)) copyOf(grinder, set, Kind::Background);
}

/// Platz an erster Stelle für die Mühle des Setups. false = Liste voll
bool insertGrinder(ProfileSlot& s, TrainingSet& set, const NoiseProfile::Entry& e) {
  GrinderProfile& g = s.grinders;
  if (g.count >= cfg::kMaxGrinders) return false;
  memmove(&g.entries[1], &g.entries[0], sizeof(g.entries[0]) * g.count);
  memmove(g.names[1], g.names[0], sizeof(g.names[0]) * g.count);
  g.entries[0] = e;
  ++g.count;
  for (classifier::Record& r : set.records) r.index += r.kind == Kind::Grinder;
  return true;
}
void removeGrinder(ProfileSlot& s, TrainingSet& set, uint8_t index) {
  GrinderProfile& g = s.grinders;
  if (index >= g.count) return;
  memmove(&g.entries[index], &g.entries[index + 1], sizeof(g.entries[0]) * (g.count - index - 1));
  memmove(g.names[index], g.names[index + 1], sizeof(g.names[0]) * (g.count - index - 1));
  --g.count;
  set.removeEntry(Kind::Grinder, index);
}

/// Dateien des Slots vor der ersten Aufteilung kopieren.
bool backupSlot(uint8_t slot) {
  if (!LittleFS.exists("/sicherung")) LittleFS.mkdir("/sicherung");
  for (const String& path : {partPath(slot, settings::kPartPump), partPath(slot, settings::kPartNoise),
                             partPath(slot, settings::kPartGrinders), trainPath(slot)}) {
    const String to = "/sicherung" + path;
    std::vector<uint8_t> buf;
    if (LittleFS.exists(to) || !LittleFS.exists(path)) continue;
    if (!readFile(path, buf, 1024 * 1024) || !writeFile(to, buf)) return false;
  }
  return true;
}

/// Dateien eines Geräts löschen, das in keinem Slot mehr steckt.
void dropUnused(uint32_t id) {
  if (!id) return;
  for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) {
    const settings::GearLink l = settings::loadLink(i);
    if (l.machineId == id || l.grinderId == id) return;
  }
  for (const String& p : {gearPath(id), gearTrainPath(id)}) {
    if (LittleFS.exists(p)) LittleFS.remove(p);
  }
}
}  // namespace

GearLink loadLink(uint8_t slot) {
  GearLink l;
  if (slot >= cfg::kProfileSlots) return l;
  if (readStruct(setupPath(slot), kSetupMagic, 2, l)) {
    l.machine[GearLink::kNameLen - 1] = l.grinder[GearLink::kNameLen - 1] = '\0';
    return l;
  }
  l = GearLink{};
  readStruct(setupPath(slot), kSetupMagic, 1, l.setupId);  // bis hierher nur die Nummer des Setups
  return l;
}

bool loadSlot(uint8_t slot, ProfileSlot& out) {
  const bool stored = loadRaw(slot, out);
  compose(loadLink(slot), out);
  return stored;
}

bool saveSlot(uint8_t slot, const ProfileSlot& in, uint8_t parts) {
  bool ok = saveRaw(slot, in, parts);
  const GearLink l = loadLink(slot);
  if (l.machineId && (parts & kPartPump)) {
    MachinePart m;
    readMachine(l.machineId, m);  // behält die Vibration
    m.pump = in.pump;
    m.settings = in.settings;
    ok = writeMachine(l.machineId, m) && ok;
  }
  if (l.grinderLinked && in.grinders.count && (parts & kPartGrinders)) ok = writeGrinder(l.grinderId, in.grinders.entries[0]) && ok;
  return ok;
}

bool loadTraining(uint8_t slot, classifier::TrainingSet& set) {
  const bool ok = loadTrainFile(trainPath(slot), set);
  compose(loadLink(slot), set);
  return ok || !set.records.empty();
}

bool saveTraining(uint8_t slot, const classifier::TrainingSet& set) {
  if (!fsOk || slot >= cfg::kProfileSlots) return false;
  bool ok = saveTrainFile(trainPath(slot), set);
  const GearLink l = loadLink(slot);
  if (l.machineId) ok = saveGearTraining(l.machineId, set, Kind::Pump) && ok;
  // Ohne Klangbilder (Import ohne Mühlen) bleiben die der Mühle; löschen kann sie nur forgetGrinder()
  if (l.grinderLinked && countOf(set, Kind::Grinder, 0)) ok = saveGearTraining(l.grinderId, set, Kind::Grinder) && ok;
  return ok;
}

bool deleteSlot(uint8_t slot) {
  if (!fsOk || slot >= cfg::kProfileSlots) return false;
  const GearLink l = loadLink(slot);
  bool ok = true;
  ++changeCount;
  for (const String& p : {partPath(slot, kPartPump), partPath(slot, kPartNoise), partPath(slot, kPartGrinders),
                          trainPath(slot), setupPath(slot)}) {
    if (LittleFS.exists(p)) ok = LittleFS.remove(p) && ok;
  }
  dropUnused(l.machineId);
  dropUnused(l.grinderId);
  return ok;
}

bool linkSlot(uint8_t slot, const GearLink& to) {
  if (!fsOk || slot >= cfg::kProfileSlots) return false;
  const GearLink old = loadLink(slot);
  GearLink l = to;
  l.grinderLinked = old.grinderLinked;
  if (old.machineId == l.machineId && old.grinderId == l.grinderId) return saveLink(slot, l);

  ProfileSlot s;
  TrainingSet set;
  const bool stored = loadSlot(slot, s);  // zusammengesetzt, wie bisher benutzt
  loadTraining(slot, set);
  if (stored && !old.machineId && !old.grinderId && !backupSlot(slot)) return false;
  bool ok = true;

  if (l.machineId && old.machineId != l.machineId) {
    MachinePart m;
    const bool known = readMachine(l.machineId, m);
    // Eigene Aufnahmen gehen auf die Maschine über, wenn sie nicht schon bessere hat. Aufnahmen einer anderen nie.
    const bool take = !old.machineId && (!known || (!s.pump.isDefault() && s.pump.recordings > m.pump.recordings));
    if (take) {
      m.pump = s.pump;
      m.settings = s.settings;
      ok = saveGearTraining(l.machineId, set, Kind::Pump) && writeMachine(l.machineId, m);
    } else if (!known) {
      ProfileSlot fresh;
      defaultSlot(slot, fresh);
      m.pump = fresh.pump;
      ok = writeMachine(l.machineId, m);
    }
  }
  if (old.grinderId != l.grinderId) {
    if (l.grinderId && old.grinderLinked) removeGrinder(s, set, 0);  // gehört zur bisherigen Mühle
    l.grinderLinked = false;
    NoiseProfile::Entry e;
    const bool known = readGrinder(l.grinderId, e);
    if (l.grinderId && !old.grinderId && s.grinders.count == 1) {
      // Genau eine gelernte Mühle: Das ist sie. Bei mehreren entscheidet der Benutzer.
      TrainingSet lib;
      loadTrainFile(gearTrainPath(l.grinderId), lib);
      if (!known || countOf(set, Kind::Grinder, 0) > countOf(lib, Kind::Grinder)) {
        ok = saveGearTraining(l.grinderId, set, Kind::Grinder) && writeGrinder(l.grinderId, s.grinders.entries[0]) && ok;
      }
      l.grinderLinked = true;
    } else if (known && (!s.grinders.count || old.grinderId)) {
      l.grinderLinked = insertGrinder(s, set, e);
    }
    if (l.grinderLinked) nameFirstGrinder(s, l);
  }
  // Der Slot behält eine vollständige Fassung: Ohne Setup gilt sie wieder allein
  if (ok && (stored || s.grinders.count)) ok = saveRaw(slot, s, kPartAll) && saveTrainFile(trainPath(slot), set);
  if (!ok || !saveLink(slot, l)) return false;
  if (old.machineId != l.machineId) dropUnused(old.machineId);
  if (old.grinderId != l.grinderId) dropUnused(old.grinderId);
  return true;
}

bool linkGrinder(uint8_t slot, uint8_t index) {
  GearLink l = loadLink(slot);
  if (!l.grinderId || l.grinderLinked) return false;
  ProfileSlot s;
  TrainingSet set, lib;
  loadSlot(slot, s);
  loadTraining(slot, set);
  if (index >= s.grinders.count) return false;
  const NoiseProfile::Entry e = s.grinders.entries[index];
  TrainingSet own;
  copyOf(set, own, Kind::Grinder, index);
  removeGrinder(s, set, index);
  insertGrinder(s, set, e);
  copyOf(own, set, Kind::Grinder);
  nameFirstGrinder(s, l);
  NoiseProfile::Entry known;
  loadTrainFile(gearTrainPath(l.grinderId), lib);
  bool ok = true;
  if (!readGrinder(l.grinderId, known) || own.records.size() > countOf(lib, Kind::Grinder)) {
    ok = saveGearTraining(l.grinderId, set, Kind::Grinder) && writeGrinder(l.grinderId, e);
  }
  l.grinderLinked = true;
  if (!ok || !saveRaw(slot, s, kPartGrinders) || !saveTrainFile(trainPath(slot), set) || !saveLink(slot, l)) return false;
  // Andere Setups mit dieser Mühle, die noch keine gelernt haben, bekommen sie auch
  for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) {
    GearLink o = loadLink(i);
    if (i == slot || o.grinderId != l.grinderId || o.grinderLinked) continue;
    ProfileSlot other;
    loadRaw(i, other);
    if (other.grinders.count) continue;
    o.grinderLinked = true;
    ok = saveLink(i, o) && ok;
  }
  return ok;
}

bool forgetMachine(uint32_t id) {
  MachinePart m;
  if (!readMachine(id, m)) return false;
  ProfileSlot fresh;
  defaultSlot(0, fresh);
  m.pump = fresh.pump;
  return writeMachine(id, m) && saveTrainFile(gearTrainPath(id), TrainingSet{});
}

bool forgetGrinder(uint32_t id) {
  if (!id) return false;
  bool ok = true;
  ++changeCount;
  for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) {
    GearLink l = loadLink(i);
    if (l.grinderId != id || !l.grinderLinked) continue;
    ProfileSlot s;
    TrainingSet set;
    const bool stored = loadSlot(i, s);
    loadTraining(i, set);
    removeGrinder(s, set, 0);
    l.grinderLinked = false;
    if (stored) ok = saveRaw(i, s, kPartGrinders) && saveTrainFile(trainPath(i), set) && ok;
    ok = saveLink(i, l) && ok;
  }
  for (const String& p : {gearPath(id), gearTrainPath(id)}) {
    if (LittleFS.exists(p)) ok = LittleFS.remove(p) && ok;
  }
  return ok;
}

bool loadVibration(uint8_t slot, uint8_t& mode, float& thresholdDb) {
  MachinePart m;
  if (!readMachine(loadLink(slot).machineId, m) || !m.hasVib) return false;
  mode = m.vibMode;
  thresholdDb = m.vibDb;
  return isfinite(m.vibDb);
}

bool saveVibration(uint8_t slot, uint8_t mode, float thresholdDb) {
  const uint32_t id = loadLink(slot).machineId;
  MachinePart m;
  if (!readMachine(id, m)) return false;
  m.hasVib = 1;
  m.vibMode = mode;
  m.vibDb = thresholdDb;
  return writeMachine(id, m);
}

/// Bytes -> Base64-Text.
bool toBase64(const std::vector<uint8_t>& in, String& out) {
  size_t len = 0;
  mbedtls_base64_encode(nullptr, 0, &len, in.data(), in.size());
  std::vector<uint8_t> text(len + 1);
  if (mbedtls_base64_encode(text.data(), text.size(), &len, in.data(), in.size()) != 0) return false;
  text[len] = '\0';
  out = reinterpret_cast<const char*>(text.data());
  return true;
}

/// Base64-Text -> Bytes.
bool fromBase64(const String& in, std::vector<uint8_t>& out) {
  size_t len = 0;
  const auto* src = reinterpret_cast<const uint8_t*>(in.c_str());
  mbedtls_base64_decode(nullptr, 0, &len, src, in.length());
  out.resize(len);
  if (mbedtls_base64_decode(out.data(), out.size(), &len, src, in.length()) != 0) return false;
  out.resize(len);
  return true;
}

bool encodeTraining(const classifier::TrainingSet& set, String& out) {
  std::vector<uint8_t> buf;
  serializeTraining(set, buf);
  return toBase64(buf, out);
}

bool decodeTraining(const String& in, classifier::TrainingSet& set) {
  std::vector<uint8_t> buf;
  return fromBase64(in, buf) && parseTraining(buf.data(), buf.size(), set);
}

bool encodePart(const ProfileSlot& in, uint8_t part, String& out) {
  std::vector<uint8_t> buf;
  return serializePart(in, part, buf) && toBase64(buf, out);
}

bool decodePart(const String& in, uint8_t part, ProfileSlot& out) {
  std::vector<uint8_t> buf;
  if (!fromBase64(in, buf) || buf.size() > kMaxPartBytes || !parsePart(buf.data(), buf.size(), part, out)) {
    return false;
  }
  sanitize(out);
  return true;
}

uint32_t soundChanges() { return changeCount; }

namespace {
void append(std::vector<uint8_t>& out, const std::vector<uint8_t>& more) { out.insert(out.end(), more.begin(), more.end()); }

/// Nächster Block mit Kopf (Teil-Datei): rückt pos weiter. false = zu kurz
bool nextBlock(const std::vector<uint8_t>& in, size_t& pos, const uint8_t*& data, size_t& len) {
  PartHeader h{};
  if (in.size() - pos < sizeof(h)) return false;
  memcpy(&h, in.data() + pos, sizeof(h));
  if (h.size > kMaxPartBytes || in.size() - pos - sizeof(h) < h.size) return false;
  data = in.data() + pos;
  len = sizeof(h) + h.size;
  pos += len;
  return true;
}

/// Rest von in als Trainingsdaten (leer = keine).
bool restTraining(const std::vector<uint8_t>& in, size_t pos, TrainingSet& set) {
  set.records.clear();
  return pos == in.size() || parseTraining(in.data() + pos, in.size() - pos, set);
}

/// Unbenutzte Einträge leeren, damit gleiche Aufnahmen auch gleiche Bytes ergeben.
void clearUnused(ProfileSlot& s) {
  for (size_t i = s.noise.count; i < cfg::kMaxNoises; ++i) s.noise.entries[i] = {};
  for (size_t i = 0; i < cfg::kMaxGrinders; ++i) {
    char name[GrinderProfile::kNameLen] = {};
    if (i < s.grinders.count) strlcpy(name, s.grinders.names[i], sizeof(name));
    else s.grinders.entries[i] = {};
    memcpy(s.grinders.names[i], name, sizeof(name));
  }
}

bool packGear(uint32_t id, std::vector<uint8_t>& out) {
  std::vector<uint8_t> train;
  if (!readFile(gearPath(id), out, kMaxPartBytes)) return false;
  if (readFile(gearTrainPath(id), train, 1024 * 1024)) append(out, train);
  return true;
}

/// Mühle ist jetzt gelernt: allen Setups mit ihr zuordnen, in denen noch keine zugeordnet ist.
bool linkLearnedGrinder(uint32_t id) {
  NoiseProfile::Entry e;
  if (!readGrinder(id, e)) return false;
  bool ok = true;
  for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) {
    GearLink l = loadLink(i);
    if (l.grinderId != id || l.grinderLinked) continue;
    ProfileSlot s;
    TrainingSet set;
    const bool stored = loadRaw(i, s);
    loadTrainFile(trainPath(i), set);
    if (!insertGrinder(s, set, e)) continue;  // schon drei andere Mühlen gelernt
    nameFirstGrinder(s, l);
    if (stored) ok = saveRaw(i, s, kPartGrinders) && saveTrainFile(trainPath(i), set) && ok;
    l.grinderLinked = true;
    ok = saveLink(i, l) && ok;
  }
  return ok;
}
}  // namespace

bool packSound(soundsync::Kind kind, uint32_t id, uint8_t slot, std::vector<uint8_t>& out) {
  out.clear();
  if (!fsOk || !id) return false;
  if (kind == soundsync::Kind::Machine) {
    MachinePart m;
    return readMachine(id, m) && !m.pump.isDefault() && packGear(id, out);
  }
  if (kind == soundsync::Kind::Grinder) {
    NoiseProfile::Entry e;
    return readGrinder(id, e) && packGear(id, out);
  }
  const GearLink l = loadLink(slot);
  ProfileSlot s;
  TrainingSet all, set;
  if (l.setupId != id || !loadRaw(slot, s)) return false;
  loadTrainFile(trainPath(slot), all);
  if (l.grinderLinked && s.grinders.count) removeGrinder(s, all, 0);  // die Mühle des Setups wird für sich gesichert
  for (const classifier::Record& r : all.records) {
    if (r.kind != Kind::Pump) set.records.push_back(r);
  }
  if (!s.noise.count && !s.grinders.count && set.records.empty()) return false;
  clearUnused(s);
  const PartHeader h{kBundleMagic, kBundleVersion, 0};
  out.resize(sizeof(h));
  memcpy(out.data(), &h, sizeof(h));
  std::vector<uint8_t> part;
  for (uint8_t p : {kPartNoise, kPartGrinders}) {
    if (!serializePart(s, p, part)) return false;
    append(out, part);
  }
  serializeTraining(set, part);
  append(out, part);
  return true;
}

bool unpackSound(soundsync::Kind kind, uint32_t id, uint8_t slot, const std::vector<uint8_t>& in) {
  if (!fsOk || !id) return false;
  size_t pos = 0, len = 0;
  const uint8_t* p = nullptr;
  PartHeader h{};
  TrainingSet set;
  if (!nextBlock(in, pos, p, len)) return false;
  memcpy(&h, p, sizeof(h));

  if (kind != soundsync::Kind::Setup) {
    const bool machine = kind == soundsync::Kind::Machine;
    if (h.magic != (machine ? kMachineMagic : kGrinderMagic) || h.version != kGearVersion ||
        h.size != (machine ? sizeof(MachinePart) : sizeof(NoiseProfile::Entry)) || !restTraining(in, pos, set)) return false;
    for (const classifier::Record& r : set.records) {
      if (r.index || (r.kind != Kind::Background && r.kind != (machine ? Kind::Pump : Kind::Grinder))) return false;
    }
    const bool ok = saveTrainFile(gearTrainPath(id), set) && writeFile(gearPath(id), std::vector<uint8_t>(p, p + len));
    return ok && (machine || linkLearnedGrinder(id));
  }

  if (h.magic != kBundleMagic || h.version != kBundleVersion || h.size) return false;
  ProfileSlot from, to;
  if (!nextBlock(in, pos, p, len) || !parsePart(p, len, kPartNoise, from)) return false;
  if (!nextBlock(in, pos, p, len) || !parsePart(p, len, kPartGrinders, from) || !restTraining(in, pos, set)) return false;
  sanitize(from);
  const GearLink l = loadLink(slot);
  if (l.setupId != id) return false;
  TrainingSet own, out;
  loadSlot(slot, to);
  loadTraining(slot, own);
  // Die Mühle des Setups bleibt an erster Stelle, alles andere kommt von brewdb
  const uint8_t first = l.grinderLinked && to.grinders.count ? 1 : 0;
  to.noise = from.noise;
  to.grinders.count = first;
  for (uint8_t i = 0; i < from.grinders.count && to.grinders.count < cfg::kMaxGrinders; ++i) {
    to.grinders.entries[to.grinders.count] = from.grinders.entries[i];
    memcpy(to.grinders.names[to.grinders.count++], from.grinders.names[i], GrinderProfile::kNameLen);
  }
  copyOf(own, out, Kind::Pump);
  if (first) copyOf(own, out, Kind::Grinder, 0);
  copyOf(countOf(set, Kind::Background) ? set : own, out, Kind::Background);
  for (uint8_t i = 0; i < to.noise.count; ++i) copyOf(set, out, Kind::Noise, i, i);
  for (uint8_t i = first; i < to.grinders.count; ++i) copyOf(set, out, Kind::Grinder, i - first, i);
  return saveRaw(slot, to, kPartAll) && saveTrainFile(trainPath(slot), out);
}

std::vector<SyncEntry> loadSync() {
  std::vector<uint8_t> buf;
  std::vector<SyncEntry> list;
  PartHeader h{};
  if (!fsOk || !readFile(kSyncPath, buf, kMaxPartBytes) || buf.size() < sizeof(h)) return list;
  memcpy(&h, buf.data(), sizeof(h));
  if (h.magic != kSyncMagic || h.version != kSyncVersion || h.size != buf.size() - sizeof(h) || h.size % sizeof(SyncEntry)) return list;
  list.resize(h.size / sizeof(SyncEntry));
  if (h.size) memcpy(static_cast<void*>(list.data()), buf.data() + sizeof(h), h.size);
  return list;
}

bool saveSync(const std::vector<SyncEntry>& list) {
  if (!fsOk) return false;
  const PartHeader h{kSyncMagic, kSyncVersion, static_cast<uint32_t>(list.size() * sizeof(SyncEntry))};
  std::vector<uint8_t> buf(sizeof(h) + h.size), old;
  memcpy(buf.data(), &h, sizeof(h));
  if (h.size) memcpy(buf.data() + sizeof(h), list.data(), h.size);
  if (readFile(kSyncPath, old, kMaxPartBytes) && old == buf) return true;  // unverändert: Flash schonen
  return writeFile(kSyncPath, buf);
}

uint8_t loadActiveSlot() {
  const uint8_t s = prefs.getUChar("slot", 0);
  return s < cfg::kProfileSlots ? s : 0;
}

void saveActiveSlot(uint8_t slot) { prefs.putUChar("slot", slot); }

namespace {
/// Aufbau des NVS-Eintrags "filtN". Ändert sich FilterSetup, kFilterVersion erhöhen.
constexpr uint32_t kFilterVersion = 2;
struct FilterBlob {
  uint32_t version;
  FilterSetup f;
};
/// Aufbau bis Version 1, ohne Gießgeschwindigkeit.
struct FilterBlobV1 {
  uint32_t version;
  filter::Kind kind;
  struct {
    float doseG, waterG, bloomG;
    uint16_t bloomS;
    uint8_t pours;
    uint16_t totalS, pressS;
    uint8_t planned;
    uint16_t planS[filter::kMaxSteps];
    float planG[filter::kMaxSteps];
  } r;
  uint8_t sound;
};
bool readFilterV1(const char* key, FilterSetup& f) {
  FilterBlobV1 b{};
  if (prefs.getBytesLength(key) != sizeof(b) || prefs.getBytes(key, &b, sizeof(b)) != sizeof(b) || b.version != 1) return false;
  f.kind = b.kind;
  f.sound = b.sound;
  filter::Recipe& r = f.recipe;
  r.doseG = b.r.doseG;
  r.waterG = b.r.waterG;
  r.bloomG = b.r.bloomG;
  r.bloomS = b.r.bloomS;
  r.pours = b.r.pours;
  r.totalS = b.r.totalS;
  r.pressS = b.r.pressS;
  r.planned = b.r.planned;
  memcpy(r.planS, b.r.planS, sizeof(r.planS));
  memcpy(r.planG, b.r.planG, sizeof(r.planG));
  return true;
}
String filterKey(uint8_t slot) { return String("filt") + slot; }
}  // namespace

FilterSetup loadFilter(uint8_t slot) {
  FilterBlob b{};
  const String key = filterKey(slot);
  if (slot >= cfg::kProfileSlots || !prefs.isKey(key.c_str())) return FilterSetup{};
  if (!readFilterV1(key.c_str(), b.f) && (prefs.getBytesLength(key.c_str()) != sizeof(b) ||
      prefs.getBytes(key.c_str(), &b, sizeof(b)) != sizeof(b) || b.version != kFilterVersion)) {
    return FilterSetup{};
  }
  if (b.f.kind > filter::Kind::Timed) return FilterSetup{};
  filter::clamp(b.f.recipe);
  if (b.f.sound > 2) b.f.sound = 2;
  return b.f;
}

void saveFilter(uint8_t slot, const FilterSetup& f) {
  if (slot >= cfg::kProfileSlots) return;
  const FilterSetup old = loadFilter(slot);
  if (old.kind == f.kind && old.sound == f.sound && filter::same(old.recipe, f.recipe)) return;
  FilterBlob b{};
  b.version = kFilterVersion;
  b.f = f;
  if (prefs.putBytes(filterKey(slot).c_str(), &b, sizeof(b)) != sizeof(b)) Serial.println("[profil] FEHLER: Filterrezept nicht gespeichert");
}

uint8_t loadMicGain() {
  return constrain(prefs.getUChar("micGain", cfg::kMicGainDefault), cfg::kMicGainMin, cfg::kMicGainMax);
}

void saveMicGain(uint8_t gain) { prefs.putUChar("micGain", gain); }

uint8_t loadScreenOffMin() { return prefs.getUChar("scrOff", cfg::kScreenOffMinDefault); }

void saveScreenOffMin(uint8_t minutes) { prefs.putUChar("scrOff", minutes); }

namespace {
/// Das erste WLAN behält die bisherigen Schlüssel "ssid" und "pass", damit ältere Firmware es weiter findet.
String wifiKey(const char* base, size_t i) { return i ? base + String(i) : String(base); }

void writeNetworks(const std::vector<WifiSettings>& list) {
  for (size_t i = 0; i < cfg::kMaxNetworks; ++i) {
    const WifiSettings w = i < list.size() ? list[i] : WifiSettings{};
    const String ssid = wifiKey("ssid", i), pass = wifiKey("pass", i);
    if (prefs.isKey(ssid.c_str()) ? prefs.getString(ssid.c_str(), "") != w.ssid : w.ssid.length() > 0) prefs.putString(ssid.c_str(), w.ssid);
    if (prefs.isKey(pass.c_str()) ? prefs.getString(pass.c_str(), "") != w.password : w.password.length() > 0) prefs.putString(pass.c_str(), w.password);
  }
}
}  // namespace

std::vector<WifiSettings> loadNetworks() {
  std::vector<WifiSettings> list;
  for (size_t i = 0; i < cfg::kMaxNetworks; ++i) {
    const String ssid = wifiKey("ssid", i), pass = wifiKey("pass", i);
    if (!prefs.isKey(ssid.c_str())) continue;
    WifiSettings w;
    w.ssid = prefs.getString(ssid.c_str(), "");
    if (prefs.isKey(pass.c_str())) w.password = prefs.getString(pass.c_str(), "");
    if (w.ssid.length()) list.push_back(w);
  }
  return list;
}

void saveNetwork(const WifiSettings& w) {
  if (w.ssid.isEmpty()) return;
  std::vector<WifiSettings> list = loadNetworks();
  list.erase(std::remove_if(list.begin(), list.end(), [&](const WifiSettings& o) { return o.ssid == w.ssid; }), list.end());
  list.insert(list.begin(), w);
  if (list.size() > cfg::kMaxNetworks) list.resize(cfg::kMaxNetworks);
  writeNetworks(list);
}

void forgetNetwork(const String& ssid) {
  std::vector<WifiSettings> list = loadNetworks();
  list.erase(std::remove_if(list.begin(), list.end(), [&](const WifiSettings& o) { return ssid.isEmpty() || o.ssid == ssid; }), list.end());
  writeNetworks(list);
}

void clamp(DetectorSettings& s) {
  // fix() fängt auch NaN ab (z. B. aus einer beschädigten Datei oder einem Import)
  const DetectorSettings def;
  fix(s.levelThreshold, 0.05f, 1.0f, def.levelThreshold);
  s.onDelayMs = constrain(s.onDelayMs, (uint16_t)50, (uint16_t)3000);
  s.offDelayMs = constrain(s.offDelayMs, (uint16_t)100, (uint16_t)5000);
  fix(s.minShotSeconds, 0.0f, 60.0f, def.minShotSeconds);
}

}  // namespace settings
