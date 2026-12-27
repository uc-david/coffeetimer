// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file settings.h
 * @brief Persistente Daten: Profil-Slots, Mikrofon- und WLAN-Einstellungen.
 *
 * - Profile liegen als Dateien im LittleFS-Dateisystem (Partition "spiffs",
 *   3,4 MB): je Slot und Teil eine Datei (Pumpe, Störgeräusche, Mühlen,
 *   KI-Trainingsdaten). Mit Setup von brewdb zusätzlich je Maschine und Mühle
 *   (siehe settings::GearLink).
 * - Kleine Werte (aktiver Slot, Mikrofon-Verstärkung, WLAN) liegen im NVS
 *   (Arduino-Klasse Preferences).
 * Beides überlebt Neustarts und Firmware-Updates (auch OTA).
 */
#pragma once

#include <Arduino.h>

#include <vector>

#include <new>

#include "classifier.h"
#include "config.h"
#include "filter_guide.h"
#include "sound_sync.h"

/**
 * Pegel der Pumpe aus dem Teach. WAS zu hören ist, entscheidet die KI-Erkennung
 * (classifier.h, Trainingsdaten in eigener Datei); das Profil liefert, WIE LAUT
 * und WIE GLEICHMÄSSIG die Pumpe ist – damit leise oder unruhige Geräusche gar
 * nicht erst in Frage kommen.
 */
struct PumpProfile {
  bool valid = false;                   ///< true, sobald ein Teach gespeichert wurde
  uint8_t recordings = 0;               ///< Anzahl eingeflossener Teach-Aufnahmen
  float bgRmsDb = -90.0f;               ///< mittlerer Hintergrundpegel (dBFS)
  /// Referenzpegel der Pumpe (dBFS) – bewusst der *leise* Teil der Aufnahme
  /// (10 %-Perzentil), damit auch gedämpfter Lauf unter Druck erfasst wird.
  float pumpRmsDb = -90.0f;
  /// Maximale Pegelschwankung (dB, Standardabweichung über ~0,5 s), aus dem
  /// Teach berechnet. Kurze, unruhige Geräusche (Niesen, Sprache) liegen darüber.
  float steadyThreshold = 3.0f;
  float quality = 0.0f;                 ///< Qualitätswert der (letzten) Aufnahme 0..100
  /// Mikrofon-Verstärkung beim Teach. Wird sie später geändert, gleicht die
  /// Erkennung die Pegel rechnerisch aus.
  float micGain = cfg::kMicGainReference;

  /// true = Standardprofil ohne Teach (nur Pegel + Gleichmäßigkeit).
  bool isDefault() const { return valid && recordings == 0; }
};

/**
 * Gelernte Störgeräusche (z. B. Milchaufschäumer). Erkennt die KI eines davon,
 * wird es ignoriert. Je Eintrag nur die Pegel seiner Aufnahme (Anzeige) – die
 * Klangbilder liegen in den Trainingsdaten (Art Noise, Index = Position).
 */
struct NoiseProfile {
  struct Entry {
    float bgRmsDb = -90.0f;               ///< Hintergrundpegel bei der Aufnahme
    float levelDb = -90.0f;               ///< typischer (leiser) Pegel des Geräuschs
    float micGain = cfg::kMicGainReference; ///< Mikrofon-Verstärkung bei der Aufnahme
  };
  uint8_t count = 0;
  Entry entries[cfg::kMaxNoises];
};

/**
 * Gelernte Mühlen – getrennt von den Störgeräuschen. Werden bei der
 * Pumpenerkennung ignoriert und lösen die Mühlen-Tara aus. Ihr Pegel ist
 * zusätzlich Bedingung: Erst ab der Mitte zwischen eigenem Hintergrund und
 * Mahlpegel gilt eine Mühle als laufend.
 */
struct GrinderProfile {
  static constexpr size_t kNameLen = 16;
  uint8_t count = 0;
  NoiseProfile::Entry entries[cfg::kMaxGrinders];
  char names[cfg::kMaxGrinders][kNameLen] = {};  ///< frei wählbar (UTF-8)
};

