// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file grind_trace.h
 * @brief Bestimmt die Mahldauer aus dem Pegelverlauf eines Mühlenlaufs.
 *
 * Die KI sagt nur ungefähr, wann eine Mühle zu hören war (bei einer knappen Aufnahme
 * zählt sie Stille davor und danach mit). Hier zählt allein, wie lange es so laut war
 * wie im lauten Teil dieses Laufs. Eingelernte Pegel spielen keine Rolle.
 * Reine Logik ohne Hardware.
 */
#pragma once

#include <algorithm>
#include <stddef.h>
#include <stdint.h>

class GrindTrace {
 public:
  struct Point {
    uint32_t ms;
    float db;
    bool grinder;  ///< die KI hört hier die Mühle
  };
  struct Result {
    bool valid = false;
    uint32_t ms = 0;     ///< Summe der lauten Abschnitte
    uint32_t endMs = 0;  ///< Ende des letzten
    float loudDb = 0, quietDb = 0, limitDb = 0;
  };
  static constexpr size_t kSize = 2048;        ///< rund 65 s
  static constexpr uint32_t kBeforeMs = 1000;  ///< Vorlauf vor dem ersten Mühlen-Frame

  void clear() { count_ = 0; }
  void add(uint32_t ms, float db, bool grinder) {
    ring_[head_] = {ms, db, grinder};
    head_ = (head_ + 1) % kSize;
    if (count_ < kSize) ++count_;
  }

  /**
   * @param firstMs, lastMs  Bereich, in dem die KI die Mühle gehört hat
   * Ausgewertet wird von kBeforeMs davor bis jetzt.
   */
  Result measure(uint32_t firstMs, uint32_t lastMs) {
    Result r;
    const size_t from = indexAt(firstMs - kBeforeMs);
    if (!count_ || static_cast<int32_t>(at(0).ms - firstMs) > 0) return r;  // Anfang schon überschrieben
    size_t n = 0, all = 0;
    for (size_t i = from; i < count_; ++i) {
      const Point& p = at(i);
      if (static_cast<int32_t>(p.ms - firstMs) >= 0 && static_cast<int32_t>(p.ms - lastMs) <= 0) tmp_[n++] = p.db;
    }
    if (n < 8) return r;
    r.loudDb = quantile(n, 0.8f);
    for (size_t i = from; i < count_; ++i) tmp_[all++] = at(i).db;
    r.quietDb = quantile(all, 0.05f);
    if (r.loudDb - r.quietDb < kMinSpanDb) return r;  // hebt sich nicht ab
    r.limitDb = std::max(r.loudDb - kDropDb, 0.5f * (r.loudDb + r.quietDb));

    // Laute Abschnitte: kurze Lücken gehören dazu, kurze Schläge (Siebträger) nicht
    bool open = false;
    uint32_t start = 0, end = 0;
    const auto close = [&] {
      const uint32_t len = end - start + kFrameMs;
      if (open && len >= kMinPartMs) {
        r.ms += len > kTailMs ? len - kTailMs : len;
        r.endMs = end;
      }
      open = false;
    };
    for (size_t i = from; i < count_; ++i) {
      const Point& p = at(i);
      if (p.db < r.limitDb) continue;
      if (open && p.ms - end > kGapMs) close();
      if (!open) start = p.ms;
      open = true;
      end = p.ms;
    }
    close();
    r.valid = r.ms > 0;
    return r;
  }

  /// Punkte ab ms (für den Diagnosebericht): Index des ersten, Anzahl, Zugriff.
  size_t indexAt(uint32_t ms) const {
    size_t i = 0;
    while (i < count_ && static_cast<int32_t>(at(i).ms - ms) < 0) ++i;
    return i;
  }
  size_t count() const { return count_; }
  const Point& at(size_t i) const { return ring_[(head_ + kSize - count_ + i) % kSize]; }

 private:
  static constexpr float kMinSpanDb = 5.0f;
  static constexpr float kDropDb = 8.0f;        ///< so weit unter dem lauten Teil ist die Mühle aus
  static constexpr uint32_t kFrameMs = 32;
  static constexpr uint32_t kTailMs = 64;       ///< so lange klingt die Glättung des Pegels nach
  static constexpr uint32_t kGapMs = 300;
  static constexpr uint32_t kMinPartMs = 400;

  float quantile(size_t n, float q) {
    const size_t k = std::min(n - 1, static_cast<size_t>(q * n));
    std::nth_element(tmp_, tmp_ + k, tmp_ + n);
    return tmp_[k];
  }

  Point ring_[kSize] = {};
  float tmp_[kSize] = {};
  size_t head_ = 0, count_ = 0;
};
