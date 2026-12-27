// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file net_manager.h
 * @brief WLAN-Verwaltung mit Access-Point-Fallback, mDNS und NTP.
 *
 * - Sind WLANs gespeichert, wird eine Verbindung versucht. Bei mehreren sucht das
 *   Gerät zuerst, welche da sind, und nimmt das zuletzt gewählte davon. Reißt die Verbindung ab
 *   (Gerät an einen anderen Ort getragen), sucht es von neuem.
 * - Gelingt das nicht (oder ist nichts konfiguriert), öffnet das Gerät einen
 *   eigenen Access-Point "CoffeeTimer-XXXX" (offen, IP 192.168.4.1). Über die
 *   Webseite können dort die WLAN-Daten eingetragen werden.
 * - Im Heimnetz ist das Gerät zusätzlich unter http://coffeetimer.local erreichbar.
 */
#pragma once

#include <Arduino.h>

#include <vector>

#include "settings.h"

namespace net {

/// Startet den Verbindungsaufbau (nicht blockierend).
void begin(const std::vector<WifiSettings>& networks);

/// Zyklisch aus loop() aufrufen: Zustandsüberwachung, AP-Fallback.
void loop();

/// true, wenn mit dem Heim-WLAN verbunden.
bool connected();

/// true, wenn der eigene Access-Point aktiv ist.
bool apActive();

/// Empfangsstärke des Heim-WLANs in dBm, alle paar Sekunden gemessen.
int rssi();

/// Aktuelle IP-Adresse (Heimnetz oder AP) als Text.
String ip();

/// Name des verbundenen WLANs bzw. des eigenen Access-Points.
String networkName();

/// In der Umgebung gefundenes WLAN.
struct ScanResult {
  String ssid;
  int rssi = 0;      ///< Signalstärke in dBm
  bool open = false; ///< ohne Passwort
};

/// Startet die Suche nach WLANs im Hintergrund (ca. 3–5 s).
void startScan();
/// true, solange die Suche läuft.
bool scanning();
/// Ergebnis der letzten Suche: je Name einmal, stärkstes Signal zuerst.
std::vector<ScanResult> scanResults();

/// Namen der gemerkten WLANs, das zuletzt gewählte zuerst.
std::vector<String> knownNetworks();
/// Gemerktes WLAN an die erste Stelle setzen; gilt ab dem nächsten Start. false = nicht gemerkt
bool preferNetwork(const String& ssid);
/// Vergisst ein WLAN (leer: alle). Eine bestehende Verbindung bleibt bis zum nächsten Start.
void forgetNetwork(const String& ssid);

}  // namespace net
