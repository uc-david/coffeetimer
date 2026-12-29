// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file fw_update.h
 * @brief Online-Update: neue Firmware von GitHub laden, prüfen und installieren.
 *
 * Einmal am Tag fragt das Gerät nach der neuesten Version. Installiert wird nur, was der
 * Benutzer am Display, auf der Webseite oder auf opencoffeelab.com freigibt.
 *
 * Jede Firmware ist signiert (tools/release.py, öffentlicher Schlüssel in update_key.h). Ohne
 * gültige Signatur wird nichts geladen, auch wenn GitHub oder brewdb falsche Daten liefern.
 * Startet die neue Version nicht, kehrt der Bootloader zur bisherigen zurück.
 */
#pragma once

#include <Arduino.h>

namespace fwupdate {

/// Ergebnis des letzten Updates melden (nach settings::begin()).
void begin();
/// Zyklisch aus loop(). Blockiert während der Installation und zeigt den Fortschritt am Display.
void loop();

/// Bei GitHub nachfragen. @return false ohne WLAN oder Uhrzeit
bool check();
/// Gefundene Version installieren. @return nullptr oder der Grund, warum es gerade nicht geht
const char* install();

/// Gibt es eine neuere Version als die laufende?
bool available();
/// Neueste geprüfte Version ("" = noch keine bekannt).
String latest();
/// Was sie Neues bringt (deutsch oder englisch, evtl. leer).
String notes();
/// Lesbarer Zustand für Display und Webseite.
String stateText();
/// Wird gerade nachgefragt oder installiert?
bool busy();
/// Belegt das Update gerade Netz und Speicher? Dann keine weiteren TLS-Verbindungen öffnen.
bool active();

/// Auf brewdb freigegeben: true, sobald genau diese Version geprüft ist und das Gerät nichts zu
/// tun hat. Fragt sonst bei GitHub nach. Darf aus jedem Task kommen.
bool readyFor(const char* version);
/// Installation der freigegebenen Version starten (nach readyFor(), aus jedem Task).
void installApproved();

}  // namespace fwupdate
