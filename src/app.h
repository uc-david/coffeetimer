// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file app.h
 * @brief Zentrale Anwendungslogik – verbindet Audio, Erkennung, Timer und Teach-Modus.
 *
 * Threading-Modell:
 *  - Ein eigener FreeRTOS-Task ("audio") liest kontinuierlich das Mikrofon,
 *    berechnet die Merkmale und füttert Detektor, Timer und Teach-Modus.
 *  - Display (loop) und Webserver greifen ausschließlich über snapshot() und
 *    die cmd*-Methoden zu.
 *  - Ein Mutex schützt alle gemeinsam genutzten Daten. Die rechenintensive FFT
 *    läuft außerhalb des Mutex, damit UI und Web nie lange blockiert werden.
 */
#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>

#include <atomic>
#include <freertos/semphr.h>

#include "audio_features.h"
#include "classifier.h"
#include "filter_guide.h"
#include "grind_timer.h"
#include "late_dose.h"
#include "machine.h"
#include "pump_detector.h"
#include "settings.h"
#include "shot_timer.h"
#include "teach_mode.h"
#include "vibration.h"

/**
 * Protokoll einer erkannten Pumpenphase (Diagnose): Mittel- und Minimalwerte
 * der Merkmale während die Pumpe als EIN galt (Pegel, Schwankung, KI). Damit
 * lässt sich z. B. nachvollziehen, warum eine Mühle als Pumpe erkannt wurde.
 */
struct DetectionEvent {
  uint32_t durationMs = 0;
  time_t endEpoch = 0;     ///< Uhrzeit des Endes (0 = unbekannt)
  uint16_t frames = 0;     ///< Anzahl ausgewerteter Frames
  FrameScores mean;        ///< Mittelwerte
  FrameScores min;         ///< Minimalwerte (schwächster Moment)
};

/// Kurzinfo zu einem Profil-Slot (für Listen auf Webseite und Display).
struct SlotSummary {
  char name[ProfileSlot::kNameLen] = {};
  uint32_t setupId = 0;       ///< Setup auf brewdb, zu dem die Aufnahmen gehören (0 = keins)
  settings::GearLink gear;    ///< dessen Maschine und Mühle (Nummer 0 = unbekannt)
  bool stored = false;        ///< Datei vorhanden (sonst Standardprofil)
  bool isDefault = true;      ///< Standardprofil ohne Teach
  uint8_t recordings = 0;
  uint8_t noiseCount = 0;
  uint8_t grinderCount = 0;
  float quality = 0.0f;
  filter::Kind kind = filter::Kind::Espresso;
};

/// Konsistente Momentaufnahme des gesamten Zustands für Anzeige und Webseite.
struct StatusSnapshot {
  // Profil
  uint8_t activeSlot = 0;
  char profileName[ProfileSlot::kNameLen] = {};
  uint32_t setupId = 0;           ///< Setup auf brewdb (0 = keins), profileName ist dann dessen Name
  bool profileDefault = true;     ///< Standardprofil ohne Teach
  bool lastSaveOk = true;         ///< letzter Speichervorgang erfolgreich
  bool profileValid = false;
  float profileBgDb = 0.0f;
  float profilePumpDb = 0.0f;
  float profileQuality = 0.0f;
  uint8_t profileRecordings = 0;
  uint8_t noiseCount = 0;         ///< Anzahl gelernter Störgeräusche
  float profileSteadyTh = 0.0f;   ///< max. Pegelschwankung in dB (aus dem Teach)

  // Erkennung
  DetectorStatus detector;
  DetectorSettings settings;

  // Timer
  bool pumpRunning = false;       ///< Pumpe läuft (Detektor bzw. Maschine, je nach Quelle)
  bool timerRunning = false;
  uint32_t timerMs = 0;
  size_t historyCount = 0;
  ShotRecord history[cfg::kHistorySize];

  // Teach-Modus
  TeachPhase teachPhase = TeachPhase::Idle;
  TeachMode teachMode = TeachMode::Pump;
  float teachProgress = 0.0f;
  uint32_t teachRecordedMs = 0;   ///< Dauer der laufenden Pumpenaufnahme
  const char* teachInstruction = "";
  float teachLiveDb = -90.0f;
  float teachBgDb = -90.0f;
  TeachResult teachResult;  ///< nur gültig in Phase Done