/// Vom Benutzer einstellbare Erkennungsparameter.
struct DetectorSettings {
  /// Mindestpegel als Anteil des Abstands Hintergrund -> Pumpe (0..1).
  /// 0.5 = Pegel muss mindestens in der Mitte zwischen beiden liegen.
  float levelThreshold = 0.5f;
  /// So lange muss das Geräusch anliegen, bevor "Pumpe EIN" gemeldet wird.
  uint16_t onDelayMs = 300;
  /// So lange muss das Geräusch fehlen, bevor "Pumpe AUS" gemeldet wird.
  uint16_t offDelayMs = 700;
  /// Kürzere Pumpvorgänge (z. B. Spülen) werden nicht in die Historie übernommen.
  float minShotSeconds = 5.0f;
};

/// Inhalt eines Profil-Speicherplatzes.
struct ProfileSlot {
  static constexpr size_t kNameLen = 24;
  char name[kNameLen] = {};     ///< frei wählbarer Name (UTF-8)
  PumpProfile pump;
  NoiseProfile noise;
  DetectorSettings settings;
  GrinderProfile grinders;
};

/// WLAN-Zugangsdaten.
struct WifiSettings {
  String ssid;
  String password;
};

/// Setzt ein Objekt auf seine Standardwerte zurück, ohne ein Temporärobjekt
/// auf dem Stack anzulegen.
template <typename T>
void resetInPlace(T& v) {
  v.~T();
  new (&v) T();
}

