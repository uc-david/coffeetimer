// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file classifier.cpp
 * @brief Implementierung des Klassifikators (LDA mit Schrumpfung).
 */
#include "classifier.h"

#include <math.h>
#include <string.h>

#include <algorithm>
#include <memory>

namespace classifier {

namespace {

constexpr size_t B = cfg::kNumBands;
/// Schrumpfung der Kovarianz Richtung Diagonale: stabil auch mit wenigen
/// Klangbildern (sonst würde die 40×40-Matrix leicht singulär). Schwächer merkt sich
/// die KI Eigenheiten einzelner Aufnahmen und erkennt die Pumpe beim nächsten Mal nicht;
/// noch stärker hält sie Ruhe für die Pumpe.
constexpr double kShrinkage = 0.5;

bool sameClass(const Record& r, Kind kind, uint8_t index) {
  return r.kind == kind && (kind == Kind::Pump || kind == Kind::Background || r.index == index);
}

/// Cholesky-Zerlegung A = L·Lᵀ einer symmetrisch positiv definiten Matrix (in place, untere Hälfte).
bool choleskyFactor(double* a, size_t n) {
  for (size_t j = 0; j < n; ++j) {
    double d = a[j * n + j];
    for (size_t k = 0; k < j; ++k) d -= a[j * n + k] * a[j * n + k];
    if (d <= 1e-12) return false;
    a[j * n + j] = sqrt(d);
    for (size_t i = j + 1; i < n; ++i) {
      double s = a[i * n + j];
      for (size_t k = 0; k < j; ++k) s -= a[i * n + k] * a[j * n + k];
      a[i * n + j] = s / a[j * n + j];
    }
  }
  return true;
}

/// Löst L·Lᵀ·x = b.
void choleskySolve(const double* l, const double* b, double* x, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    double s = b[i];
    for (size_t k = 0; k < i; ++k) s -= l[i * n + k] * x[k];
    x[i] = s / l[i * n + i];
  }
  for (size_t i = n; i-- > 0;) {
    double s = x[i];
    for (size_t k = i + 1; k < n; ++k) s -= l[k * n + i] * x[k];
    x[i] = s / l[i * n + i];
  }
}

/// Mittleres Klangbild einer Aufnahme in dB.
void recordMean(const Record& r, float* mean) {
  int32_t sum[B] = {};
  for (size_t i = 0; i < r.count(); ++i) {
    for (size_t b = 0; b < B; ++b) sum[b] += r.frames[i * B + b];
  }
  for (size_t b = 0; b < B; ++b) mean[b] = sum[b] * kQuantStep / r.count();
}

/// Streuung einer Aufnahme um center zu scatter addieren (sign = -1: abziehen), nur untere Hälfte.
/// In part (float) summieren – der ESP32-S3 rechnet float in Hardware, double nur in Software.
void addScatter(const Record& r, const float* center, double sign, float* part, double* scatter) {
  std::fill(part, part + B * B, 0.0f);
  float x[B];
  for (size_t i = 0; i < r.count(); ++i) {
    const int8_t* f = &r.frames[i * B];
    for (size_t b = 0; b < B; ++b) x[b] = f[b] * kQuantStep - center[b];
    for (size_t p = 0; p < B; ++p) {
      const float xp = x[p];
      float* row = &part[p * B];
      for (size_t q = 0; q <= p; ++q) row[q] += xp * x[q];
    }
  }
  for (size_t p = 0; p < B; ++p) {
    for (size_t q = 0; q <= p; ++q) scatter[p * B + q] += sign * part[p * B + q];
  }
}

/// Mittlere Abweichung (RMS über alle Bänder) in dB.
float shapeDistance(const float* a, const float* b) {
  float s = 0.0f;
  for (size_t i = 0; i < B; ++i) s += (a[i] - b[i]) * (a[i] - b[i]);
  return sqrtf(s / B);
}

}  // namespace

const char* kindName(Kind k) {
  switch (k) {
    case Kind::Pump:       return "Pumpe";
    case Kind::Grinder:    return "Muehle";
    case Kind::Noise:      return "Stoergeraeusch";
    case Kind::Background: return "Ruhe";
  }
  return "?";
}

// ---------------------------------------------------------------------------
// Trainingsdaten
// ---------------------------------------------------------------------------

