// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file shot_log.h
 * @brief Bezüge auf der microSD-Karte speichern (Tab5).
 *
 * Steckt eine Karte (FAT32), wird jeder Bezug gespeichert:
 *  - /coffeetimer/kurven/NNNN_JJJJ-MM-TT_hh-mm-ss.csv: Daten des Bezugs als
 *    Kommentarzeilen und die Brühkurve (Zeit, Gewicht, Durchfluss)
 *  - /coffeetimer/bezuege.csv: eine Zeile je Bezug (zum Auswerten in einer Tabelle)
 *
 * Gespeicherte Bezüge lassen sich wieder lesen (Liste, Kurve) – für die
 * Ansicht am Display und auf der Webseite.
 *
 * Einstecken und Herausziehen erkennt poll() im laufenden Betrieb, vor jedem
 * Speichern wird zusätzlich geprüft. Ohne Karte passiert nichts.
 * Am CoreS3 (SD am Display-SPI) ist das Speichern nicht eingebaut.
 */
#pragma once

#include <Arduino.h>
#include <FS.h>

#include "app.h"

namespace shotlog {

/// Ein Punkt der Brühkurve.
struct Point {
  uint32_t t;   ///< Bezugszeit in ms
  float g;      ///< Gewicht in g
  float flow;   ///< Durchfluss in g/s
};

/// Angaben vom Beginn des Bezugs (danach können sie sich schon geändert haben).
struct ShotInfo {
  char profile[ProfileSlot::kNameLen] = {};
  char machine[24] = {};        ///< Modell bzw. Name der Maschine ("" = keine)
  float coffeeTemp = NAN;       ///< Kaffeekessel beim Start
  float coffeeTarget = NAN;
  bool fromMachine = false;     ///< Zeit kam von der Maschine (sonst Mikrofon/Vibration)
  filter::Kind kind = filter::Kind::Espresso;  ///< bei Filter ist das Gewicht das aufgegossene Wasser
};

/// Zeitpunkt wie in Entry::stamp. out[0] = 0 ohne gültige Uhrzeit.
void formatStamp(time_t epoch, char* out, size_t size);

/// Karte einhängen (falls eine steckt).
void begin();
/// Was poll() festgestellt hat.
enum class CardEvent : uint8_t { None, Inserted, Removed, Unreadable };
/**
 * Regelmäßig aufrufen: hängt eine eingesteckte Karte ein und eine herausgezogene aus.
 * Fragt höchstens alle 1,5 s nach und dauert ohne Änderung unter 1 ms.
 */
CardEvent poll();
/// Karte erneut prüfen (einhängen bzw. Wechsel erkennen). @return Karte bereit
bool check();
/// Karte eingehängt?
bool available();
/// Belegter und gesamter Platz in MB (0, wenn keine Karte).
uint32_t usedMb();
uint32_t totalMb();
/// Ändert sich mit jedem gespeicherten Bezug und jeder neu eingehängten Karte (dann Listen neu lesen).
uint32_t revision();
/// Seit dem Start gespeicherte Bezüge.
uint32_t savedCount();
/// Pfad der zuletzt geschriebenen Kurve ("" = noch keine).
const char* lastFile();

/**
 * Speichert einen Bezug (prüft vorher die Karte).
 * @return false ohne Karte oder bei Schreibfehler
 */
bool save(const ShotRecord& rec, const ShotInfo& info, const Point* pts, size_t n);

/// Ein gespeicherter Bezug (Zeile aus bezuege.csv). Unbekannte Zahlen: NAN.
struct Entry {
  char stamp[20] = {};          ///< "JJJJ-MM-TT hh:mm:ss" ("" = ohne Uhrzeit)
  float durationS = NAN;
  float doseG = NAN;
  float yieldG = NAN;           ///< bei filter das aufgegossene Wasser
  float ratio = NAN;
  float grindS = NAN;           ///< gemessene Mahldauer
  float coffeeTemp = NAN;
  float coffeeTarget = NAN;
  char profile[ProfileSlot::kNameLen] = {};
  char machine[24] = {};
  bool fromMachine = false;
  filter::Kind kind = filter::Kind::Espresso;
  char curve[64] = {};          ///< Kurvendatei relativ zu /coffeetimer ("kurven/…csv")
};

/// Anzahl der gespeicherten Bezüge (0 ohne Karte).
size_t count();
/**
 * Liest gespeicherte Bezüge, der neueste zuerst.
 * @param first Index ab dem neuesten (0 = neuester)
 * @return Anzahl gelesener Einträge
 */
size_t list(size_t first, Entry* out, size_t max);
/**
 * Löscht einen Bezug: seine Zeile in bezuege.csv und die Kurvendatei.
 * @param curve wie Entry::curve
 * @param stamp erhält den Zeitpunkt des gelöschten Bezugs (wie Entry::stamp)
 * @return false, wenn es ihn nicht gibt oder das Schreiben fehlschlägt (dann bleibt alles, wie es war)
 */
bool remove(const char* curve, char* stamp, size_t stampSize);
/**
 * Liest eine Brühkurve (Name relativ zu /coffeetimer, wie Entry::curve).
 * Längere Kurven werden ausgedünnt. @return Anzahl Punkte (0 = nicht lesbar)
 */
size_t readCurve(const char* name, Point* pts, size_t max);
/**
 * Öffnet eine Datei unter /coffeetimer zum Lesen: "bezuege.csv" oder
 * "kurven/….csv" (andere Pfade werden abgelehnt). Ungültig, wenn nicht möglich.
 */
fs::File openFile(const char* name);

}  // namespace shotlog
