// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
// Prüft src/late_dose.h am PC:
//   c++ -std=c++17 -Wall -Wextra -Isrc test/late_dose.cpp -o /tmp/late_dose && /tmp/late_dose
#include <cstdio>

#include "late_dose.h"

using namespace latedose;

static int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; printf("FEHLER Zeile %d: %s\n", __LINE__, #x); } } while (0)
static bool near(float a, float b) { return fabsf(a - b) < 0.05f; }

int main() {
  constexpr float pf = 492.6f;
  constexpr uint32_t min = 60000;
  Weighed w;
  w.settled(NAN, 510.7f, pf, 0);  CHECK(near(w.doseG, 18.1f));   // Waage war schon an
  w.settled(NAN, 0.0f, pf, 0);    CHECK(isnan(w.doseG));         // lag beim Einschalten darauf
  w.settled(-510.7f, -510.7f, pf, 0); CHECK(near(w.doseG, 18.1f));  // … und wird abgenommen
  w.settled(510.7f, 390.0f, pf, 0);   CHECK(near(w.doseG, 18.1f));  // mit Tasse tariert, ohne sie im Minus
  w.settled(3.0f, 513.7f, pf, 0); CHECK(near(w.doseG, 21.1f));   // nachgefüllt
  w.settled(493.8f, 493.8f, pf, 0);   CHECK(isnan(w.doseG));     // leerer Siebträger
  w.settled(300.0f, 300.0f, pf, 0);   CHECK(isnan(w.doseG));     // Tasse
  w.settled(540.0f, 540.0f, pf, 0);   CHECK(isnan(w.doseG));     // zu schwer
  CHECK(isnan(fromWeight(18, 0)) == false && isnan(fromWeight(NAN, pf)));  // ohne Siebträgergewicht fragt die Waage nicht

  // Uhr läuft gerade über
  const uint32_t t = UINT32_MAX - 5000;
  w.settled(510.7f, 510.7f, pf, t + 10000);
  Known k;
  CHECK(use(w, k, true, t, t + 11000) == Use::Take);
  CHECK(use(w, k, false, 0, t + 11000) == Use::Ask);             // Mühle nicht gehört
  CHECK(use(w, k, true, t + 10500, t + 11000) == Use::Ask);      // erst danach gemahlen
  CHECK(use(w, k, true, t - 16 * min, t + 11000) == Use::Ask);   // zu lange her
  CHECK(use(w, k, true, t, t + 10000 + 16 * min) == Use::None);
  k = {18.0f, t + 5000, false};
  CHECK(use(w, k, true, t, t + 11000) == Use::None);             // beim Mahlen gewogen
  k.atMs = t - 1000;
  CHECK(use(w, k, true, t, t + 11000) == Use::Take);             // von der vorigen Portion
  CHECK(use(w, k, false, 0, t + 11000) == Use::None);
  k = {18.1f, w.atMs, true};
  CHECK(use(w, k, true, t, t + 11000) == Use::None);             // schon übernommen
  w.settled(3.0f, 513.7f, pf, t + 12000);
  CHECK(use(w, k, true, t, t + 13000) == Use::Take);             // nachgefüllt
  // anderes Brühprofil mit anderem Siebträger
  w.settled(510.7f, 510.7f, 455.2f, t);
  CHECK(isnan(w.doseG));
  w.portafilter(pf, t + 14000);
  CHECK(near(w.doseG, 18.1f) && w.atMs == t + 14000);
  w.portafilter(455.2f, t + 14000 + 16 * min);
  w.portafilter(pf, t + 14000 + 16 * min);
  CHECK(isnan(w.doseG));                                         // zu lange her
  w.settled(510.7f, 510.7f, pf, t + 12000);
  w.clear();
  w.portafilter(pf, t + 13000);
  CHECK(isnan(w.doseG));
  CHECK(use(w, k, true, t, t + 13000) == Use::None);
  printf(failed ? "%d Fehler\n" : "alles in Ordnung\n", failed);
  return failed != 0;
}