void TrainingSet::add(Record&& r, size_t maxPerClass) {
  // Älteste Aufnahmen derselben Klasse verdrängen, wenn zu viele
  size_t same = 0;
  for (const Record& x : records) same += sameClass(x, r.kind, r.index);
  while (same >= maxPerClass) {
    auto it = std::find_if(records.begin(), records.end(),
                           [&](const Record& x) { return sameClass(x, r.kind, r.index); });
    records.erase(it);
    --same;
  }
  records.push_back(std::move(r));
}

size_t TrainingSet::count(Kind kind, uint8_t index) const {
  size_t n = 0;
  for (const Record& r : records) n += r.count() && sameClass(r, kind, index);
  return n;
}

void TrainingSet::removeKind(Kind kind) {
  records.erase(std::remove_if(records.begin(), records.end(), [&](const Record& x) { return x.kind == kind; }),
                records.end());
}

void TrainingSet::removeEntry(Kind kind, uint8_t index) {
  records.erase(std::remove_if(records.begin(), records.end(),
                               [&](const Record& x) { return x.kind == kind && x.index == index; }),
                records.end());
  for (Record& x : records) {
    if (x.kind == kind && x.index > index) --x.index;
  }
}

void quantizeShape(const float* bandDb, int8_t* out) {
  float mean = 0.0f;
  for (size_t b = 0; b < B; ++b) mean += bandDb[b];
  mean /= B;
  for (size_t b = 0; b < B; ++b) {
    const float q = roundf((bandDb[b] - mean) / kQuantStep);
    out[b] = static_cast<int8_t>(q < -127.0f ? -127.0f : q > 127.0f ? 127.0f : q);
  }
}

// ---------------------------------------------------------------------------
// Training (LDA): Klassenmittel, gemeinsame Kovarianz, Gewichte Σ⁻¹·μ
// ---------------------------------------------------------------------------

/// Klassenmittel und Anzahl der Klangbilder.
struct Classifier::Stats {
  Kind kind;
  uint8_t index;
  size_t records;
  size_t n;
  double mean[B];
};

bool Classifier::train(const TrainingSet& set) {
  ready_ = false;
  classCount_ = 0;
  refCount_ = 0;
  frames_ = 0;
  accuracy_ = -1.0f;

  // Klassen bestimmen und Klassenmittel
  std::unique_ptr<Stats[]> stats(new Stats[kMaxClasses]);
  size_t nc = 0;
  auto statsOf = [&](const Record& r) -> Stats* {
    for (size_t c = 0; c < nc; ++c) {
      if (sameClass(r, stats[c].kind, stats[c].index)) return &stats[c];
    }
    return nullptr;
  };
  float mean[B];
  for (const Record& r : set.records) {
    if (!r.count()) continue;
    Stats* st = statsOf(r);
    if (!st) {
      if (nc >= kMaxClasses) continue;
      st = &stats[nc++];
      *st = Stats{r.kind, r.index, 0, 0, {}};
    }
    recordMean(r, mean);
    for (size_t b = 0; b < B; ++b) st->mean[b] += static_cast<double>(mean[b]) * r.count();
    st->n += r.count();
    ++st->records;
  }
  if (nc < 2) return false;
  size_t total = 0;
  for (size_t c = 0; c < nc; ++c) {
    for (size_t b = 0; b < B; ++b) stats[c].mean[b] /= stats[c].n;
    total += stats[c].n;
  }
  if (total <= nc) return false;

  // Gemeinsame Streuung innerhalb der Klassen
  std::unique_ptr<double[]> scatter(new double[B * B]());
  std::unique_ptr<double[]> work(new double[B * B]);
  {
    std::unique_ptr<float[]> part(new float[B * B]);
    for (const Record& r : set.records) {
      const Stats* st = r.count() ? statsOf(r) : nullptr;
      if (!st) continue;
      for (size_t b = 0; b < B; ++b) mean[b] = static_cast<float>(st->mean[b]);
      addScatter(r, mean, 1.0, part.get(), scatter.get());
    }
  }
  if (!solve(stats.get(), nc, scatter.get(), work.get())) return false;
  frames_ = total;
  for (size_t j = 0; j < set.records.size(); ++j) {
    if (set.records[j].kind == Kind::Grinder && set.records[j].count()) addReference(set.records[j], static_cast<uint8_t>(j));
  }
  ready_ = true;
  crossValidate(set, stats.get(), scatter.get(), work.get());
  return true;
}

