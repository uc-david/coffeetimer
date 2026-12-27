// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file shot_recorder.cpp
 * @brief Implementierung der Bezugsaufzeichnung.
 */
#include "shot_recorder.h"

#include <esp_heap_caps.h>

#include <algorithm>

#include "machine.h"
#include "scale.h"

namespace {

using recorder::kMaxPoints;
using shotlog::Point;

constexpr uint32_t kCurveMinStepMs = 50;   ///< dichter als 20 Punkte/s nicht
constexpr uint32_t kCurveFlowMs = 1000;    ///< Zeitfenster für den Durchfluss
/// Fällt das Gewicht zwischen zwei Messwerten um mehr, wurde tariert.
constexpr float kCurveTareDropG = 2.0f;
/// Steigt es schneller (g/s), ist es kein Kaffee: Tara aus dem Minus, Tasse aufgestellt …
constexpr float kCurveMaxFlowGs = 20.0f;
/// Filterkaffee: Hier wird nicht tariert. Weniger Gewicht heißt angehoben (Schwenken), ein Sprung nach oben Druck auf die Waage.
constexpr float kFilterDropG = 8.0f;
constexpr float kFilterMaxFlowGs = filter::kMaxPourGs;
constexpr uint32_t kFilterBackMs = 5000;  ///< so lange hoch bleibt nur echtes Wasser (z. B. nach dem Anheben nachgegossen)

Point* curve = nullptr;       ///< kMaxPoints Punkte im PSRAM (nullptr = kein Speicher, dann ohne Kurve)
size_t curveN = 0;
uint32_t curveStepMs = kCurveMinStepMs;  ///< Mindestabstand (verdoppelt sich beim Ausdünnen)
bool curveShot = false;       ///< Bezug läuft (Aufzeichnung aktiv)
uint32_t curveStartMs = 0;    ///< millis() bei Bezugszeit 0
uint32_t curveLastMs = 0;     ///< Empfangszeit des zuletzt übernommenen Messwerts

recorder::Finished handler = nullptr;
shotlog::ShotInfo shotInfo;   ///< Angaben vom Beginn des laufenden/letzten Bezugs
uint32_t saveDueMs = 0;       ///< dann melden (Endgewicht steht fest); 0 = nichts offen
ShotRecord histMark;          ///< neuester Historien-Eintrag vor dem Bezug
size_t histMarkCount = 0;

/// Bezug melden, sobald er in der Historie steht (zu kurze Läufe zählen nicht).
void report(const StatusSnapshot& snap) {
  saveDueMs = 0;
  if (snap.historyCount == 0) return;
  const ShotRecord& r = snap.history[0];
  if (snap.historyCount == histMarkCount && r.durationMs == histMark.durationMs && r.endEpoch == histMark.endEpoch) {
    return;  // kein neuer Eintrag
  }
  if (handler) handler(r, shotInfo, curve, curveN);
}

/// Beim Bezugsstart: Angaben festhalten, die sich danach ändern können.
void startShotRecord(const StatusSnapshot& snap) {
  if (saveDueMs) report(snap);  // vorheriger Bezug noch offen -> jetzt melden
  histMarkCount = snap.historyCount;
  histMark = snap.historyCount ? snap.history[0] : ShotRecord{};
  shotInfo = shotlog::ShotInfo{};
  strlcpy(shotInfo.profile, snap.profileName, sizeof(shotInfo.profile));
  shotInfo.kind = snap.kind;
  if (snap.machineConnected && !snap.filterOn) {
    const machine::Status& m = snap.machine;
    strlcpy(shotInfo.machine, m.model[0] ? m.model : m.name, sizeof(shotInfo.machine));
    shotInfo.coffeeTemp = m.coffeeTemp;
    shotInfo.coffeeTarget = m.coffeeTarget;
  }
  shotInfo.fromMachine = snap.shotFromMachine;
}

void addPoint(uint32_t t, float g) {
  if (curveN && shotInfo.kind == filter::Kind::Filter) {
    const Point& last = curve[curveN - 1];
    const uint32_t dt = t - last.t;
    if (g < last.g - kFilterDropG || (dt < kFilterBackMs && g > last.g + std::max(6.0f, kFilterMaxFlowGs * std::max(0.1f, dt / 1000.0f)))) return;
    if (dt < curveStepMs) return;
  } else if (curveN) {
    const Point& last = curve[curveN - 1];
    // Tara während des Bezugs (z. B. automatisch beim Pumpenstart) oder Tasse
    // aufgestellt: bisherige Punkte mitverschieben, damit die Kurve ohne Sprung
    // weiterläuft (sonst ein riesiger Durchfluss am Anfang).
    const float dtS = std::max(0.05f, (t - last.t) / 1000.0f);
    if (g < last.g - kCurveTareDropG || g > last.g + std::max(kCurveTareDropG, kCurveMaxFlowGs * dtS)) {
      const float shift = g - last.g;
      for (size_t i = 0; i < curveN; ++i) curve[i].g += shift;
    }
    if (t < last.t + curveStepMs) return;
  } else if (t > 0) {
    curve[curveN++] = {0, g, 0.0f};  // Kurve beginnt bei Bezugszeit 0
  }
  if (curveN >= kMaxPoints) {  // voll: jeden zweiten Punkt verwerfen
    for (size_t i = 0; i < kMaxPoints / 2; ++i) curve[i] = curve[2 * i];
    curveN = kMaxPoints / 2;
    curveStepMs *= 2;
  }
  // Durchfluss: Steigung gegenüber dem Punkt ~1 s davor
  float flow = 0.0f;
  size_t j = curveN;
  while (j > 0 && t - curve[j - 1].t <= kCurveFlowMs) --j;
  if (j < curveN) {
    const Point& ref = curve[j];
    if (t - ref.t >= 200) flow = std::max(0.0f, (g - ref.g) * 1000.0f / (t - ref.t));
  }
  curve[curveN++] = {t, g, flow};
}

}  // namespace

