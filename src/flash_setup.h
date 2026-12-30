// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file flash_setup.h
 * @brief WLAN und Geräteschlüssel, die beim Flashen über opencoffeelab.com/flash mitkommen.
 *
 * Der Browser schreibt sie an den Anfang des zweiten App-Slots (nach dem Flashen per USB unbenutzt), beim ersten
 * Start übernimmt sie takeFlashSetup() in main.cpp und löscht sie dort. Gegenstück: static/flash/setup.js der Webseite.
 * Reine Logik ohne Hardware, Test in test/flash_setup.cpp.
 *
 * Aufbau: "CTSETUP1", Länge der Felder (uint16), CRC32 der Felder (uint32), dann je Feld Art, Länge (je 1 Byte) und Text.
 * Zahlen little-endian. Unbekannte Arten werden übersprungen.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace flashsetup {

constexpr char kMagic[] = "CTSETUP1";
constexpr size_t kMagicLen = sizeof(kMagic) - 1;
constexpr size_t kHeadLen = kMagicLen + 2 + 4;
constexpr size_t kMaxLen = 512;  ///< Kopf und Felder

enum Field : uint8_t { kSsid = 1, kPassword = 2, kKey = 3 };

struct Data {
  char ssid[33] = "";
  char password[65] = "";
  char key[68] = "";  ///< wie brewdb::Config::key
};

inline bool present(const uint8_t* p, size_t n) { return n >= kMagicLen && memcmp(p, kMagic, kMagicLen) == 0; }

inline uint32_t crc32(const uint8_t* p, size_t n) {
  uint32_t c = 0xFFFFFFFF;
  while (n--) {
    c ^= *p++;
    for (int k = 0; k < 8; ++k) c = c & 1 ? c >> 1 ^ 0xEDB88320 : c >> 1;
  }
  return ~c;
}

/// @return false, wenn etwas nicht stimmt; dann ist out leer
inline bool parse(const uint8_t* p, size_t n, Data& out) {
  out = Data{};
  if (n < kHeadLen || !present(p, n)) return false;
  const uint8_t* h = p + kMagicLen;
  const size_t len = h[0] | h[1] << 8;
  const uint32_t crc = h[2] | h[3] << 8 | h[4] << 16 | static_cast<uint32_t>(h[5]) << 24;
  p += kHeadLen;
  if (len > n - kHeadLen || crc32(p, len) != crc) return false;
  Data d;
  for (size_t i = 0; i < len;) {
    if (len - i < 2 || len - i - 2 < p[i + 1]) return false;
    const uint8_t type = p[i];
    const size_t size = p[i + 1];
    char* to = type == kSsid ? d.ssid : type == kPassword ? d.password : type == kKey ? d.key : nullptr;
    const size_t room = type == kSsid ? sizeof(d.ssid) : type == kPassword ? sizeof(d.password) : sizeof(d.key);
    if (to) {
      if (size >= room || memchr(p + i + 2, 0, size)) return false;
      memcpy(to, p + i + 2, size);
      to[size] = '\0';
    }
    i += 2 + size;
  }
  out = d;
  return true;
}

}  // namespace flashsetup