bool Classifier::solve(const Stats* stats, size_t nc, const double* scatter, double* work) {
  size_t total = 0;
  for (size_t c = 0; c < nc; ++c) total += stats[c].n;
  if (total <= nc) return false;
  const double norm = 1.0 / static_cast<double>(total - nc);
  double avgVar = 0.0;
  for (size_t p = 0; p < B; ++p) avgVar += scatter[p * B + p] * norm;
  avgVar = std::max(avgVar / B, 1e-3);
  // Schrumpfung: (1-λ)·Σ + λ·mittlere Varianz·I
  for (size_t p = 0; p < B; ++p) {
    for (size_t q = 0; q <= p; ++q) work[p * B + q] = scatter[p * B + q] * norm * (1.0 - kShrinkage);
    work[p * B + p] += kShrinkage * avgVar;
  }
  if (!choleskyFactor(work, B)) return false;

  // Gewichte je Klasse: w = Σ⁻¹·μ, b = -½·μᵀ·w
  double w[B];
  for (size_t c = 0; c < nc; ++c) {
    choleskySolve(work, stats[c].mean, w, B);
    ClassInfo& ci = classes_[c];
    ci.kind = stats[c].kind;
    ci.index = stats[c].index;
    ci.accuracy = -1.0f;
    double bias = 0.0;
    for (size_t b = 0; b < B; ++b) {
      ci.w[b] = static_cast<float>(w[b]);
      bias += stats[c].mean[b] * w[b];
    }
    ci.b = static_cast<float>(-0.5 * bias);
  }
  classCount_ = nc;
  return true;
}

void Classifier::addReference(const Record& r, uint8_t record) {
  if (refCount_ >= sizeof(refs_) / sizeof(refs_[0])) return;
  Reference& ref = refs_[refCount_++];
  ref.index = r.index;
  ref.record = record;
  float mean[B], x[B];
  recordMean(r, mean);
  for (size_t b = 0; b < B; ++b) {
    ref.mean[b] = static_cast<int8_t>(lroundf(mean[b] / kQuantStep));
    mean[b] = ref.mean[b] * kQuantStep;
  }
  std::vector<float> d(r.count());
  for (size_t i = 0; i < d.size(); ++i) {
    for (size_t b = 0; b < B; ++b) x[b] = r.frames[i * B + b] * kQuantStep;
    d[i] = shapeDistance(x, mean);
  }
  const size_t p90 = d.size() * 9 / 10;
  std::nth_element(d.begin(), d.begin() + p90, d.end());
  ref.limitDb = std::min(std::max(d[p90] + cfg::kClsStrangeMarginDb, cfg::kClsStrangeDb), cfg::kClsStrangeMaxDb);
}

