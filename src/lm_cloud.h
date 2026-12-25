// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file lm_cloud.h
 * @brief Holt den Bluetooth-Token der Maschine aus der La-Marzocco-Cloud.
 *
 * Der Token, mit dem sich der Coffee Timer per Bluetooth an der Maschine
 * anmeldet, wird von La Marzocco gelegentlich erneuert (z. B. nach einem
 * Firmware-Update oder wenn die App die Maschine neu einrichtet). Die Cloud
 * liefert den jeweils gültigen Token in der Geräteliste des Kontos
 * (Feld "bleAuthToken") – genau wie bei Home Assistant (pylamarzocco).
 *
 * Ablauf (nachimplementiert nach pylamarzocco, MIT-Lizenz):
 *  1. Einmalig: Schlüsselpaar (ECDSA P-256) und Installations-ID erzeugen, im
 *     NVS speichern und bei der Cloud registrieren (POST /auth/init).
 *  2. Anmelden mit E-Mail und Passwort (POST /auth/signin) -> Zugangs-Token.
 *  3. Geräteliste lesen (GET /things) -> bleAuthToken der Maschine.
 * Jede Anfrage ab Schritt 2 wird mit dem Schlüssel signiert.
 *
 * Braucht WLAN mit Internet und die richtige Uhrzeit (Signatur enthält einen
 * Zeitstempel). Blockiert einige Sekunden und braucht ca. 8 kB Stack.
 */
#pragma once

#include <Arduino.h>

namespace lmcloud {

enum class Result : uint8_t {
  Ok,        ///< Token gelesen
  BadLogin,  ///< E-Mail/Passwort falsch -> nicht automatisch wiederholen
  Error,     ///< sonstiger Fehler (Netz, Cloud, Maschine nicht im Konto …)
};

/**
 * Meldet sich an und liest den Bluetooth-Token der Maschine.
 *
 * @param bleName Bluetooth-Name der Maschine (z. B. "MICRA_MR012345"); daraus
 *                wird die Seriennummer abgeleitet. Leer: nur eindeutig, wenn
 *                das Konto genau eine Maschine mit Token hat.
 * @param token   gelesener Token
 * @param message Klartext für die Anzeige (Erfolg oder Fehlerursache)
 */
Result fetchBleToken(const char* user, const char* password, const char* bleName, String& token, String& message);

/**
 * Startet das Rückspül-Programm der Maschine (Cloud-Befehl
 * CoffeeMachineBackFlushStartCleaning, wie die La-Marzocco-App). Danach Hebel
 * betätigen – die Maschine taktet die Pumpe selbst. Geht nur über die Cloud
 * (nicht per Bluetooth), die Maschine muss also mit der Cloud verbunden sein.
 */
Result startBackflush(const char* user, const char* password, const char* bleName, String& message);

/// Speicher für verschlüsselte Verbindungen aus dem PSRAM nehmen (intern ist es
/// neben Bluetooth zu knapp). Vor jeder TLS-Verbindung aufrufen, mehrfach erlaubt.
void tlsInPsram();

}  // namespace lmcloud
