// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
// Prüft src/flash_setup.h am PC:
//   c++ -std=c++17 -Wall -Wextra -Isrc test/flash_setup.cpp -o /tmp/flash_setup && /tmp/flash_setup
#include <cstdio>
#include <string>
#include <vector>

#include "flash_setup.h"

using namespace flashsetup;

static int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; printf("FEHLER Zeile %d: %s\n", __LINE__, #x); } } while (0)
using Bytes = std::vector<uint8_t>;

static Bytes pack(const Bytes& fields) {
  Bytes b(kMagic, kMagic + kMagicLen);
  b.push_back(fields.size() & 0xFF);
  b.push_back(fields.size() >> 8);
  const uint32_t crc = crc32(fields.data(), fields.size());
  for (int i = 0; i < 4; ++i) b.push_back(crc >> 8 * i & 0xFF);
  b.insert(b.end(), fields.begin(), fields.end());
  return b;
}
static Bytes field(uint8_t type, const std::string& s) {
  Bytes b{type, static_cast<uint8_t>(s.size())};
  b.insert(b.end(), s.begin(), s.end());
  return b;
}
static bool ok(Bytes b, Data& d) {
  b.resize(kMaxLen, 0xFF);
  return parse(b.data(), b.size(), d);
}

int main() {
  Data d;
  // Genau diese Bytes erzeugt static/flash/setup.js, siehe browsertests/tests.js der Webseite
  const std::string hex = "43545345545550313900dd18755c0107436166c3a92035020c67656865696d20262031323303206264625f4162436445664768496a4b6c4d6e4f7051725374557657782d5f3031";
  Bytes web;
  for (size_t i = 0; i < hex.size(); i += 2) web.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
  CHECK(ok(web, d) && std::string(d.ssid) == "Café 5" && std::string(d.password) == "geheim & 123" && std::string(d.key) == "bdb_AbCdEfGhIjKlMnOpQrStUvWx-_01");

  for (size_t i = 0; i < web.size(); ++i) {  // jedes gekippte Bit fällt auf
    Bytes bad = web;
    bad[i] ^= 4;
    CHECK(!ok(bad, d) && !d.ssid[0] && !d.key[0]);
  }
  for (size_t n = 0; n < web.size(); ++n) CHECK(!parse(web.data(), n, d));
  CHECK(!present(Bytes(16, 0xFF).data(), 16) && !present(Bytes{0xE9, 6}.data(), 2));

  CHECK(ok(pack(field(kSsid, std::string(32, 'x'))), d) && strlen(d.ssid) == 32 && !d.password[0]);
  CHECK(!ok(pack(field(kSsid, std::string(33, 'x'))), d));
  CHECK(ok(pack(field(kPassword, std::string(64, 'x'))), d) && !ok(pack(field(kPassword, std::string(65, 'x'))), d));
  CHECK(ok(pack(field(kKey, std::string(67, 'x'))), d) && !ok(pack(field(kKey, std::string(68, 'x'))), d));
  CHECK(!ok(pack(field(kSsid, std::string("a\0b", 3))), d));
  Bytes more = field(9, "später");  // unbekanntes Feld aus einer neueren Webseite
  const Bytes key = field(kKey, "k");
  more.insert(more.end(), key.begin(), key.end());
  CHECK(ok(pack(more), d) && std::string(d.key) == "k");
  CHECK(!ok(pack({kSsid, 5, 'a'}), d) && !ok(pack({kSsid}), d) && ok(pack({}), d));
  printf(failed ? "%d Fehler\n" : "alles in Ordnung\n", failed);
  return failed != 0;
}