  // Waage (optional)
  bool scaleEnabled = false;
  bool scaleConnected = false;
  const char* scaleState = "";
  float scaleWeight = NAN;        ///< g, NAN = keine Daten
  float scaleFlow = 0.0f;         ///< g/s
  int scaleBattery = -1;
  bool scaleDoseMode = false;     ///< Dosier-Tara aktiv (Gewicht = Kaffeemehl)
  bool scaleTarePending = false;  ///< Dosier-Tara angefordert, Waage hat noch nicht tariert
  float doseG = NAN;              ///< zuletzt gewogene Dosis (für den nächsten Bezug)
  float lateDoseG = NAN;          ///< voller Siebträger gewogen, Dosis nur angeboten (cmdTakeDose)

  // Filterkaffee (nur Waage) und AeroPress (nur Zeit)
  filter::Kind kind = filter::Kind::Espresso;  ///< Art des aktiven Setups
  bool filterOn = false;          ///< nicht Espresso: keine Erkennung, dafür die Führung
  filter::View filter;
  filter::Button filterButton = filter::Button::Start;  ///< was die Aktionstaste gerade tut
  filter::Recipe filterRecipe;
  uint8_t filterSound = 0;        ///< Signaltöne: 0 = aus, 1 = leise, 2 = laut

  // Kaffeemaschine (optional, Bluetooth)
  bool machineEnabled = false;
  bool machineConnected = false;
  bool shotFromMachine = false;   ///< Timer folgt den Bezugsmeldungen der Maschine
  machine::Status machine;

  // Mühle
  uint8_t grinderCount = 0;       ///< gelernte Mühlen
  char grinderNames[cfg::kMaxGrinders][settings::GearLink::kNameLen] = {};
  bool grinderOn = false;         ///< eine Mühle läuft gerade
  int8_t grinderActive = -1;      ///< welche (-1 = keine)
  uint32_t grindMs = 0;           ///< Mahldauer für den nächsten Bezug, läuft beim Mahlen mit (0 = keine)
  uint32_t lastGrindMs = 0;       ///< zuletzt gemessene Mahldauer, bleibt nach dem Bezug stehen

  // Vibration (Beschleunigungssensor)
  uint8_t vibMode = 0;            ///< vibration::Mode
  bool vibAvailable = false;
  bool vibActive = false;
  float vibLevelDb = -120.0f;
  float vibBaselineDb = -120.0f;
  float vibThresholdDb = 8.0f;
  float vibSteadiness = 99.0f;

  // KI-Erkennung
  bool clsReady = false;          ///< trainiert (mind. zwei Klassen, z. B. Pumpe + Ruhe)
  bool clsPumpKnown = false;      ///< Pumpe ist eingelernt
  uint8_t clsClasses = 0;
  uint32_t clsFrames = 0;         ///< Klangbilder im Training
  float clsAccuracy = 0.0f;       ///< Trefferquote an unbekannten Aufnahmen 0..1, -1 = noch nicht prüfbar

  // Mikrofon
  uint8_t micGain = cfg::kMicGainDefault;
  float clipRatio = 0.0f;    ///< Übersteuerung (Spitzenwert, klingt langsam ab)

  // Diagnose
  uint32_t audioFrames = 0;  ///< Anzahl verarbeiteter Frames (Mikrofon lebt?)
};

class App {
 public:
  /// Lädt Einstellungen/Profil, startet Mikrofon und Audio-Task.
  void begin();

  /// Zyklisch aus loop() aufrufen: speichert geänderte Einstellungen verzögert.
  void loop();
  /// Noch nicht gespeicherte Einstellungen sofort speichern (z. B. beim Verlassen des Menüs).
  void flushSettings();

  /// Liefert eine threadsichere Kopie des aktuellen Zustands.
  void snapshot(StatusSnapshot& out);

  /// Aktuelle Erkennungseinstellungen (threadsicher).
  DetectorSettings settings();

  // --- Befehle (von Display und Webseite) ----------------------------------
  /// Startet den Teach-Modus für die Pumpe oder ein Störgeräusch.
  /// @return false bei geführter Zubereitung (dort gibt es nichts einzulernen)
  bool cmdStartTeach(TeachMode mode = TeachMode::Pump);
  void cmdCancelTeach();
  /// Beendet die Pumpenaufnahme vorzeitig ("Fertig").
  void cmdFinishTeach();
  /**
   * Übernimmt das Teach-Ergebnis (Pumpe: Profil, Störgeräusch: Liste ergänzen).
   * @param add   Pumpe: false = Profil ersetzen, true = bestehendes Profil ergänzen;
   *              Mühle / Störgeräusch: false = neuer Eintrag, true = dem ähnlichsten hinzufügen
   * @param note  optional: erhält einen Hinweistext (inkl. geänderter Einstellungen und KI-Ergebnis)
   * @return false bei Fehler-Ergebnis
   */
  bool cmdSaveTeach(bool add, String* note = nullptr);
  /// Erstellt einen Diagnosebericht (Klartext) zum Kopieren/Weitergeben.
  void diagnosticsText(String& out);

