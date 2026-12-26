// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file slot_pick.h
 * @brief Welcher Profil-Platz gehört zu einem Setup von brewdb? Reine Logik ohne Hardware, am PC testbar.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace slotpick {

struct Slot {
  uint32_t setupId = 0;    ///< Setup auf brewdb, 0 = keins
  bool stored = false;     ///< am Gerät belegt
  uint8_t recordings = 0;  ///< Aufnahmen der Pumpe
};

struct Pick {
  int slot = -1;           ///< -1 = alle Plätze belegt
  bool assign = false;     ///< Setup muss dem Platz erst zugeordnet werden
};

/**
 * Ein Platz mit diesem Setup gewinnt, zuerst der aktive, dann der mit den meisten Aufnahmen.
 * Sonst bekommt es der aktive Platz, falls er noch kein Setup hat, oder ein freier.
 */
inline Pick pick(const Slot* s, size_t n, size_t active, uint32_t setupId) {
  if (active < n && s[active].setupId == setupId) return {static_cast<int>(active), false};
  int best = -1;
  const auto rank = [&](size_t i) { return (s[i].stored ? 256 : 0) + s[i].recordings; };
  for (size_t i = 0; i < n; ++i) {
    if (s[i].setupId == setupId && (best < 0 || rank(i) > rank(best))) best = static_cast<int>(i);
  }
  if (best >= 0) return {best, false};
  if (active < n && !s[active].setupId) return {static_cast<int>(active), true};
  for (size_t i = 0; i < n; ++i) {
    if (i == active || s[i].stored) continue;
    if (best < 0 || (s[best].setupId && !s[i].setupId)) best = static_cast<int>(i);
  }
  return {best, best >= 0};
}

/// Name auf size Bytes (mit Nullbyte) kürzen, ohne ein UTF-8-Zeichen zu zerschneiden.
inline void copyName(char* out, size_t size, const char* name) {
  size_t len = strlen(name);
  if (len >= size) {
    len = size - 1;
    while (len && (static_cast<unsigned char>(name[len]) & 0xC0) == 0x80) --len;
  }
  while (len && name[len - 1] == ' ') --len;  // cmdRenameSlot() entfernt Leerzeichen am Ende
  memcpy(out, name, len);
  out[len] = '\0';
}

}  // namespace slotpick
