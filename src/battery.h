// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file battery.h
 * @brief Akkustand des Geräts (über den Power-Management-Chip, M5.Power).
 *
 * Der Wert wird zyklisch zwischengespeichert, damit Display und Webseite ihn
 * jederzeit ohne zusätzliche I2C-Zugriffe abfragen können.
 */
#pragma once

#include <stdint.h>

namespace battery {

/// Zyklisch aus loop() aufrufen; liest den Akku alle paar Sekunden aus.
void loop();

/// Ladestand in Prozent (0..100), -1 = unbekannt / kein Akku.
int level();

/// Messwerte dahinter: Spannung des Akkus in mV und Strom in mA (+ laden, - entladen). 0 am CoreS3.
int voltageMv();
int currentMa();

/// true, solange der Akku geladen wird (USB angeschlossen).
bool charging();

}  // namespace battery
