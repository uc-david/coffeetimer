// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file ui.h
 * @brief Bedienoberfläche am Display (Touch).
 *
 * Zwei Umsetzungen mit dieser Schnittstelle: ui.cpp für den CoreS3 (320x240,
 * unten beschrieben) und ui_tab5.cpp für den Tab5 (1280x720, -DCOFFEE_TAB5).
 * Die gemeinsame Logik (Menüeinträge, Energiesparen) steckt in ui_model.
 *
 * Screens am CoreS3:
 *  - Main:  großer Timer, Status, Live-Messwerte, Buttons TEACH/RESET/INFO
 *  - TeachSelect: Auswahl "Pumpe" oder "Störgeräusch" (z. B. Mühle) einlernen
 *  - Teach: Anleitung, Fortschritt, Mikrofonpegel; danach Ergebnis mit Begründung
 *           und Buttons SPEICHERN/WIEDERHOLEN/VERWERFEN
 *  - Info:  Netzwerk, Profil, Einstellungen; Empfindlichkeit per +/- anpassbar
 *
 * Gezeichnet wird in einen Sprite im PSRAM und dann komplett übertragen –
 * dadurch flackerfrei.
 */
#pragma once

#include <stdint.h>

namespace ui {

/// Initialisiert Display und Zeichenpuffer.
void begin();

/// Zyklisch aus loop() aufrufen (nach M5.update()): Touch auswerten, neu zeichnen.
void loop();

/**
 * Zeigt den Fortschritt eines Firmware-Updates sofort an (blockierende
 * Update-Routinen rufen loop() währenddessen nicht auf).
 * @param percent  0..100, negativ = Fehler
 * @param title    Überschrift
 */
void showUpdateProgress(int percent, const char* title);

/// Energiesparen: Display nach so vielen Minuten ohne Aktivität dimmen (0 = nie).
uint8_t screenOffMin();
/// Setzt die Zeit (wird auf die nächste wählbare Stufe gerundet), speichert sie und weckt das Display.
void setScreenOffMin(uint8_t minutes);

}  // namespace ui