/// Laden / Speichern aller persistenten Daten.
namespace settings {

/// Öffnet NVS und Dateisystem.
void begin();

/// Standardprofil (ohne Teach) für einen leeren Slot.
void defaultSlot(uint8_t slot, ProfileSlot& out);

/// Lädt einen Slot. false = leer/ungültig (out enthält dann das Standardprofil).
bool loadSlot(uint8_t slot, ProfileSlot& out);

/// Teile eines Slots – jeder liegt in einer eigenen Datei.
enum Part : uint8_t {
  kPartPump = 1,      ///< /slotN_pump.bin: Name, Pumpe, Einstellungen
  kPartNoise = 2,     ///< /slotN_noise.bin: Störgeräusche
  kPartGrinders = 4,  ///< /slotN_grinder.bin: Mühlen
  kPartAll = 7,
};

/// Speichert die angegebenen Teile eines Slots (nur deren Dateien werden
/// geschrieben). false = Schreibfehler (wird geprüft, nicht nur versucht).
bool saveSlot(uint8_t slot, const ProfileSlot& in, uint8_t parts = kPartAll);

/// Löscht einen Slot (danach wieder Standardprofil).
bool deleteSlot(uint8_t slot);

/// Ist der Slot belegt (gespeicherte Datei vorhanden)?
bool slotExists(uint8_t slot);

/**
 * Zu welchem Setup auf brewdb gehört ein Slot (Datei /slotN_setup.bin, 0 = keins)?
 *
 * Mit Maschine und Mühle liegen deren Aufnahmen je Gerät in /gear_<id>.bin und
 * /gear_<id>_train.bin und gelten in allen Setups mit diesem Gerät: Pumpe, Einstellungen und
 * Vibration bei der Maschine, das Mahlgeräusch bei der Mühle. Störgeräusche und Ruhe bleiben im
 * Slot. loadSlot()/loadTraining() setzen alles zusammen, saveSlot()/saveTraining() verteilen es.
 */
struct GearLink {
  static constexpr size_t kNameLen = 24;
  uint32_t setupId = 0, machineId = 0, grinderId = 0;
  bool grinderLinked = false;  ///< die erste Mühle des Slots ist die des Setups (weitere gehören nur zum Slot)
  char machine[kNameLen] = {}, grinder[kNameLen] = {};
};
GearLink loadLink(uint8_t slot);
/// Slot einem Setup samt Maschine und Mühle zuordnen (grinderLinked wird ignoriert). Vorhandene Aufnahmen
/// gehen dabei auf die Geräte über; vorher werden die Dateien des Slots nach /sicherung kopiert.
bool linkSlot(uint8_t slot, const GearLink& to);
/// Welche gelernte Mühle des Slots ist die des Setups? Sie rückt an die erste Stelle.
bool linkGrinder(uint8_t slot, uint8_t index);
/// Aufnahmen einer Maschine bzw. Mühle in allen Setups löschen.
bool forgetMachine(uint32_t id);
bool forgetGrinder(uint32_t id);

/// "Erkennung über" und Vibrations-Schwelle der Maschine. false = noch nichts gespeichert.
bool loadVibration(uint8_t slot, uint8_t& mode, float& thresholdDb);
bool saveVibration(uint8_t slot, uint8_t mode, float thresholdDb);

/// Trainingsdaten des Klassifikators (eigene Datei /slotN_train.bin).
/// load: false = keine/ungültige Datei (set ist dann leer).
bool loadTraining(uint8_t slot, classifier::TrainingSet& set);
bool saveTraining(uint8_t slot, const classifier::TrainingSet& set);
/// Trainingsdaten als Text (Base64, gleicher Aufbau wie die Datei) bzw. zurück.
bool encodeTraining(const classifier::TrainingSet& set, String& out);
bool decodeTraining(const String& in, classifier::TrainingSet& set);

/// Ein Teil eines Slots (kPartPump / kPartNoise / kPartGrinders) als Text
/// (Base64, gleicher Aufbau wie die Datei) bzw. zurück. decodePart schreibt
/// nur den angegebenen Teil von out.
bool encodePart(const ProfileSlot& in, uint8_t part, String& out);
bool decodePart(const String& in, uint8_t part, ProfileSlot& out);

/**
 * Eingelerntes für brewdb, getrennt nach Setup (Störgeräusche, Ruhe, weitere Mühlen), Maschine und Mühle.
 * @param slot Platz mit diesem Setup (nur bei Kind::Setup gebraucht)
 */
/// false = nichts eingelernt
bool packSound(soundsync::Kind kind, uint32_t id, uint8_t slot, std::vector<uint8_t>& out);
/// Prüft alles, bevor es etwas ersetzt. false = unbrauchbar oder Schreibfehler
bool unpackSound(soundsync::Kind kind, uint32_t id, uint8_t slot, const std::vector<uint8_t>& in);
/// Zählt bei jeder Änderung an gespeicherten Aufnahmen und Einstellungen.
uint32_t soundChanges();

/// Mit welchem Stand auf brewdb das Gerät zuletzt gleich war.
struct SyncEntry {
  uint32_t kind = 0;  ///< soundsync::Kind
  uint32_t id = 0;
  soundsync::Base base;
};
std::vector<SyncEntry> loadSync();
bool saveSync(const std::vector<SyncEntry>& list);

bool toBase64(const std::vector<uint8_t>& in, String& out);
bool fromBase64(const String& in, std::vector<uint8_t>& out);

/// Art der Zubereitung an einem Platz (NVS), dazu das zuletzt gültige Rezept für Filter bzw. AeroPress.
struct FilterSetup {
  filter::Kind kind = filter::Kind::Espresso;
  filter::Recipe recipe;
  uint8_t sound = 2;  ///< Signaltöne beim Brühen: 0 = aus, 1 = leise, 2 = laut
  bool on() const { return kind != filter::Kind::Espresso; }  ///< geführt, ohne Erkennung
};
FilterSetup loadFilter(uint8_t slot);
/// Schreibt nur bei Änderung.
void saveFilter(uint8_t slot, const FilterSetup& f);

uint8_t loadActiveSlot();
void saveActiveSlot(uint8_t slot);

uint8_t loadMicGain();
void saveMicGain(uint8_t gain);

/// Energiesparen: Display nach so vielen Minuten ohne Aktivität dimmen (0 = nie).
uint8_t loadScreenOffMin();
void saveScreenOffMin(uint8_t minutes);

/// Gemerkte WLANs, das zuletzt gespeicherte zuerst (höchstens cfg::kMaxNetworks).
std::vector<WifiSettings> loadNetworks();
/// Merkt sich ein WLAN oder ändert sein Passwort. Ist die Liste voll, fällt das älteste weg.
void saveNetwork(const WifiSettings& w);
/// Vergisst ein WLAN; leerer Name: alle.
void forgetNetwork(const String& ssid);

/// Plausibilisiert Einstellungen (z. B. aus der Webseite) auf gültige Bereiche.
void clamp(DetectorSettings& s);

}  // namespace settings
