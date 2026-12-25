// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file shot_recorder.h
 * @brief Zeichnet den laufenden Bezug auf: Brühkurve und Angaben vom Bezugsstart.
 *
 * Gemeinsam für beide Geräte. Die Oberfläche ruft sample() und finish() mit ihrem
 * Snapshot auf. Steht das Endgewicht fest (Nachtropfen), bekommt der Empfänger aus
 * begin() den fertigen Bezug – für die SD-Karte und brewdb. Alles läuft im loop-Task.
 */
#pragma once

#include "shot_log.h"

namespace recorder {

/// Jeder Messwert der Waage (meist 10/s) wird ein Punkt: 120 s ohne Ausdünnen.
constexpr size_t kMaxPoints = 1200;

using Finished = void (*)(const ShotRecord& rec, const shotlog::ShotInfo& info, const shotlog::Point* pts, size_t n);

/// Speicher anlegen (PSRAM) und Empfänger für fertige Bezüge setzen.
void begin(Finished onFinished);

/// Messwerte der Waage übernehmen. @param snapMs millis() beim Erstellen des Snapshots
void sample(const StatusSnapshot& snap, uint32_t snapMs);

/// Mit einem frischen Snapshot aufrufen: meldet den Bezug, sobald er fertig ist.
void finish(const StatusSnapshot& snap);

/// Läuft ein Bezug oder ist einer noch nicht gemeldet?
bool busy();

/// Kurve verwerfen (Reset).
void clear();

/// Kurve des laufenden bzw. letzten Bezugs.
const shotlog::Point* points();
size_t size();

}  // namespace recorder