  /// Löscht alle gelernten Störgeräusche.
  void cmdClearNoise();
  /// Löscht ein einzelnes Störgeräusch (Index 0..count-1).
  bool cmdDeleteNoise(uint8_t index);
  /// Löscht bzw. benennt eine gelernte Mühle (Index 0..count-1).
  bool cmdDeleteGrinder(uint8_t index);
  bool cmdRenameGrinder(uint8_t index, const String& name);

  // --- Profil-Slots ----------------------------------------------------------
  /// Kurzinfo aller Slots und aktiver Slot.
  void slots(SlotSummary (&out)[cfg::kProfileSlots], uint8_t& active);
  /// Wechselt den aktiven Slot (lädt Profil, Störgeräusche, Schwellen).
  void cmdSelectSlot(uint8_t slot);
  bool cmdRenameSlot(uint8_t slot, const String& name);
  /// Ordnet einen Slot einem Setup auf brewdb samt Maschine und Mühle zu (alles 0 = löst sie) und nennt ihn so.
  bool cmdLinkSlot(uint8_t slot, const settings::GearLink& link, const String& name);
  /// Diese gelernte Mühle (Index) ist die des aktiven Setups.
  bool cmdLinkGrinder(uint8_t index);
  /// Aufnahmen einer Maschine bzw. Mühle in allen Setups löschen.
  bool cmdForgetGear(uint32_t id, bool grinder);
  /// Erkennung über Mikrofon/Vibration und Schwelle; gilt für die Maschine des aktiven Setups.
  void cmdSetVibration(const vibration::Config& c);
  /// Löscht einen Slot (danach Standardprofil). Der aktive bleibt bei seinem Setup, außer mit keepSetup = false.
  bool cmdDeleteSlot(uint8_t slot, bool keepSetup = true);
  /// Weder Bezug noch Einlernen: Aufnahmen dürfen gelesen und ersetzt werden.
  bool idle();
  /// Eingelerntes für brewdb lesen bzw. von dort übernehmen (siehe settings::packSound). false auch, wenn nicht idle().
  bool packSound(soundsync::Kind kind, uint32_t id, uint8_t slot, std::vector<uint8_t>& out);
  bool cmdUnpackSound(soundsync::Kind kind, uint32_t id, uint8_t slot, const std::vector<uint8_t>& in);
  /// Export als Text (Base64) bzw. Import aus Text in einen Slot.
  /// Export: jeder Teil (Pumpe+Einstellungen, Mühlen, Störgeräusche) und die
  /// KI-Trainingsdaten einzeln als Text.
  bool exportSlot(uint8_t slot, String& name, String& pump, String& grinders, String& noise, String& training);
  /// Lesbare Beschreibung eines Slots (Pumpe, Mühlen, Störgeräusche, Schwellen).
  bool slotText(uint8_t slot, String& out);
  /**
   * Import ausgewählter Teile in einen Slot. Nicht ausgewählte Teile des
   * Ziel-Slots bleiben unverändert (ihre Dateien werden nicht geschrieben).
   * @param parts   settings::Part-Bits
   * @param training KI-Trainingsdaten aus dem Export (leer = keine übernehmen): es
   *                 werden nur die Klangbilder der gewählten Teile ersetzt
   */
  bool cmdImportSlot(uint8_t slot, uint8_t parts, const String& pump, const String& grinders,
                     const String& noise, const String& training);

  /// Setzt die Mikrofon-Verstärkung (wird im Audio-Task übernommen).
  void cmdSetMicGain(uint8_t gain);
  /**
   * Timer auf 0.
   * @param withScale  alles auf 0: auch Mahldauer und Dosis für den nächsten Bezug, mit verbundener Waage Tara und deren Timer
   */
  void cmdResetTimer(bool withScale = true);
  void cmdClearHistory();