void Classifier::crossValidate(const TrainingSet& set, const Stats* stats, const double* scatter, double* work) {
  std::unique_ptr<Stats[]> rest(new Stats[kMaxClasses]);
  std::unique_ptr<double[]> restScatter(new double[B * B]);
  std::unique_ptr<float[]> part(new float[B * B]);
  std::unique_ptr<Classifier> cls(new Classifier(*this));
  size_t hits[kMaxClasses] = {}, tested[kMaxClasses] = {};
  float mean[B], x[B];
  for (size_t j = 0; j < set.records.size(); ++j) {
    const Record& r = set.records[j];
    // Ruhe scheidet im Betrieb schon am Pegel aus: nicht prüfen
    if (!r.count() || r.kind == Kind::Background) continue;
    size_t c = 0;
    while (c < classCount_ && !sameClass(r, stats[c].kind, stats[c].index)) ++c;
    if (c == classCount_ || stats[c].records < 2) continue;

    // Aufnahme aus Mittel und Streuung ihrer Klasse herausrechnen
    recordMean(r, mean);
    std::copy(stats, stats + classCount_, rest.get());
    memcpy(restScatter.get(), scatter, sizeof(double) * B * B);
    addScatter(r, mean, -1.0, part.get(), restScatter.get());
    Stats& own = rest[c];
    const double n = stats[c].n, k = r.count();
    own.n -= r.count();
    for (size_t p = 0; p < B; ++p) {
      const double dp = stats[c].mean[p] - mean[p];
      for (size_t q = 0; q <= p; ++q) restScatter[p * B + q] -= n * k / (n - k) * dp * (stats[c].mean[q] - mean[q]);
      own.mean[p] = (stats[c].mean[p] * n - mean[p] * k) / (n - k);
    }
    if (!cls->solve(rest.get(), classCount_, restScatter.get(), work)) continue;

    for (size_t i = 0; i < r.count(); ++i) {
      for (size_t b = 0; b < B; ++b) x[b] = r.frames[i * B + b] * kQuantStep;
      const Result res = cls->classifyShape(x, static_cast<int>(j));
      const bool sure = res.probability >= cfg::kClsMinProb;
      const bool pump = sure && res.kind == Kind::Pump;
      const bool grinder = sure && res.kind == Kind::Grinder && res.known();
      hits[c] += r.kind == Kind::Pump ? pump : r.kind == Kind::Grinder ? grinder && res.index == r.index : !pump && !grinder;
    }
    tested[c] += r.count();
  }
  float sum = 0.0f;
  size_t n = 0;
  bool wanted = false;  // Pumpe oder eine Mühle ist prüfbar
  for (size_t c = 0; c < classCount_; ++c) {
    if (!tested[c]) continue;
    classes_[c].accuracy = static_cast<float>(hits[c]) / tested[c];
    sum += classes_[c].accuracy;
    ++n;
    wanted = wanted || classes_[c].kind == Kind::Pump || classes_[c].kind == Kind::Grinder;
  }
  accuracy_ = wanted ? sum / n : -1.0f;
}

float Classifier::accuracy(Kind kind, uint8_t index) const {
  for (size_t c = 0; c < classCount_; ++c) {
    if (classes_[c].kind == kind && (kind == Kind::Pump || kind == Kind::Background || classes_[c].index == index)) {
      return classes_[c].accuracy;
    }
  }
  return -1.0f;
}

void Classifier::scores(const float* x, float* out) const {
  for (size_t c = 0; c < classCount_; ++c) {
    float s = classes_[c].b;
    for (size_t b = 0; b < B; ++b) s += classes_[c].w[b] * x[b];
    out[c] = s;
  }
}

bool Classifier::hasKind(Kind k) const {
  for (size_t c = 0; c < classCount_; ++c) {
    if (classes_[c].kind == k) return true;
  }
  return false;
}

Result Classifier::pick(const float* score) const {
  Result r;
  size_t best = 0;
  for (size_t c = 1; c < classCount_; ++c) {
    if (score[c] > score[best]) best = c;
  }
  // Wahrscheinlichkeiten (Softmax) relativ zum besten Wert -> numerisch stabil
  float sum = 0.0f, pump = 0.0f, bestP = 0.0f;
  for (size_t c = 0; c < classCount_; ++c) {
    const float e = expf(score[c] - score[best]);
    sum += e;
    if (classes_[c].kind == Kind::Pump) pump += e;
    if (c == best) bestP = e;
  }
  r.valid = true;
  r.kind = classes_[best].kind;
  r.index = classes_[best].index;
  r.probability = bestP / sum;
  r.pumpProbability = pump / sum;
  return r;
}

Result Classifier::classify(const float* bandDb) const {
  if (!ready_) return Result{};
  int8_t q[B];
  quantizeShape(bandDb, q);  // gleiche Aufbereitung wie beim Training
  float x[B];
  for (size_t b = 0; b < B; ++b) x[b] = q[b] * kQuantStep;
  return classifyShape(x, -1);
}

Result Classifier::classifyShape(const float* x, int skipRecord) const {
  float score[kMaxClasses], mean[B];
  scores(x, score);
  Result r = pick(score);
  if (r.kind != Kind::Grinder) return r;
  r.strangeness = 99.0f;
  for (size_t i = 0; i < refCount_; ++i) {
    const Reference& ref = refs_[i];
    if (ref.index != r.index || ref.record == skipRecord) continue;
    for (size_t b = 0; b < B; ++b) mean[b] = ref.mean[b] * kQuantStep;
    r.strangeness = std::min(r.strangeness, shapeDistance(x, mean) / ref.limitDb);
  }
  return r;
}

}  // namespace classifier
