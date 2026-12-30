// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file scale.h
 * @brief Optionale Anbindung einer Bluetooth-Kaffeewaage (BLE).
 *
 * Unterstützte Waagen (Protokolle aus Open-Source-Projekten wie Beanconqueror,
 * AcaiaArduinoBLE und der offiziellen Decent-API):
 *  - Felicita Arc / Incline / Parallel  (Service 0xFFE0, ASCII-Protokoll)
 *  - Acaia Lunar, Pearl, Pyxis, Cinco, Orion … (alte und neue Firmware)
 *  - Bookoo Themis Mini / Ultra           (0xFF11 / 0xFF12)
 *  - Decent Scale / Half Decent Scale     (0xFFF4 / 0x36F5)
 * Gefunden wird jede Waage, deren Name passt; das Protokoll wird nach dem
 * Verbinden an den vorhandenen Characteristics erkannt.
 *
 * Ablauf: Ein eigener Task sucht die Waage, verbindet sich, abonniert die
 * Gewichtsdaten und verbindet sich bei Abbruch automatisch neu. Befehle aus
 * anderen Tasks (Tara usw.) werden nur vorgemerkt und vom Waagen-Task
 * gesendet – alle Funktionen hier sind threadsicher.
 *
 * Dosier-Tara: Beim Mahlen wird die (leere) Waage tariert und das Gewicht des
 * Siebträgers abgezogen – die Anzeige startet bei z. B. -520 g und zeigt nach
 * dem Auflegen des gefüllten Siebträgers direkt das Kaffeemehl.
 *
 * Ist die Erweiterung (und die Maschinen-Anbindung) ausgeschaltet, wird
 * Bluetooth gar nicht gestartet (spart Speicher).
 */
#pragma once

#include <Arduino.h>

#include <vector>

#include "late_dose.h"

