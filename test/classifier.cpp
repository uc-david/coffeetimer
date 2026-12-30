// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
// Prüft src/classifier.cpp am PC mit erfundenen Klangbildern:
//   c++ -std=c++17 -Wall -Wextra -Isrc test/classifier.cpp src/classifier.cpp -o /tmp/classifier && /tmp/classifier
#include <cmath>
#include <cstdio>
#include <random>

#include "classifier.h"

using namespace classifier;

static int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; printf("FEHLER Zeile %d: %s\n", __LINE__, #x); } } while (0)

static std::mt19937 rng(1);

/// Bandpegel: Neigung über die Bänder, Buckel an einer Stelle, Rauschen.
static void sound(float slope, float peak, float noiseDb, float* db) {
  std::normal_distribution<float> n(0.0f, noiseDb);
  for (size_t b = 0; b < cfg::kNumBands; ++b) {
    const float d = (b - peak) / 3.0f;
    db[b] = -50.0f + slope * b + 15.0f * expf(-d * d) + n(rng);
  }
}

static Record record(Kind kind, uint8_t index, float slope, float peak, float noiseDb = 1.5f) {
  Record r;
  r.kind = kind;
  r.index = index;
  r.frames.resize(100 * cfg::kNumBands);
  float db[cfg::kNumBands];
  for (size_t i = 0; i < 100; ++i) {
    sound(slope, peak, noiseDb, db);
    quantizeShape(db, &r.frames[i * cfg::kNumBands]);
  }
  return r;
}

static Result hear(const Classifier& c, float slope, float peak) {
  float db[cfg::kNumBands];
  sound(slope, peak, 1.5f, db);
  return c.classify(db);
}

int main() {
  TrainingSet set;
  Classifier c;
  CHECK(!c.train(set) && !c.ready() && c.accuracy() < 0);
  set.add(record(Kind::Grinder, 0, 0.3f, 30), 5);
  CHECK(!c.train(set));  // eine Klasse genügt nicht
  set.add(record(Kind::Background, 0, -0.5f, 100), 10);
  set.add(record(Kind::Background, 0, -0.5f, 100), 10);
  CHECK(c.train(set) && c.accuracy() < 0);  // Mühle nur einmal aufgenommen: nicht prüfbar
  CHECK(set.count(Kind::Grinder, 0) == 1 && set.count(Kind::Background, 0) == 2 && set.count(Kind::Pump, 0) == 0);

  Result r = hear(c, 0.3f, 30);
  CHECK(r.kind == Kind::Grinder && r.probability > 0.9f && r.known());
  r = hear(c, 0.9f, 15);  // etwas ganz anderes: die KI kennt nur Mühle und Ruhe
  CHECK(r.kind == Kind::Grinder && r.probability > 0.9f && !r.known());

  // Zweite Aufnahme derselben Mühle mit anderem Klang (leer statt mit Bohnen): beide Varianten gelten
  set.add(record(Kind::Grinder, 0, 0.9f, 15), 5);
  CHECK(c.train(set));
  CHECK(hear(c, 0.9f, 15).known() && hear(c, 0.3f, 30).known());
  CHECK(c.accuracy() >= 0 && c.accuracy() < 0.1f);  // keine der beiden hilft, die andere zu erkennen
  set.add(record(Kind::Grinder, 0, 0.9f, 15), 5);
  set.add(record(Kind::Grinder, 0, 0.3f, 30), 5);
  CHECK(c.train(set) && c.accuracy() > 0.9f);

  set.add(record(Kind::Pump, 0, 0.0f, 5), 5);
  set.add(record(Kind::Pump, 0, 0.0f, 5), 5);
  set.add(record(Kind::Noise, 0, 0.0f, 22), 5);
  CHECK(c.train(set) && c.accuracy(Kind::Pump, 0) > 0.9f && c.accuracy(Kind::Grinder, 0) > 0.9f);
  CHECK(c.accuracy(Kind::Noise, 0) < 0 && c.accuracy(Kind::Background, 0) < 0 && c.accuracy(Kind::Grinder, 1) < 0);
  r = hear(c, 0.0f, 5);
  CHECK(r.kind == Kind::Pump && r.strangeness == 0.0f && r.known());

  // Stark schwankende Aufnahme: erlaubter Abstand wächst mit
  TrainingSet wild;
  wild.add(record(Kind::Grinder, 0, 0.3f, 30, 6.0f), 5);
  wild.add(record(Kind::Background, 0, -0.5f, 100), 10);
  CHECK(c.train(wild));
  size_t known = 0;
  float db[cfg::kNumBands];
  for (int i = 0; i < 200; ++i) {
    sound(0.3f, 30, 6.0f, db);
    const Result w = c.classify(db);
    known += w.kind == Kind::Grinder && w.known();
  }
  CHECK(known > 180);

  if (!failed) printf("alles in Ordnung\n");
  return failed ? 1 : 0;
}
