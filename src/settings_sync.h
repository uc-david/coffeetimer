// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file settings_sync.h
 * @brief Einstellungen von Waage, Maschine und Gerät auf Open Coffee Lab sichern und nach dem Löschen zurückholen.
 *
 * Es gilt immer, was am Gerät eingestellt ist: Jede Änderung wird gesichert. Nur ein Gerät, das noch nie abgeglichen
 * hat, holt sich vorher den gesicherten Stand, und auch dann nur für das, was hier noch auf Werkseinstellung steht.
 * WLAN, La-Marzocco-Konto und Token sind absichtlich nicht dabei. Die Vibration gehört zur Maschine (sound_sync.h).
 * Reine Logik ohne Hardware, Test in test/settings_sync.cpp.
 */
#pragma once

#include <stdint.h>
#include <string.h>

#include <initializer_list>

namespace cfgsync {

constexpr size_t kAddrLen = 18, kNameLen = 24;  ///< wie in scale.h und machine.h

/// Gekoppeltes Bluetooth-Gerät. Leere Adresse = keins.
struct Bound {
  char addr[kAddrLen] = "";
  char name[kNameLen] = "";
};

struct Settings {
  bool scaleOn = false, autoTare = false, scaleTimer = false, grindTare = false;
  Bound scale;
  bool machineOn = false, machineShot = false;
  Bound machine;
  uint8_t lang = 0, screenOffMin = 0, micGain = 0;
};

/// "aa:bb:cc:dd:ee:ff"
inline bool validAddr(const char* a) {
  if (strlen(a) != kAddrLen - 1) return false;
  for (size_t i = 0; i < kAddrLen - 1; ++i) {
    const char c = a[i];
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (i % 3 == 2 ? c != ':' : !hex) return false;
  }
  return true;
}

/// Name aus dem Bluetooth-Funk, nur zur Anzeige. Was kein druckbares ASCII ist, wird "?": Ein abgeschnittenes UTF-8-Zeichen wäre ungültiges JSON.
inline Bound bound(const char* addr, const char* name) {
  Bound b;
  if (!validAddr(addr)) return b;
  memcpy(b.addr, addr, kAddrLen);
  for (size_t i = 0; i < kNameLen - 1 && name[i]; ++i) b.name[i] = name[i] >= ' ' && name[i] <= '~' ? name[i] : '?';
  return b;
}

/// Prüfsumme der Einstellungen zu einem Geräteschlüssel. Nie 0 oder 1, siehe kNever und kLoaded.
inline uint32_t hashOf(const Settings& s, const char* key) {
  uint32_t h = 2166136261u;
  const auto byte = [&](uint8_t b) { h = (h ^ b) * 16777619u; };
  const auto text = [&](const char* t) {
    for (; *t; ++t) byte(static_cast<uint8_t>(*t));
    byte(0);
  };
  for (const bool b : {s.scaleOn, s.autoTare, s.scaleTimer, s.grindTare, s.machineOn, s.machineShot}) byte(b);
  for (const uint8_t v : {s.lang, s.screenOffMin, s.micGain}) byte(v);
  for (const Bound* b : {&s.scale, &s.machine}) {
    text(b->addr);
    text(b->name);
  }
  text(key);
  return h > 1 ? h : h + 2;
}

/// Gesichertes übernehmen, wo das Gerät noch auf Werkseinstellung steht.
inline Settings merge(const Settings& device, const Settings& saved, const Settings& factory) {
  Settings out = device;
  const auto take = [](auto& to, const auto& from, const auto& initial) {
    if (to == initial) to = from;
  };
  take(out.scaleOn, saved.scaleOn, factory.scaleOn);
  take(out.autoTare, saved.autoTare, factory.autoTare);
  take(out.scaleTimer, saved.scaleTimer, factory.scaleTimer);
  take(out.grindTare, saved.grindTare, factory.grindTare);
  take(out.machineOn, saved.machineOn, factory.machineOn);
  take(out.machineShot, saved.machineShot, factory.machineShot);
  take(out.lang, saved.lang, factory.lang);
  take(out.screenOffMin, saved.screenOffMin, factory.screenOffMin);
  take(out.micGain, saved.micGain, factory.micGain);
  if (!out.scale.addr[0]) out.scale = saved.scale;
  if (!out.machine.addr[0]) out.machine = saved.machine;
  return out;
}

constexpr uint32_t kNever = 0;   ///< noch nie abgeglichen: neu oder gelöscht
constexpr uint32_t kLoaded = 1;  ///< Gesichertes geholt (oder es gab nichts), aber noch nichts gesendet

enum class Do : uint8_t { Nothing, Load, Send };

/**
 * @param synced  Prüfsumme des zuletzt gesicherten Stands (übersteht den Neustart), kNever oder kLoaded
 * @param now     Prüfsumme jetzt  @param refused Prüfsumme, die der Server nicht annimmt
 */
inline Do decide(uint32_t synced, uint32_t now, uint32_t refused) {
  if (synced == kNever) return Do::Load;
  return now == synced || now == refused ? Do::Nothing : Do::Send;
}

}  // namespace cfgsync