namespace recorder {

void begin(Finished onFinished) {
  handler = onFinished;
  if (!curve) curve = static_cast<Point*>(heap_caps_malloc(kMaxPoints * sizeof(Point), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!curve) Serial.println("[recorder] Kein Speicher für die Brühkurve");
}

/// Übernimmt alle Messwerte der Waage mit ihrer Empfangszeit – unabhängig davon,
/// wie lange das Zeichnen dauert.
void sample(const StatusSnapshot& snap, uint32_t snapMs) {
  if (!snap.timerRunning) {
    // Bezug zu Ende: melden, wenn das Endgewicht (Nachtropfen) feststeht
    if (curveShot) saveDueMs = millis() + cfg::kWeightSettleMs + 1500;
    curveShot = false;
    return;
  }
  if (!curveShot) {  // neuer Bezug
    curveShot = true;
    startShotRecord(snap);
    clear();
    // Der Timer startet rückdatiert (Erkennung braucht einen Moment): schon
    // empfangene Messwerte ab Bezugszeit 0 mitnehmen.
    curveStartMs = snapMs - snap.timerMs;
    curveLastMs = curveStartMs - 1;
  }
  if (!snap.scaleEnabled || !curve || snap.kind == filter::Kind::Timed) return;
  scale::WeightSample s[16];
  size_t n;
  do {
    n = scale::samplesSince(curveLastMs, s, 16);
    for (size_t i = 0; i < n; ++i) {
      addPoint(s[i].ms - curveStartMs, s[i].g);
      curveLastMs = s[i].ms;
    }
  } while (n == 16);
}

void finish(const StatusSnapshot& snap) {
  if (saveDueMs && static_cast<int32_t>(millis() - saveDueMs) >= 0) report(snap);
}

bool busy() { return curveShot || saveDueMs; }

void clear() {
  curveN = 0;
  curveStepMs = kCurveMinStepMs;
}

const Point* points() { return curve; }
size_t size() { return curveN; }

}  // namespace recorder
