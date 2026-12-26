// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file fw_manifest.h
 * @brief Angaben zu einer veröffentlichten Firmware: Versionsvergleich und signierter Text.
 *
 * Ohne Hardwarezugriff, damit es sich am PC testen lässt. tools/release.py bildet denselben Text.
 */
#pragma once

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace fwupdate {

struct Manifest {
  char board[12] = {};
  char version[12] = {};
  char sha256[65] = {};  ///< Hex, Kleinbuchstaben
  uint32_t size = 0;     ///< Bytes
};

/// "2.3" oder "2.3.1" (je höchstens drei Ziffern) zerlegen. @return false bei allem anderen
inline bool parseVersion(const char* s, uint16_t (&out)[3]) {
  out[0] = out[1] = out[2] = 0;
  int part = 0, digits = 0;
  for (; *s; ++s) {
    if (isdigit(static_cast<unsigned char>(*s))) {
      if (++digits > 3) return false;
      out[part] = out[part] * 10 + (*s - '0');
    } else if (*s == '.' && digits && part < 2) {
      ++part;
      digits = 0;
    } else {
      return false;
    }
  }
  return digits && part >= 1;
}

/// Ist Version a neuer als b? Ungültige Angaben sind nie neuer.
inline bool newer(const char* a, const char* b) {
  uint16_t x[3], y[3];
  if (!parseVersion(a, x) || !parseVersion(b, y)) return false;
  for (int i = 0; i < 3; ++i) {
    if (x[i] != y[i]) return x[i] > y[i];
  }
  return false;
}

/// Plausibel und für dieses Gerät? maxSize = Größe des App-Slots.
inline bool plausible(const Manifest& m, const char* board, uint32_t maxSize) {
  uint16_t v[3];
  if (strcmp(m.board, board) != 0 || !parseVersion(m.version, v) || !m.size || m.size > maxSize) return false;
  if (strlen(m.sha256) != 64) return false;
  for (const char* p = m.sha256; *p; ++p) {
    if (!isdigit(static_cast<unsigned char>(*p)) && (*p < 'a' || *p > 'f')) return false;
  }
  return true;
}

/// Text, über den die Signatur geht. @return Länge
inline size_t signedText(const Manifest& m, char* out, size_t n) {
  const int len = snprintf(out, n, "coffeetimer-firmware\n%s\n%s\n%lu\n%s\n", m.board, m.version, (unsigned long)m.size, m.sha256);
  return len > 0 && static_cast<size_t>(len) < n ? len : 0;
}

}  // namespace fwupdate
