// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
// Prüft src/settings_sync.h am PC:
//   c++ -std=c++17 -Wall -Wextra -Isrc test/settings_sync.cpp -o /tmp/settings_sync && /tmp/settings_sync
#include "settings_sync.h"

#include <cstdio>

using namespace cfgsync;

static int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; printf("FEHLER Zeile %d: %s\n", __LINE__, #x); } } while (0)

int main() {
  const char* key = "bdb_eins";
  Settings factory;
  factory.autoTare = factory.machineShot = true;
  factory.screenOffMin = 5;
  factory.micGain = 1;
  const auto hash = [&](const Settings& s) { return hashOf(s, key); };

  Settings saved = factory;
  saved.scaleOn = saved.grindTare = saved.machineOn = true;
  saved.autoTare = false;
  saved.scale = bound("AA:bb:cc:dd:ee:01", "BOOKOO_SC");
  saved.machine = bound("aa:bb:cc:dd:ee:02", "MICRA");
  saved.lang = 1;
  saved.screenOffMin = 0;

  // Gelöschtes Gerät: alles kommt zurück
  CHECK(decide(kNever, hash(factory), 0) == Do::Load);
  CHECK(hash(merge(factory, saved, factory)) == hash(saved));
  // Nichts gesichert (Gerät kommt von einer älteren Version): danach sendet es seinen Stand
  CHECK(decide(kLoaded, hash(factory), 0) == Do::Send);
  CHECK(decide(hash(factory), hash(factory), 0) == Do::Nothing);

  // Vor dem ersten Abgleich schon etwas eingestellt: Das bleibt, der Rest kommt zurück
  Settings device = factory;
  device.scale = bound("aa:bb:cc:dd:ee:09", "ACAIA");
  device.lang = 3;
  const Settings m = merge(device, saved, factory);
  CHECK(!strcmp(m.scale.addr, "aa:bb:cc:dd:ee:09") && !strcmp(m.scale.name, "ACAIA"));
  CHECK(m.lang == 3 && m.grindTare && !m.autoTare && m.screenOffMin == 0 && !strcmp(m.machine.name, "MICRA"));

  // Jede einzelne Änderung wird gesichert
  const auto differs = [&](auto change) {
    Settings s = saved;
    change(s);
    return decide(hash(saved), hash(s), 0) == Do::Send;
  };
  CHECK(differs([](Settings& s) { s.scaleOn = false; }));
  CHECK(differs([](Settings& s) { s.autoTare = true; }));
  CHECK(differs([](Settings& s) { s.scaleTimer = true; }));
  CHECK(differs([](Settings& s) { s.grindTare = false; }));
  CHECK(differs([](Settings& s) { s.machineOn = false; }));
  CHECK(differs([](Settings& s) { s.machineShot = false; }));
  CHECK(differs([](Settings& s) { s.scale = Bound{}; }));
  CHECK(differs([](Settings& s) { s.machine = s.scale; }));
  CHECK(differs([](Settings& s) { s.lang = 0; }));
  CHECK(differs([](Settings& s) { s.screenOffMin = 30; }));
  CHECK(differs([](Settings& s) { s.micGain = 16; }));

  // Auf Werkseinstellung zurückgestellt ist auch eine Änderung und wird nicht rückgängig gemacht
  CHECK(decide(hash(saved), hash(factory), 0) == Do::Send);
  // Anderer Geräteschlüssel: Das Gerät gewinnt und sichert dort
  CHECK(decide(hash(saved), hashOf(saved, "bdb_zwei"), 0) == Do::Send);
  // Vom Server abgelehnt: erst mit der nächsten Änderung wieder
  CHECK(decide(hash(saved), hash(factory), hash(factory)) == Do::Nothing);
  CHECK(decide(hash(saved), hash(device), hash(factory)) == Do::Send);

  // Adressen und Namen
  CHECK(validAddr("aa:bb:cc:dd:ee:ff") && !validAddr("") && !validAddr("aa:bb:cc:dd:ee:f") && !validAddr("aa:bb:cc:dd:ee:fff") && !validAddr("aa-bb-cc-dd-ee-ff") && !validAddr("ga:bb:cc:dd:ee:ff"));
  CHECK(!bound("", "Waage").name[0]);
  CHECK(!strcmp(bound("aa:bb:cc:dd:ee:ff", "K\xC3\xBC\nA").name, "K???A"));
  CHECK(strlen(bound("aa:bb:cc:dd:ee:ff", "0123456789012345678901234567890").name) == kNameLen - 1);

  printf(failed ? "%d Fehler\n" : "alles in Ordnung\n", failed);
  return failed != 0;
}
