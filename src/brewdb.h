// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file brewdb.h
 * @brief Bezüge automatisch ins Tagebuch auf brewdb.coffee laden (optional).
 *
 * Das Gerät meldet sich mit einem Schlüssel an, den man auf brewdb.coffee unter
 * Tagebuch → Geräte erzeugt. Das Passwort des Kontos kennt es nie. Welcher Kaffee
 * und welcher Mahlgrad gelten, wird auf brewdb eingestellt.
 *
 * Jeder Bezug landet zuerst als Datei im Flash (/brewdb) und wird erst nach der
 * Bestätigung des Servers gelöscht: Ohne WLAN oder nach einem Neustart geht nichts
 * verloren. Eine eindeutige Kennung verhindert doppelte Einträge.
 */
#pragma once

#include <Arduino.h>

#include "shot_log.h"

namespace brewdb {

struct Config {
  bool enabled = false;
  char key[68] = {};  ///< verlässt das Gerät nur in Richtung brewdb.coffee
};

/// Einstellungen laden, wartende Bezüge zählen (nach settings::begin()).
void begin();
/// Zyklisch aus loop(): startet den Versand, wenn etwas wartet und kein Bezug läuft.
void loop();

Config config();
/// Speichert die Einstellungen; ein neuer Schlüssel löst sofort einen Versuch aus.
void setConfig(const Config& c);
/// Sieht der Text wie ein Schlüssel von brewdb aus?
bool validKey(const char* key);

/// Fertigen Bezug in die Warteschlange stellen (nichts, wenn ausgeschaltet).
void add(const ShotRecord& rec, const shotlog::ShotInfo& info, const shotlog::Point* pts, size_t n);

/// Stand beim Hochladen der Bezüge von der SD-Karte.
struct Import {
  bool running = false;
  size_t done = 0;     ///< bearbeitet (gesendet oder übersprungen)
  size_t total = 0;
  size_t skipped = 0;  ///< ohne Uhrzeit oder unlesbar
};
/**
 * Alle Bezüge der SD-Karte hochladen, der älteste zuerst (nur Tab5). Läuft nebenbei
 * und nach einem Neustart weiter. Schon hochgeladene erkennt brewdb an der Kennung.
 * @return Anzahl der Bezüge (0 = keine Karte, keine Bezüge oder brewdb ausgeschaltet)
 */
size_t startImport();
void stopImport();
Import importStatus();

/// Verbindung prüfen und Wartendes sofort senden.
void test();

bool busy();
size_t pending();
/// Lesbarer Zustand für Webseite und Display.
String stateText();

}  // namespace brewdb
