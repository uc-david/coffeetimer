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

namespace blebus {

/// Startet NimBLE beim ersten Aufruf (threadsicher, danach ohne Wirkung).
void init();

/// RAII-Sperre für Suche und Verbindungsaufbau.
class Guard {
 public:
  Guard();
  ~Guard();
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;
};

}  // namespace blebus