  // --- Filterkaffee, AeroPress -------------------------------------------------
  /// Art der Zubereitung eines Platzes. Ein Wechsel beginnt mit den üblichen Werten. false, solange gebrüht oder eingelernt wird
  bool cmdSetKind(uint8_t slot, filter::Kind kind);
  /// Rezept eines Platzes; gilt ab dem nächsten Kaffee. Gespeichert wird verzögert, damit +/- den Flash schont.
  void cmdFilterRecipe(uint8_t slot, const filter::Recipe& r);
  /// Die Aktionstaste (siehe StatusSnapshot::filterButton). false: gerade nicht möglich
  /// @param expected was die Taste beim Drücken zeigte: hat sich der Ablauf inzwischen weiterbewegt, passiert nichts
  bool cmdFilterButton(filter::Button expected);
  /// Waage von Hand tarieren. false: beim geführten Brühen, das würde die Wassermenge verfälschen
  bool cmdTare();
  /// Signaltöne des aktiven Setups: 0 = aus, 1 = leise, 2 = laut (mit Hörprobe)
  void cmdSetSound(uint8_t level);
  /**
   * Löscht einen gespeicherten Bezug von der SD-Karte und aus der Historie.
   * Nicht möglich, solange ein Bezug läuft oder noch gespeichert wird und während
   * vergangene Bezüge zu brewdb hochgeladen werden.
   * @param curve wie shotlog::Entry::curve
   */
  bool cmdDeleteShot(const char* curve);
  /// Leerer Siebträger liegt auf der Waage: auf 0 tarieren und die Dosier-Anzeige
  /// starten (die Mühle tariert danach nicht noch einmal). false = keine Waage.
  /// storedG: dabei übernommenes Siebträgergewicht (NAN = keins)
  /// waiting: Tara wartet noch auf ruhiges Gewicht (Ergebnis kommt als scale::notice()).
  bool cmdTarePortafilter(float* storedG = nullptr, bool* waiting = nullptr);
  /// Angebotene Dosis (StatusSnapshot::lateDoseG) für den nächsten Bezug übernehmen. false = keine mehr da.
  bool cmdTakeDose();
  /// Übernimmt Einstellungen sofort; gespeichert wird erst, wenn sie
  /// cfg::kSettingsSaveDelayMs lang unverändert bleiben (schont den Flash).
  void cmdApplySettings(DetectorSettings s);

 private:
  /// RAII-Sperre für den Mutex.
  class Lock {
   public:
    explicit Lock(SemaphoreHandle_t m) : m_(m) { xSemaphoreTake(m_, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(m_); }
   private:
    SemaphoreHandle_t m_;
  };

  static void audioTaskEntry(void* arg);
  void audioTask();
  void handleFrame(AudioFrame& f);  ///< Aufruf nur unter Mutex
  void applyMicGain(uint8_t gain);  ///< nur aus dem Audio-Task
  /// Ein Durchlauf des Audio-Tasks, solange geführt gebrüht wird: Mikrofon aus, Lautsprecher bei Bedarf an
  void guidedLoop();
  bool speakerFailed_ = false;    ///< nicht alle 30 ms neu versuchen, erst beim nächsten Kaffee

  // Filterkaffee (Aufruf nur unter Mutex)
  void handleFilter(uint32_t nowMs);
  void noteCue(filter::Cue c) { if (c != filter::Cue::None) cue_ = c; }
  void applyFilter(const filter::Actions& a, uint32_t nowMs);
  void loadFilterLocked();   ///< Art und Rezept des aktiven Platzes, Führung von vorn
  void saveFilterLocked();   ///< offene Rezeptänderung in den Flash

  // Slots (Aufruf nur unter Mutex)
  void loadSlotLocked(uint8_t slot);
  /// Speichert Teile des aktiven Slots (settings::Part, je eine Datei).
  bool persistLocked(uint8_t parts);
  void refreshSummariesLocked();
  const char* grinderNameLocked(uint8_t index) const;  ///< Mühle des Setups heißt wie auf brewdb
  /// Slot-Dateien haben sich geändert: aktiven Slot und Kurzinfos neu laden.
  void reloadLocked();
  void applyVibrationLocked();
  void summarize(const ProfileSlot& s, bool stored, SlotSummary& out);
  ProfileSlot& slotLocked(uint8_t slot);  ///< aktueller Stand eines Slots in slotBuf (unter Mutex)

  SemaphoreHandle_t mutex_ = nullptr;
  FeatureExtractor extractor_;
  PumpDetector detector_;
  ShotTimer timer_;
  TeachController teach_;
  PumpProfile profile_;
  NoiseProfile noise_;
  DetectorSettings settings_;
  uint32_t audioFrames_ = 0;

  // Slots
  uint8_t activeSlot_ = 0;
  char slotName_[ProfileSlot::kNameLen] = {};
  SlotSummary summaries_[cfg::kProfileSlots];
  bool lastSaveOk_ = true;
  // Atomar: loop() prüft beide ohne Sperre.
  std::atomic<bool> settingsDirty_{false};       ///< Einstellungen geändert, noch nicht gespeichert
  std::atomic<uint32_t> settingsChangedMs_{0};   ///< Zeitpunkt der letzten Änderung

