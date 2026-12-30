// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file late_dose.h
 * @brief Dosis nachträglich wiegen: Die Waage war beim Mahlen aus, der volle Siebträger kommt erst danach darauf.
 *
 * Dosis = Gewicht minus gespeicherter Siebträger. Lag er beim Einschalten schon auf der Waage, steht sie
 * auf 0 und fällt beim Abnehmen um dasselbe Gewicht. Reine Logik ohne Hardware, Test in test/late_dose.cpp.
 */
#pragma once

#include <math.h>
#include <stdint.h>

#include "config.h"

namespace latedose {

/// Dosis aus dem Gewicht (oder Gewichtssprung) eines vollen Siebträgers. @return g oder NAN
inline float fromWeight(float g, float portafilterG) {
  const float dose = roundf((fabsf(g) - portafilterG) * 10.0f) / 10.0f;
  return dose >= cfg::kMinLateDoseG && dose <= cfg::kMaxDoseG ? dose : NAN;
}

/// Zuletzt gewogener voller Siebträger.
struct Weighed {
  float doseG = NAN;  ///< NAN = keiner
  uint32_t atMs = 0;
  float stepG = NAN, rawG = NAN;  ///< woraus sie berechnet ist

  /**
   * Die Waage ist nach einer Änderung wieder ruhig.
   * @param step  Sprung zum vorigen ruhigen Gewicht (NAN = erstes)  @param raw  Gewicht der Waage
   */
  void settled(float step, float raw, float portafilterG, uint32_t nowMs) {
    stepG = step;
    rawG = raw;
    doseG = fromWeight(step, portafilterG);
    if (isnan(doseG)) doseG = fromWeight(raw, portafilterG);
    atMs = nowMs;
  }
  /// Es war ein anderer Siebträger (Brühprofil gewechselt): neu rechnen. Eine geänderte Dosis zählt wie neu gewogen.
  void portafilter(float portafilterG, uint32_t nowMs) {
    if (isnan(rawG)) return;
    if (nowMs - atMs >= cfg::kDoseValidMs) return clear();
    settled(stepG, rawG, portafilterG, nowMs);
  }
  void clear() { doseG = stepG = rawG = NAN; }
};

/// Was bisher als Dosis für den nächsten Bezug gilt.
struct Known {
  float doseG = NAN;
  uint32_t atMs = 0;
  bool late = false;  ///< selbst nachträglich gewogen: ein neuerer Wert ersetzt sie
};

enum class Use : uint8_t {
  None,
  Ask,   ///< anbieten: Es könnte auch etwas anderes so viel wiegen
  Take,  ///< übernehmen: Vorher lief die Mühle
};

/// @param ground  ein Mahlvorgang wartet auf seinen Bezug  @param grindEndMs  dessen Ende
inline Use use(const Weighed& w, const Known& k, bool ground, uint32_t grindEndMs, uint32_t nowMs) {
  const auto after = [](uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) > 0; };
  const auto valid = [&](uint32_t ms) { return !after(nowMs, ms + cfg::kDoseValidMs); };
  if (isnan(w.doseG) || !valid(w.atMs)) return Use::None;
  const bool take = ground && valid(grindEndMs) && after(w.atMs, grindEndMs);
  if (!isnan(k.doseG) && valid(k.atMs)) {
    if (k.late && !after(w.atMs, k.atMs)) return Use::None;  // schon übernommen
    // Eine Dosis von vor dem Mahlen gehört zur vorigen Portion
    if (!k.late && !(take && after(grindEndMs, k.atMs))) return Use::None;
  }
  return take ? Use::Take : Use::Ask;
}

}  // namespace latedose
