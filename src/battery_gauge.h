// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file battery_gauge.h
 * @brief Ladestand eines Li-Ionen-Akkus aus Spannung und Strom (Tab5).
 *
 * Die Spannung allein taugt nicht: Das Ladegerät hebt sie an (sofort "100 %"), Last
 * drückt sie. Deshalb wird der Spannungsabfall herausgerechnet, der Strom gezählt und
 * der gezählte Stand langsam zur Spannungskennlinie gezogen. 100 % gibt es erst, wenn
 * der Ladestrom ausläuft. Reine Logik ohne Hardware.
 */
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>

class BatteryGauge {
 public:
  /// Akku des Tab5 (NP-F550). Eine Abweichung gleicht die Kennlinie aus.
  static constexpr float kCapacityMah = 2000.0f;
  static constexpr float kIdleMa = 30.0f;       ///< darunter nur Messrauschen und Erhaltungsladung
  static constexpr float kFullCellMv = 4100.0f; ///< Ladegerät hält die Endspannung …
  static constexpr float kFullMa = 100.0f;      ///< … und der Strom ist fast weg: voll
  static constexpr uint32_t kFullMs = 60000;

  /**
   * Neuer Messwert.
   * @param cellMv  Spannung je Zelle
   * @param mA      + laden, - entladen
   * @param dtMs    Zeit seit dem letzten Messwert
   * @param stored  vor dem Neustart gespeicherter Stand (-1 = keiner), nur beim ersten Mal wichtig
   */
  void update(float cellMv, float mA, uint32_t dtMs, float stored = -1.0f) {
    if (!(cellMv > 2500.0f && cellMv < 4500.0f)) return;  // Lesefehler oder kein Akku
    const bool charge = mA > kIdleMa;
    const float est = fromVoltage(cellMv - mA * (charge ? kChargeOhm : kLoadOhm));
    if (soc_ < 0.0f) {
      // Beim Laden ist die Spannung unsicher: der gespeicherte Stand gilt, solange er plausibel ist
      soc_ = charge && stored >= 0.0f && fabsf(stored - est) < 25.0f ? stored : est;
    } else {
      soc_ += mA * dtMs / 3600000.0f / kCapacityMah * 100.0f;
      const float tau = charge ? kTauChargeMs : kTauLoadMs;
      soc_ += (est - soc_) * fminf(1.0f, dtMs / tau);
    }
    const bool tapered = cellMv >= kFullCellMv && mA > -kIdleMa && mA < kFullMa;
    fullMs_ = tapered ? fullMs_ + dtMs : 0;
    if (tapered && fullMs_ >= kFullMs) soc_ = 100.0f;
    else if (charge) soc_ = fminf(soc_, 99.0f);
    soc_ = fmaxf(0.0f, fminf(100.0f, soc_));
    // Anzeige: nicht zwischen zwei Prozentwerten flackern
    if (shown_ < 0 || fabsf(soc_ - shown_) > 0.8f || soc_ >= 100.0f) shown_ = static_cast<int>(lroundf(soc_));
  }

  int percent() const { return shown_; }  ///< -1 = noch nichts gemessen

  /// Ruhespannung einer Zelle -> Ladestand.
  static float fromVoltage(float mv) {
    static constexpr float kMv[] = {3300, 3500, 3600, 3680, 3740, 3790, 3840, 3910, 3980, 4060, 4120, 4170};
    static constexpr float kPct[] = {0, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
    constexpr size_t n = sizeof(kMv) / sizeof(kMv[0]);
    if (mv <= kMv[0]) return 0.0f;
    for (size_t i = 1; i < n; ++i) {
      if (mv < kMv[i]) return kPct[i - 1] + (kPct[i] - kPct[i - 1]) * (mv - kMv[i - 1]) / (kMv[i] - kMv[i - 1]);
    }
    return 100.0f;
  }

 private:
  static constexpr float kLoadOhm = 0.10f;    ///< Innenwiderstand je Zelle
  static constexpr float kChargeOhm = 0.20f;  ///< beim Laden kommt die Polarisation dazu
  static constexpr float kTauLoadMs = 300000.0f;
  static constexpr float kTauChargeMs = 1200000.0f;

  float soc_ = -1.0f;
  int shown_ = -1;
  uint32_t fullMs_ = 0;
};
