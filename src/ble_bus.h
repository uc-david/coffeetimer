// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file ble_bus.h
 * @brief Gemeinsamer Bluetooth-Stack (NimBLE) für Waage und Kaffeemaschine.
 *
 * Waage und Maschine haben je einen eigenen Task und eine eigene Verbindung.
 * NimBLE kann aber nicht gleichzeitig suchen und eine Verbindung aufbauen –
 * Suche und Verbindungsaufbau laufen daher nur unter der gemeinsamen Sperre.
 */
#pragma once

#include <NimBLEDevice.h>

#include <vector>

namespace blebus {

// Hilfen für die Unterschiede zur früher genutzten NimBLE-Arduino-1.4-API
// (Suche und Diensteliste); Waage und Maschine rufen nur diese auf.
// ---------------------------------------------------------------------------
/// Sucht blockierend so viele Sekunden und liefert die Ergebnisse. Nur unter Guard aufrufen.
/// @param stopAt  Adresse, bei der die Suche sofort endet ("" = immer die volle Zeit)
NimBLEScanResults scan(NimBLEScan* s, uint32_t seconds, const char* stopAt = "");
/// Gerät Nummer i der Suchergebnisse (mit auto&& binden).
inline const NimBLEAdvertisedDevice& device(const NimBLEScanResults& r, int i) { return *r.getDevice(i); }
/// Dienste der Verbindung (refresh = neu vom Gerät lesen).
inline const std::vector<NimBLERemoteService*>* services(NimBLEClient* c, bool refresh) {
  return &c->getServices(refresh);
}

/// Startet NimBLE beim ersten Aufruf (threadsicher, danach ohne Wirkung).
/// @return false, wenn Bluetooth nicht gestartet werden konnte (später erneut versuchen)
bool init();

/// Bluetooth ist bis zum nächsten Neustart aus, weil der letzte Start abgestürzt ist.
bool blockedAfterCrash();

/// RAII-Sperre für Suche und Verbindungsaufbau.
class Guard {
 public:
  Guard();
  ~Guard();
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;
};

}  // namespace blebus
