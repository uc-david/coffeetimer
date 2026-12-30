// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file classifier.h
 * @brief Kleiner Klassifikator, direkt auf dem Gerät trainiert (lineare
 *        Diskriminanzanalyse, LDA).
 *
 * Der Klassifikator lernt aus ALLEN Teach-Aufnahmen eines Profils gemeinsam,
 * worin sie sich unterscheiden (welche Frequenzbänder Pumpe, Mühlen,
 * Störgeräusche und Ruhe trennen) und gewichtet genau diese Bänder.
 *
 * Merkmal je Messfenster: Klangfarbe = 40 Bandpegel minus ihrem Mittelwert
 * (unabhängig von Lautstärke und Mikrofon-Verstärkung).
 *
 * Eine LDA kennt nur ihre Klassen und ordnet jedes Geräusch einer davon zu. Für
 * Mühlen wird deshalb zusätzlich der Abstand zu ihren Aufnahmen gemessen
 * (Result::strangeness): Was zu weit weg liegt, ist unbekannt.
 *
 * Trainingsdaten: Bei jedem Teach werden bis zu kMaxFramesPerRecord
 * Klangbilder gespeichert (int8, 0,5 dB Auflösung) – je Profil in einer eigenen
 * Datei (settings::loadTraining / saveTraining).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <vector>

#include "config.h"

namespace classifier {

/// Art einer Klasse.
enum class Kind : uint8_t { Pump = 0, Grinder = 1, Noise = 2, Background = 3 };

constexpr size_t kMaxFramesPerRecord = 200;  ///< Klangbilder je Aufnahme
constexpr size_t kMaxClasses = 1 + cfg::kMaxGrinders + cfg::kMaxNoises + 1;
constexpr float kQuantStep = 0.5f;           ///< dB je int8-Stufe

/// Klangbilder einer Teach-Aufnahme mit ihrer Klasse.
struct Record {
  Kind kind = Kind::Pump;
  uint8_t index = 0;            ///< Mühle/Störgeräusch: Position in der Liste
  std::vector<int8_t> frames;   ///< n × cfg::kNumBands, Klangfarbe in 0,5-dB-Stufen
  size_t count() const { return frames.size() / cfg::kNumBands; }
};

/// Alle Trainingsdaten eines Profils.
struct TrainingSet {
  std::vector<Record> records;

  /// Hängt eine Aufnahme an; je Klasse werden höchstens maxPerClass Aufnahmen
  /// behalten (die ältesten fallen weg).
  void add(Record&& r, size_t maxPerClass);
  /// Anzahl der Aufnahmen einer Klasse.
  size_t count(Kind kind, uint8_t index) const;
  /// Entfernt alle Aufnahmen einer Art (z. B. Pumpe bei "Ersetzen").
  void removeKind(Kind kind);
  /// Entfernt die Aufnahmen eines Listeneintrags und rückt die Nummern der
  /// folgenden nach (wie beim Löschen aus der Mühlen-/Störgeräusch-Liste).
  void removeEntry(Kind kind, uint8_t index);
};

/// Klangfarbe eines Messfensters (Bandpegel minus Mittelwert), quantisiert.
void quantizeShape(const float* bandDb, int8_t* out);

/// Ergebnis einer Klassifikation.
struct Result {
  bool valid = false;
  Kind kind = Kind::Background;  ///< wahrscheinlichste Klasse
  uint8_t index = 0;
  float probability = 0.0f;      ///< deren Wahrscheinlichkeit 0..1
  float pumpProbability = 0.0f;  ///< Wahrscheinlichkeit "Pumpe"
  /// Mühle: Abstand zur ähnlichsten Aufnahme, 1 = gerade noch erlaubt (sonst 0)
  float strangeness = 0.0f;
  bool known() const { return strangeness <= 1.0f; }
};

class Classifier {
 public:
  /**
   * Trainiert aus den Trainingsdaten. Benötigt mindestens zwei Klassen (jeder
   * Teach liefert sein Geräusch und Ruhe), sonst bleibt er unbenutzt.
   * @return true, wenn einsatzbereit
   */
  bool train(const TrainingSet& set);

  bool ready() const { return ready_; }
  size_t classCount() const { return classCount_; }
  size_t frameCount() const { return frames_; }
  /// Kennt der Klassifikator diese Art (z. B. ist die Pumpe eingelernt)?
  bool hasKind(Kind k) const;
  /**
   * Trefferquote (0..1) an Aufnahmen, die die KI nicht kennt: Jede Aufnahme wird
   * einmal weggelassen und mit dem Rest beurteilt. Richtig ist, was im Betrieb
   * zählt: Pumpe als Pumpe, Mühle als diese Mühle, alles andere als keines von beiden.
   * Mittel über Pumpe, Mühlen und Störgeräusche mit mindestens zwei Aufnahmen;
   * -1, solange es von Pumpe und Mühlen nur je eine gibt.
   */
  float accuracy() const { return accuracy_; }
  /// Dieselbe Trefferquote für eine einzelne Klasse (-1 = nicht prüfbar).
  float accuracy(Kind kind, uint8_t index) const;

  /// Klassifiziert ein Messfenster (Bandpegel in dB).
  Result classify(const float* bandDb) const;

 private:
  struct ClassInfo {
    Kind kind;
    uint8_t index;
    float accuracy;           ///< an unbekannten Aufnahmen, -1 = nicht prüfbar
    float w[cfg::kNumBands];  ///< Gewichte (Σ⁻¹·μ)
    float b;                  ///< Konstante (-½·μᵀΣ⁻¹μ)
  };
  /// Mittleres Klangbild einer Mühlen-Aufnahme und erlaubter Abstand davon.
  struct Reference {
    uint8_t index;
    uint8_t record;           ///< Position im Trainingssatz
    float limitDb;
    int8_t mean[cfg::kNumBands];
  };
  struct Stats;
  /// Gewichte aus Klassenmitteln und Streuung (Summe der Quadrate, nur untere Hälfte nötig) berechnen.
  bool solve(const Stats* stats, size_t classes, const double* scatter, double* work);
  void addReference(const Record& r, uint8_t record);
  /// Beurteilt jede Aufnahme mit einer KI, die sie nicht kennt (füllt accuracy).
  void crossValidate(const TrainingSet& set, const Stats* stats, const double* scatter, double* work);
  Result classifyShape(const float* x, int skipRecord) const;
  /// Diskriminanzwerte aller Klassen für ein Merkmal (float, schon entquantisiert).
  void scores(const float* x, float* out) const;
  Result pick(const float* score) const;

  ClassInfo classes_[kMaxClasses];
  Reference refs_[cfg::kMaxGrinders * cfg::kClsMaxRecords];
  size_t refCount_ = 0;
  size_t classCount_ = 0;
  size_t frames_ = 0;
  float accuracy_ = -1.0f;
  bool ready_ = false;
};

const char* kindName(Kind k);

}  // namespace classifier
