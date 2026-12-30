// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file grind_timer.h
 * @brief Misst, wie lange die Mühle für den nächsten Bezug gelaufen ist.
 *
 * Der Detektor meldet jeden Mühlenlauf mit Anfang und Ende. Nachmahlen zählt dazu,
 * ein neuer Mahlvorgang ersetzt den alten. Der nächste Bezug nimmt die Summe mit.
 * Reine Logik ohne Hardware.
 */
#pragma once

#include <stdint.h>

#include "config.h"

class GrindTimer {
 public:
  /**
   * Ein Mühlenlauf ist zu Ende.
   * @param topUp  Nachmahlen: zur bisherigen Zeit addieren statt neu beginnen
   */
  void finished(uint32_t startMs, uint32_t endMs, bool topUp) {
    const uint32_t ms = endMs - startMs;
    if (ms == 0 || ms > cfg::kMaxGrindMs) return;  // kein Mahlen, sondern ein Dauergeräusch
    prev_ = cur_;
    cur_ = {(topUp ? cur_.ms : 0) + ms, startMs, endMs};
    lastMs_ = cur_.ms;
  }

  /// Bezug beginnt. Eine "Mühle" unmittelbar davor war der Pumpenstart und zählt nicht.
  void shotStarted(uint32_t nowMs) {
    if (cur_.ms && nowMs - cur_.startMs < cfg::kGrinderBeforeShotMs) {
      cur_ = prev_;
      lastMs_ = cur_.ms;
    }
    prev_ = Run{};
  }

  /// Mahldauer für den gerade beendeten Bezug (einmalig). @return ms, 0 = nicht gemessen
  uint32_t take(uint32_t nowMs) {
    const uint32_t ms = cur_.ms && nowMs - cur_.endMs < cfg::kDoseValidMs ? cur_.ms : 0;
    clear();
    return ms;
  }

  /// Neue Portion wird vorbereitet.
  void clear() { cur_ = prev_ = Run{}; }

  /// Gemessen, aber noch keinem Bezug zugeordnet (0 = nichts).
  uint32_t pendingMs() const { return cur_.ms; }
  /// Zeit seit dem Ende des letzten offenen Mühlenlaufs.
  uint32_t sinceEndMs(uint32_t nowMs) const { return nowMs - cur_.endMs; }
  /// Ende des letzten offenen Mühlenlaufs.
  uint32_t endMs() const { return cur_.endMs; }
  /// Letzter Mahlvorgang, bleibt auch nach dem Bezug stehen (0 = noch keiner).
  uint32_t lastMs() const { return lastMs_; }

 private:
  struct Run {
    uint32_t ms = 0;       ///< Summe mit Nachmahlen
    uint32_t startMs = 0;  ///< Beginn des letzten Laufs
    uint32_t endMs = 0;
  };
  Run cur_, prev_;  ///< prev_: Stand vor dem letzten Lauf (falls der eine Fehlerkennung war)
  uint32_t lastMs_ = 0;
};
