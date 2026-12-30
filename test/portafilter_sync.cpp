// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
// Prüft src/portafilter_sync.h am PC:
//   c++ -std=c++17 -Wall -Wextra -Isrc test/portafilter_sync.cpp -o /tmp/portafilter_sync && /tmp/portafilter_sync
#include <cstdio>

#include "portafilter_sync.h"

using namespace pfsync;

static int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; printf("FEHLER Zeile %d: %s\n", __LINE__, #x); } } while (0)

int main() {
  Sync y;
  bool ch;
  const auto step = [&](uint32_t id, float profile, float device, bool weighed = false) { return y.step(id, profile, device, weighed, ch); };

  // Wechsel zwischen Einer und Zweier
  CHECK(step(1, 455.2f, 492.6f) == Do::Take && ch);
  CHECK(step(1, 455.2f, 455.2f) == Do::Nothing && !ch);
  CHECK(step(2, 492.6f, 455.2f) == Do::Take);
  CHECK(step(1, 455.2f, 492.6f) == Do::Take);

  // Profil ohne Gewicht: Das am Gerät bleibt, erst Wiegen schreibt es hinein, auch wenn dasselbe herauskommt
  CHECK(step(3, NAN, 455.2f) == Do::Nothing && ch);
  CHECK(step(3, NAN, 455.2f) == Do::Nothing && !ch);
  CHECK(step(3, NAN, 455.2f, true) == Do::Send && ch);
  CHECK(step(3, NAN, 455.2f) == Do::Send && !ch);  // bis es ankommt, ohne jedes Mal zu speichern
  y.sentG = 455.2f;
  CHECK(step(3, 455.2f, 455.2f) == Do::Nothing && ch);
  CHECK(step(3, 455.2f, 455.2f) == Do::Nothing && !ch);

  // Ohne Verbindung gewogen, Neustart, dann erst senden: Der alte Wert im Profil gewinnt nicht
  CHECK(step(3, 455.2f, 455.9f, true) == Do::Send && ch);
  const State stored = y.s;
  y = Sync{};
  y.s = stored;
  CHECK(step(3, 455.2f, 455.9f) == Do::Send);
  // Während der erste Wert unterwegs ist, wird noch einmal gewogen
  y.sentG = 455.9f;
  CHECK(step(3, 455.2f, 456.4f, true) == Do::Send);
  CHECK(step(3, 455.9f, 456.4f) == Do::Send);
  y.sentG = 456.4f;
  CHECK(step(3, 456.4f, 456.4f) == Do::Nothing);

  // Auf der Webseite geändert, auch auf einen früher gesendeten Wert
  CHECK(step(3, 480.0f, 456.4f) == Do::Take);
  CHECK(step(3, 480.0f, 480.0f) == Do::Nothing);
  CHECK(step(3, 456.4f, 480.0f) == Do::Take);
  CHECK(step(3, 456.4f, 456.4f) == Do::Nothing);
  // Dort gelöscht: bleibt am Gerät und kommt nicht von selbst zurück
  CHECK(step(3, NAN, 456.4f) == Do::Nothing);
  CHECK(step(3, NAN, 456.4f) == Do::Nothing && !ch);

  // Von Hand eingestellt zählt wie gewogen, 0 (kein Siebträger) und Unsinn kommen nicht ins Profil
  CHECK(step(3, NAN, 460.0f) == Do::Send);
  CHECK(step(3, NAN, 0.0f) == Do::Nothing);
  CHECK(step(1, 5.0f, 460.0f) == Do::Nothing);
  CHECK(step(1, 1e9f, 460.0f) == Do::Nothing);

  // Fremdes Profil dazwischen: Dort Gewogenes gehört nicht ins eigene
  CHECK(step(2, 492.6f, 492.6f) == Do::Nothing);
  CHECK(step(0, NAN, 492.6f) == Do::Nothing && ch);
  CHECK(step(0, NAN, 510.0f, true) == Do::Nothing && !ch);
  CHECK(step(2, 492.6f, 510.0f) == Do::Take);

  printf(failed ? "%d Fehler\n" : "alles in Ordnung\n", failed);
  return failed != 0;
}