  // Mikrofon
  std::atomic<uint8_t> requestedGain_{cfg::kMicGainDefault};
  uint8_t micGain_ = cfg::kMicGainDefault;  ///< aktuell aktive Verstärkung
  float clipPeak_ = 0.0f;

  // Waage
  uint32_t weightUntilMs_ = 0;  ///< bis dahin Endgewicht nachführen (0 = aus)
  uint32_t weightTares_ = 0;    ///< Tara-Zähler beim Pumpenstopp (Tara beendet das Nachführen)
  void handleGrinder(const AudioFrame& f);  ///< Dosier-Tara und Dosis (unter Mutex)
  GrinderProfile grinders_;     ///< Mühlen des aktiven Slots (Detektor hält einen Zeiger)

  // KI-Erkennung
  classifier::TrainingSet training_;   ///< Trainingsdaten des aktiven Slots
  classifier::Classifier classifier_;  ///< daraus trainiert (Detektor hält einen Zeiger)
  /// Übernimmt die Klangbilder der letzten Teach-Aufnahme (und ihrer Ruhe-Phase)
  /// in die Trainingsdaten, speichert sie und trainiert neu.
  void learnFromTeachLocked(classifier::Kind kind, uint8_t index, bool replaceKind);
  /// Speichert die Trainingsdaten des aktiven Slots (save) und trainiert neu.
  void retrainLocked(bool save);
  /// Klangbilder je Art (Pumpe, Mühle, Störgeräusch, Ruhe) eines Trainingssatzes.
  static void countFrames(const classifier::TrainingSet& t, size_t (&perKind)[4]);
  /// Voller Siebträger gewogen, der noch keine Dosis hat: übernehmen, anbieten oder nichts.
  latedose::Use lateDose(latedose::Weighed& w, uint32_t nowMs) const;
  void takeDose(const latedose::Weighed& w);
  bool grinderWasOn_ = false;
  GrindTimer grind_;            ///< gemessene Mahldauer
  bool grindTopUp_ = false;     ///< der laufende Mühlenlauf ist Nachmahlen
  bool grindDiscard_ = false;   ///< RESET während des Mahlens: der laufende Mühlenlauf zählt nicht
  uint32_t grinderOffMs_ = 0;   ///< letzter Stopp der Mühle (0 = noch nie)
  bool shotFromMachine_ = false;  ///< Timer folgt der Maschine (im Audio-Task gesetzt)
  float doseG_ = NAN;           ///< zuletzt gewogene Dosis
  uint32_t doseAtMs_ = 0;       ///< Zeitpunkt der Dosis
  bool doseLate_ = false;       ///< Dosis erst nach dem Mahlen gewogen (late_dose.h)
  float prevDoseG_ = NAN;       ///< Dosis vor dem letzten Mühlenstart (falls der eine Fehlerkennung war)
  uint32_t prevDoseAtMs_ = 0;
  uint32_t grinderTareMs_ = 0;  ///< letzter Mühlenstart, der die Dosis verworfen hat (0 = keiner)
  uint32_t doseTareMs_ = 0;     ///< Zeitpunkt der letzten Dosier-Tara
  // Filterkaffee
  settings::FilterSetup filter_;  ///< aktiver Platz
  filter::Guide guide_;
  filter::Cues cues_;
  filter::Cue cue_ = filter::Cue::None;  ///< wartet darauf, gespielt zu werden
  bool speakerOn_ = false;        ///< nur aus dem Audio-Task
  uint32_t speakerMs_ = 0;        ///< zuletzt gebraucht (nur Audio-Task)
  uint32_t filterSampleMs_ = 0;   ///< Empfangszeit des zuletzt verarbeiteten Messwerts
  std::atomic<bool> filterDirty_{false};
  std::atomic<uint32_t> filterChangedMs_{0};

  uint32_t grinderStarts_ = 0;  ///< Diagnose: erkannte Mühlenläufe

  // --- Diagnose ---
  static constexpr size_t kMaxEvents = 10;
  void accumulateEvent(const FrameScores& s);
  DetectionEvent events_[kMaxEvents];  ///< Ringpuffer, Index 0 = ältester
  size_t eventCount_ = 0;
  DetectionEvent current_;             ///< laufende Pumpenphase
  uint32_t rejectedFrames_ = 0;        ///< als Störgeräusch verworfene Frames
  String lastPumpTeach_;               ///< Kennwerte des zuletzt gespeicherten Teach
  String lastNoiseTeach_;
};

/// Einzige Instanz der Anwendung (liegt im PSRAM, beim ersten Aufruf angelegt).
App& app();
