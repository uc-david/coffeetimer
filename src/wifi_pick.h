// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file wifi_pick.h
 * @brief Reihenfolge, in der gespeicherte WLANs versucht werden. Reine Logik ohne Hardware, am PC testbar.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace wifipick {

/**
 * Gefundene Netze zuerst, danach die nicht gefundenen (versteckt oder übersehen), beide in gespeicherter
 * Reihenfolge: Das zuletzt gewählte steht vorn und gewinnt.
 * @param seen  bei der Suche gefunden, je gespeichertem Netz
 * @param out   erhält die Positionen
 */
inline void order(const bool* seen, size_t n, uint8_t* out) {
  size_t k = 0;
  for (const bool want : {true, false}) {
    for (size_t i = 0; i < n; ++i) {
      if (seen[i] == want) out[k++] = static_cast<uint8_t>(i);
    }
  }
}

}  // namespace wifipick
