// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file ui_model.h
 * @brief Gemeinsame Logik der Display-Oberflächen (CoreS3 und Tab5).
 *
 * Beide Geräte zeichnen unterschiedlich (ui.cpp: 320x240, ui_tab5.cpp: 1280x720),
 * teilen sich aber:
 *  - den Zustands-Schnappschuss, der je Bild einmal geholt wird
 *  - das Energiesparen (dimmen, abschalten, wecken)
 *  - die Einträge des Einstellungsmenüs: Bezeichnung, Wert, Ändern (-/+), Aktion
 */
#pragma once

#include <Arduino.h>

#include "app.h"

namespace uimodel {

/// Zustand für die aktuelle Anzeige (je Bild aktualisiert).
extern StatusSnapshot snap;

// ---------------------------------------------------------------------------
// Energiesparen
// ---------------------------------------------------------------------------
enum class Power { Awake, Dim, Off };

/// Aktueller Zustand des Displays.
Power power();
/// Lädt die Einstellung (in ui::begin() aufrufen).
void beginPower();
/// Aktivität (Touch o. ä.): Display hell schalten, Zähler neu starten.
void wake();
/// Nach snap-Aktualisierung aufrufen: Aktivität erkennen, ggf. dimmen/abschalten.
void updatePower();

// ---------------------------------------------------------------------------
// Einstellungsmenü
// ---------------------------------------------------------------------------

/// Einträge des Einstellungsmenüs.
enum class SetItem {
  Profile, Source, VibThreshold, Level, OnDelay, OffDelay, MinShot, MicGain, Scale, ScaleSearch, ScaleChoose,
  ScaleBound, ScaleAutoTare, ScaleTimer, ScaleGrindTare, ScalePortafilter, Machine, MachineShot, MachinePower,
  MachineSteam, MachineCoffee, MachineSteamLevel, MachineStandby, MachineStandbyMin, MachineStandbyAfterBrew,
  MachineBackflush, MachineToken, MachineSearch, MachineChoose, MachineBound, MachineForget, Grinder, Noise, Language, ScreenOff, ClearHistory, Firmware, ResetProfile
};

/// Gruppen (Tab5: Reiter links im Menü).
enum class SetGroup { Detection, Scale, Machine, Learned, Device, All };

constexpr int kMaxSetItems = 40;

/// Sichtbare Einträge (abhängig von Sensor, Waage, Maschine, gelernten Geräuschen).
/// @param group  nur Einträge dieser Gruppe; All = alle in fester Reihenfolge
int buildItems(SetItem* out, SetGroup group = SetGroup::All);

/// Gruppe eines Eintrags.
SetGroup itemGroup(SetItem it);
/// Bezeichnung einer Gruppe.
const char* groupLabel(SetGroup g);

/// Kurze Bezeichnung (CoreS3, schmale Zeilen).
const char* itemLabel(SetItem it);
/// Ausführliche Bezeichnung (Tab5).
const char* itemLabelLong(SetItem it);
/// Einzeilige Erklärung (Tab5, unter der Bezeichnung).
const char* itemHint(SetItem it);
/// Aktueller Wert als Text.
String itemValue(SetItem it);

/// Mit -/+ änderbarer Wert?
bool hasValue(SetItem it);
/// Ein/Aus-Schalter? Dann liefert toggleState() den Zustand (-1 = unbekannt).
bool isToggle(SetItem it);
int toggleState(SetItem it);
/// Hat eine Aktion (Löschen, Suchen, Koppeln …)?
bool hasAction(SetItem it);
/// Aktion ohne Sicherheitsabfrage?
bool isHarmless(SetItem it);
/// Beschriftung der Aktion (ohne Sicherheitsabfrage).
const char* actionLabel(SetItem it);

/// Wert um eine Stufe ändern (dir = -1 / +1; Schalter: -1 = aus, +1 = an).
void adjustItem(SetItem it, int dir);
/// Aktion mit Sicherheitsabfrage: erstes Tippen fragt nach, zweites (binnen 3 s) führt aus.
void pressAction(SetItem it);
/// Wartet der Eintrag gerade auf die Bestätigung?
bool confirming(SetItem it);
/// Sicherheitsabfrage abbrechen (z. B. bei Wechsel der Auswahl).
void clearConfirm();

/// Empfindlichkeit ändern: niedrigere Pegel-Schwelle = empfindlicher.
void changeSensitivity(float delta);

// ---------------------------------------------------------------------------
// Formatierung
// ---------------------------------------------------------------------------
/// Sekunden mit einer Nachkommastelle, z. B. "27.4".
String formatSeconds(uint32_t ms);
/// "3:05"; up = angebrochene Sekunden zählen voll (Restzeit).
String formatClock(uint32_t ms, bool up = false);

// --- geführtes Brühen (Filterkaffee, AeroPress) -----------------------------
const char* kindName(filter::Kind k);
const char* soundName(uint8_t level);
/// Was jetzt zu tun ist, z. B. "Gießen bis 120 g".
String guideText(const StatusSnapshot& snap = uimodel::snap);
/// Beschriftung der Aktionstaste (StatusSnapshot::filterButton).
const char* guideButton(const StatusSnapshot& snap = uimodel::snap);
/// Steht gleich ein Wechsel an (letzte 5 s einer Wartezeit)?
bool guideSoon();
/// Gießgeschwindigkeit gegenüber dem Ziel im Rezept; None: es fließt nichts oder es gibt kein Ziel.
filter::Pace guidePace(const StatusSnapshot& snap = uimodel::snap);
const char* paceText(filter::Pace p);
/// Temperatur mit einer Nachkommastelle, "–" wenn unbekannt.
String formatTemp(float t);

}  // namespace uimodel
