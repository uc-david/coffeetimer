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

enum class Todo : uint8_t {
  None,
  Take,    ///< Setup id bei den Aufnahmen von slot speichern (bisher kannte es nur brewdb)
  Drop,    ///< Setup gibt es nicht mehr: Aufnahmen von slot behalten, Zuordnung lösen
  Follow,  ///< auf brewdb wurde dem Gerät ein anderes Setup gegeben: dorthin wechseln
  Repair,  ///< brewdb sagen, dass slot weiterhin zu Setup id gehört
};
struct Step {
  Todo todo = Todo::None;
  int slot = -1;
  uint32_t id = 0;
};

/**
 * Zuordnung am Gerät mit der auf brewdb abgleichen, ein Schritt je Aufruf. Die Aufnahmen gehören fest zu
 * ihrem Setup, deshalb zählt das Gerät. Nur der aktive Platz folgt einer Änderung auf brewdb.
 * @param server Setup je Platz laut brewdb  @param exists(id) gibt es das Setup noch?
 */
template <typename Exists>
Step reconcile(const Slot* s, const uint32_t* server, size_t n, size_t active, Exists exists) {
  for (size_t i = 0; i < n; ++i) {
    if (s[i].setupId && !exists(s[i].setupId)) return {Todo::Drop, static_cast<int>(i), 0};
  }
  for (size_t i = 0; i < n; ++i) {
    if (s[i].setupId || !server[i] || !exists(server[i])) continue;
    // Einen leeren Platz füllt brewdb mit der letzten Einstellung vor: nur, wenn das Setup nicht schon woanders liegt
    bool elsewhere = false;
    for (size_t k = 0; k < n; ++k) elsewhere |= s[k].setupId == server[i];
    if (s[i].stored || (i == active && !elsewhere)) return {Todo::Take, static_cast<int>(i), server[i]};
  }
  // Zuerst die anderen Plätze, sonst würde das Gerät nach einem Wechsel einer veralteten Zuordnung folgen
  for (size_t i = 0; i < n; ++i) {
    if (i != active && s[i].setupId && server[i] != s[i].setupId) return {Todo::Repair, static_cast<int>(i), s[i].setupId};
  }
  if (active < n && s[active].setupId && server[active] && exists(server[active]) && server[active] != s[active].setupId) {
    // Kein Platz mehr frei: Dann bleibt das Gerät, wie es ist
    if (pick(s, n, active, server[active]).slot >= 0) return {Todo::Follow, static_cast<int>(active), server[active]};
    return {Todo::Repair, static_cast<int>(active), s[active].setupId};
  }
  if (active < n && s[active].setupId && server[active] != s[active].setupId) return {Todo::Repair, static_cast<int>(active), s[active].setupId};
  return {};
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