namespace scale {

constexpr size_t kAddrLen = 18;  ///< "aa:bb:cc:dd:ee:ff" + '\0'
constexpr size_t kNameLen = 24;

/// Einstellungen der Waagen-Erweiterung (im NVS gespeichert).
struct Config {
  bool enabled = false;      ///< Erweiterung aktiv (Bluetooth an)
  bool autoTare = true;      ///< beim Pumpenstart automatisch tarieren
  bool syncTimer = false;    ///< Timer der Waage mit der Pumpe starten/stoppen
  bool grindTare = false;    ///< beim Mahlen auf -Siebträgergewicht tarieren
  float portafilterG = 0.0f; ///< Gewicht des leeren Siebträgers in g
  /// Gekoppelte Waage: nur mit dieser Adresse verbinden. Leer = erste passende Waage.
  char boundAddr[kAddrLen] = "";
  char boundName[kNameLen] = "";  ///< Name der gekoppelten Waage (nur zur Anzeige)
};

/// Bei der Suche gefundene Waage.
struct Found {
  char name[kNameLen] = "";
  char addr[kAddrLen] = "";
  int rssi = 0;  ///< Signalstärke in dBm (näher an 0 = näher dran); 0 = gerade verbunden
};

enum class State : uint8_t { Off, Scanning, Connecting, Connected };

/// Lädt die Einstellungen und startet den Waagen-Task.
void begin();

Config config();
/// Übernimmt und speichert neue Einstellungen.
void setConfig(const Config& c);

const char* stateText();   ///< Klartext für Anzeige
bool connected();

/// Aktuelles Gewicht in g (inkl. Dosier-Versatz); NAN, wenn keine (aktuellen) Daten vorliegen.
float weight();
/// Gewicht ist seit ~1 s ruhig (z. B. Siebträger abgelegt).
bool stable();
constexpr float kMaxFlowGs = 20.0f;      ///< mehr fließt bei Espresso nie – darüber war es ein Sprung
constexpr float kMaxPourFlowGs = 60.0f;  ///< dasselbe beim Aufgießen von Hand
/// Durchfluss in g/s (über ~1 s gemittelt); 0 ohne Daten und bei Sprüngen über maxGs.
float flowRate(float maxGs = kMaxFlowGs);
/// Ein Messwert der Waage: Empfangszeit (millis) und Gewicht inkl. Dosier-Versatz.
struct WeightSample {
  uint32_t ms;
  float g;
};
/**
 * Kopiert die zuletzt empfangenen Messwerte (die letzten ~6 s), die nach afterMs
 * eingetroffen sind – älteste zuerst. Für eine lückenlose Brühkurve.
 * @return Anzahl der kopierten Werte (höchstens max)
 */
size_t samplesSince(uint32_t afterMs, WeightSample* out, size_t max);
/// Akku der Waage in Prozent, -1 = unbekannt.
int battery();
/// Name bzw. Bluetooth-Adresse der verbundenen Waage.
String deviceName();
String deviceAddress();

// Suche und Kopplung
/// Startet eine Suche nach Waagen (~5 s, läuft im Waagen-Task).
void startSearch();
/// true, solange gesucht wird.
bool searching();
/// Zuletzt gefundene Waagen (stärkstes Signal zuerst).
std::vector<Found> found();
/// Koppelt an eine Waage: Danach wird nur noch mit dieser Adresse verbunden.
void bind(const char* addr, const char* name);
/// Kopplung lösen: wieder mit der ersten passenden Waage verbinden.
void unbind();
/// Erkanntes Protokoll der verbundenen Waage ("Acaia", "Bookoo" …), leer = keine.
const char* model();

// Befehle (werden vom Waagen-Task gesendet)
/// Tariert auf 0 (beendet die Dosier-Tara).
void tare();
/// Tara zum Bezugsstart: wird nur in den ersten 2 s geprüft/wiederholt (danach läuft Kaffee).
void tareForShot();
/// Taste "Siebträger tarieren" wartet noch auf ruhiges Gewicht.
bool pfTarePending();
/// Eine Dosier-Tara ist angefordert, aber von der Waage noch nicht ausgeführt.
bool tarePending();
/// Tariert und zieht das Siebträgergewicht ab (Anzeige startet negativ).
void tareForDose();
/**
 * Mühlenstart: tariert passend zu dem, was auf der Waage liegt, sobald das Gewicht ruhig ist (höchstens 3 s).
 * Leerer Siebträger -> auf 0, sonst auf -Siebträger. Wurde eben mit Siebträger tariert, bleibt diese Tara.
 */
void tareForGrinder();
/// Tariert mit aufgelegtem leerem Siebträger auf 0 und startet die Dosier-Anzeige
/// (danach steht dort direkt das Kaffeemehl).
void tareWithPortafilter();
/// Leerer Siebträger liegt (laut gespeichertem Gewicht ±tol) auf der Waage – im Dosier-Modus:
/// die Anzeige zeigt den Siebträger statt Kaffeemehl (Tara ging schief).
bool portafilterOnScale(float tolG = 5.0f);
/**
 * Gewicht des gerade aufgelegten leeren Siebträgers dauerhaft übernehmen
 * (wenn portafilterOnScale(tolG) gilt und das Gewicht ruhig ist). Vor der Tara aufrufen.
 * @return übernommenes Gewicht in g oder NAN
 */
float storePortafilterOnScale(float tolG);
/// Siebträgergewicht dauerhaft speichern (nur bei Änderung).
void savePortafilter(float g);
/// Anderer Siebträger (Gewicht aus dem Brühprofil): Dosier-Tara und nachträgliche Dosis rechnen sofort damit.
void setPortafilter(float g);
/// Zählt, wie oft der leere Siebträger gewogen wurde, auch wenn dasselbe herauskam.
uint32_t portafilterWeighed();
/**
 * Wie tareWithPortafilter(), aber erst tarieren, wenn das Gewicht ruhig ist
 * (höchstens 3 s): dann wird auch das Siebträgergewicht gemessen – abholen mit
 * takeLearnedPortafilter() und speichern.
 */
void tareWithPortafilterWhenStable();
/// Beim Warten gemessenes Siebträgergewicht (einmalig). @return false = keins
bool takeLearnedPortafilter(float& g);
/// Hinweise der Waage für Display/Webseite: Zähler (ändert sich bei jedem neuen) und Text.
uint32_t noticeSeq();
String notice();
/// Eigenen Hinweis setzen (z. B. "Siebträger gespeichert").
void notify(const char* text);
/// Beendet die Dosier-Tara ohne zu tarieren.
void clearDoseOffset();
/// true, solange die Dosier-Tara aktiv ist.
bool doseMode();
/// Voller Siebträger, der zuletzt gewogen wurde (seit der letzten Tara). doseG = NAN: keiner.
latedose::Weighed filledPortafilter();
/// Zählt jede angeforderte Tara (tare/tareForDose) – zum Erkennen, dass das
/// Gewicht seit einem Zeitpunkt auf 0 gesetzt wurde.
uint32_t tareCount();
/// Übernimmt das aktuelle Gewicht als Siebträgergewicht. false = keine plausiblen Daten.
bool learnPortafilter();

void timerStart();
void timerStop();
void timerReset();

/// Diagnose: empfangene / ungültige Pakete und letztes Rohpaket (hex).
void diagnostics(String& out);

}  // namespace scale
