// Prüft src/filter_guide.h am PC:
//   c++ -std=c++17 -Wall -Wextra -Isrc test/filter_guide.cpp -o /tmp/filter_guide && /tmp/filter_guide
#include <cstdio>

#include "filter_guide.h"

using namespace filter;

static int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; printf("FEHLER Zeile %d: %s\n", __LINE__, #x); } } while (0)

/// Simulierte Waage: 10 Messwerte je Sekunde, die Tara wirkt nach 300 ms.
struct Sim {
  Guide g;
  Actions sum;
  uint32_t now = 1000;
  float load = 0, zero = 0;
  uint32_t tareAt = 0;
  int tares = 0;
  bool scale = true;
  Cues cues;
  int reached = 0, timeUp = 0, finished = 0;

  void apply(const Actions& a) {
    if (a.tare) { tareAt = now + 300; ++tares; }
    sum.started |= a.started;
    sum.finished |= a.finished;
    sum.aborted |= a.aborted;
  }
  void step() {
    now += 100;
    if (tareAt && now >= tareAt) { zero = load; tareAt = 0; }
    Actions a;
    if (scale) g.sample(now, load - zero, a);
    g.tick(now, scale, a);
    apply(a);
    const Cue c = cues.next(v());
    reached += c == Cue::Reached;
    timeUp += c == Cue::TimeUp;
    finished += c == Cue::Finished;
  }
  void wait(float s) { for (int i = 0; i < s * 10; ++i) step(); }
  void pour(float grams, float rate = 5) { for (float d = 0; d < grams - 0.01f; d += rate / 10) { load += rate / 10; step(); } }
  void dose(float grams) { load += grams; wait(2); Actions a; CHECK(g.takeDose(load - zero, now, a)); apply(a); wait(1); }
  View v() { return g.view(now); }
};

static Recipe recipe() { Recipe r; r.doseG = 18; r.waterG = 280; r.bloomG = 40; r.bloomS = 40; r.pours = 3; r.totalS = 180; return r; }

static void plans() {
  Plan p = makePlan(recipe());
  CHECK(p.count == 4 && p.steps[0].bloom && p.steps[0].untilG == 40);
  CHECK(p.steps[1].startMs == 40000 && p.steps[1].untilG == 120);
  CHECK(p.steps[2].startMs == 85000 && p.steps[2].untilG == 200);
  CHECK(p.steps[3].startMs == 130000 && p.waterG() == 280);
  CHECK(makePlan(recipe(), 20).waterG() == 311);   // Verhältnis bleibt
  CHECK(makePlan(recipe(), 60).waterG() == 280);   // unplausibel: Rezept gilt
  Recipe r = recipe();
  r.bloomG = 0; r.pours = 1;
  p = makePlan(r);
  CHECK(p.count == 1 && p.steps[0].startMs == 0 && !p.steps[0].bloom && p.waterG() == 280);
  r = recipe(); r.pours = 0; r.totalS = 0;
  CHECK(makePlan(r).count == 2);
  r.pours = 200;
  CHECK(makePlan(r).count == kMaxSteps && makePlan(r).waterG() == 280);
  r = recipe(); r.waterG = 0;
  CHECK(makePlan(r).count == 0);
  r = recipe(); r.planned = 3;
  const uint16_t s[] = {0, 30, 75}; const float w[] = {40, 160, 280};
  for (int i = 0; i < 3; ++i) { r.planS[i] = s[i]; r.planG[i] = w[i]; }
  p = makePlan(r);
  CHECK(p.count == 3 && p.steps[0].bloom && p.steps[1].startMs == 30000 && p.steps[1].untilG == 160);
}

/// Ganzer Ablauf mit Schwenken nach dem Blooming und nach dem letzten Guss.
static void brew() {
  Sim s;
  s.load = 400;                 // Kanne und Filter stehen schon da
  s.zero = 400;
  s.g.setRecipe(recipe());
  s.g.reset();
  s.dose(18);
  CHECK(s.v().phase == Phase::Ready && !s.v().taring && s.tares == 1);
  s.wait(20);
  CHECK(s.v().phase == Phase::Ready);
  const uint32_t first = s.now;
  s.pour(40);
  CHECK(s.sum.started && s.v().phase == Phase::Brewing);
  CHECK(s.g.startMs() - first <= 400);           // rückdatiert auf den Anfang
  s.wait(3);
  CHECK(s.v().step == 1 && s.v().task == Task::Wait && s.v().waitMs > 25000);
  s.load -= 400; s.wait(3); CHECK(s.v().lifted); s.load += 400; s.wait(2);  // Schwenken
  CHECK(!s.v().lifted && s.v().phase == Phase::Brewing && fabsf(s.v().waterG - 40) < 1);
  while (s.v().task == Task::Wait) s.step();
  CHECK(s.v().elapsedMs >= 40000 && s.v().elapsedMs < 40300 && s.v().task == Task::Pour);
  s.pour(80);
  s.wait(2);
  CHECK(s.v().step == 2);
  s.wait(20); s.pour(80); s.wait(20); s.pour(80); s.wait(1);
  CHECK(s.v().step == 4 && s.v().task == Task::Drain);
  s.load -= 400; s.wait(3); s.load += 400; s.wait(10);
  CHECK(s.v().phase == Phase::Brewing);           // nur geschwenkt
  const uint32_t off = s.now;
  s.load -= 180; s.wait(8);                       // Filter abgenommen, Kanne bleibt
  CHECK(s.sum.finished && !s.sum.aborted && s.v().phase == Phase::Done);
  // Vier Ziele, zwei abgewartete Güsse (Guss 4 begann verfrüht oder nach der Zeit), einmal fertig
  CHECK(s.reached == 4 && s.finished == 1);
  CHECK(s.g.stopMs() - off <= 200 && fabsf(s.g.waterG() - 280) < 1 && s.g.doseG() == 18);
}

/// Mehl in einem Becher gewogen, danach Kanne mit Filter aufgesetzt.
static void swap() {
  Sim s;
  s.g.setRecipe(recipe());
  s.g.reset();
  s.dose(18);
  s.load = 0; s.wait(5);
  CHECK(s.v().phase == Phase::Ready && s.tares == 1);
  s.load = 650; s.wait(5);
  CHECK(!s.sum.started && s.tares == 2 && s.v().phase == Phase::Ready && !s.v().taring);
  s.pour(40);
  CHECK(s.v().phase == Phase::Brewing);
}

static void noScale() {
  Sim s;
  s.scale = false;
  s.g.setRecipe(recipe());
  s.g.reset();
  Actions a;
  s.g.start(s.now, a);
  s.apply(a);
  CHECK(s.sum.started && isnan(s.v().waterG) && s.v().task == Task::Pour);
  s.wait(41); CHECK(s.v().step == 1);
  s.wait(130); CHECK(s.v().task == Task::Drain);
  Actions b;
  s.g.finish(s.now, b);
  CHECK(b.finished && isnan(s.g.waterG()));
}

static void edges() {
  Sim s;
  s.g.setRecipe(recipe());
  s.g.reset();
  Actions a;
  CHECK(!s.g.takeDose(1, s.now, a) && !s.g.takeDose(400, s.now, a) && !s.g.takeDose(NAN, s.now, a) && !a.tare);
  s.g.start(s.now, a); s.apply(a);
  s.wait(3);
  Actions b;
  s.g.finish(s.now, b);
  CHECK(b.aborted && !b.finished);                // zu kurz
  s.g.reset();
  CHECK(s.v().phase == Phase::Dose);
  // Waage wandert langsam: kein Start
  Sim d;
  d.g.setRecipe(recipe()); d.g.reset(); d.dose(18);
  for (int i = 0; i < 600; ++i) { d.load += 0.01f; d.step(); }
  CHECK(!d.sum.started);
  // Vergessen
  Sim f;
  f.g.setRecipe(recipe()); f.g.reset(); f.dose(18); f.pour(40); f.wait(21 * 60);
  CHECK(f.sum.aborted && !f.sum.finished);
  // Überlauf von millis()
  Sim o;
  o.now = 0xFFFFFFFFu - 30000;
  o.g.setRecipe(recipe()); o.g.reset(); o.dose(18); o.pour(40); o.wait(60);
  CHECK(o.v().phase == Phase::Brewing && o.v().elapsedMs > 60000 && o.v().elapsedMs < 80000);
  // Alles in einem Guss
  Sim u;
  u.g.setRecipe(recipe()); u.g.reset(); u.dose(18); u.pour(280);
  CHECK(u.v().step == 4 && u.v().task == Task::Drain);
}

/// AeroPress: Die Waage darf nichts auslösen, auch wenn darauf gedrückt wird.
static void aeropress() {
  Sim s;
  Recipe r = defaults(Kind::Timed);
  s.g.setRecipe(r, Kind::Timed);
  s.g.reset();
  CHECK(makePlan(r).count == 1);
  s.pour(200); s.load += 9000; s.wait(5);
  CHECK(s.v().phase == Phase::Dose && !s.sum.started && s.tares == 0);
  Actions a;
  s.g.start(s.now, a); s.apply(a);
  CHECK(s.v().task == Task::Pour);
  s.wait(16); CHECK(s.v().task == Task::Steep && s.v().waitMs > 70000);
  s.load -= 9000; s.wait(75); CHECK(s.v().task == Task::Press && s.v().waitMs <= 30000);
  s.wait(30); CHECK(s.v().task == Task::Over && s.v().phase == Phase::Brewing);
  Actions b;
  s.g.finish(s.now, b);
  CHECK(b.finished && !b.tare && isnan(s.g.waterG()) && isnan(s.g.doseG()) && s.tares == 0);
  // mit Blooming
  r.bloomG = 40; r.bloomS = 30;
  s.g.setRecipe(r, Kind::Timed); s.g.reset();
  Actions c;
  s.g.start(s.now, c);
  s.wait(17); CHECK(s.v().task == Task::Wait && s.v().step == 1);
  s.wait(14); CHECK(s.v().task == Task::Pour && s.v().step == 1);
}

/// Nachlaufendes Wasser zeigt nicht "weiter gießen", verfrühtes Gießen gibt keinen Zeitton.
static void cues() {
  Sim s;
  s.g.setRecipe(recipe()); s.g.reset(); s.dose(18);
  s.pour(37);
  CHECK(s.reached == 1);
  s.pour(4);
  CHECK(s.v().step == 1 && s.v().task == Task::Wait);
  while (s.v().elapsedMs < 41000) s.step();
  CHECK(s.timeUp == 1);
  s.pour(79); s.wait(5);
  CHECK(s.reached == 2 && s.v().task == Task::Wait);
  s.pour(30);                                     // zu früh
  CHECK(s.v().task == Task::Pour && s.timeUp == 1);
  s.pour(50); s.wait(3); s.pour(80); s.wait(2);
  CHECK(s.reached == 4 && s.v().task == Task::Drain);
  const int before = s.timeUp;
  while (s.v().elapsedMs < 181000) s.step();
  CHECK(s.timeUp == before + 1);                  // geplante Zeit um
  s.wait(30);
  CHECK(s.timeUp == before + 1 && s.finished == 0);
  // AeroPress: aufgegossen, pressen, Zeit um, fertig
  Sim t;
  t.g.setRecipe(defaults(Kind::Timed), Kind::Timed); t.g.reset(); t.step();
  Actions a; t.g.start(t.now, a);
  t.wait(130);
  CHECK(t.reached == 1 && t.timeUp == 2);
  t.g.finish(t.now, a); t.wait(1);
  CHECK(t.finished == 1);
  // Ohne Waage: ein Ton je weiterem Guss und am Ende
  Sim n;
  n.scale = false;
  n.g.setRecipe(recipe()); n.g.reset(); n.step();
  Actions b; n.g.start(n.now, b);
  n.wait(200);
  CHECK(n.reached == 0 && n.timeUp == 4);
}

/// Gießgeschwindigkeit: Beginn, Mittelwert, Bewertung.
static void pouring() {
  CHECK(pace(6, 6, 2000) == Pace::Good && pace(4.1f, 6, 2000) == Pace::Good && pace(3.9f, 6, 2000) == Pace::Slow);
  CHECK(pace(8.1f, 6, 2000) == Pace::Fast && pace(20, 6, 500) == Pace::None && pace(6, 0, 2000) == Pace::None);
  CHECK(pace(1.6f, 3, 2000) == Pace::Good && pace(4.6f, 3, 2000) == Pace::Fast);
  Guide g;
  g.setRecipe(recipe()); g.reset();
  Actions a;
  uint32_t t = 1000;
  g.sample(t, 18, a); g.takeDose(18, t, a);
  for (int i = 0; i < 5; ++i) g.sample(t += 100, 0, a);
  float w = 0;
  const auto run = [&](float gs, int n) { for (int i = 0; i < n; ++i) { w += gs / 10; g.sample(t += 100, w, a); g.tick(t, true, a); } };
  run(3, 100);                                    // langsam: nur 0,3 g je Messwert
  CHECK(g.view(t).flowingMs > 7000 && fabsf(g.view(t).lastGs - 3) < 0.4f);
  run(0, 20);
  CHECK(g.view(t).flowingMs == 0 && fabsf(g.view(t).lastGs - 3) < 0.4f);
  run(12, 30);                                    // neuer Guss, der alte zählt nicht mit
  CHECK(g.view(t).flowingMs > 2000 && g.view(t).flowingMs < 3200 && fabsf(g.view(t).lastGs - 12) < 1);
  Recipe r = recipe();
  r.pourGs = 99; clamp(r); CHECK(r.pourGs == kMaxTargetGs);
  r.pourGs = 0.4f; clamp(r); CHECK(r.pourGs == 0);
  r.pourGs = NAN; clamp(r); CHECK(r.pourGs == 0);
}

static void buttons() {
  CHECK(button(Phase::Dose, NAN) == Button::Start && button(Phase::Dose, 0.4f) == Button::SkipDose);
  CHECK(button(Phase::Dose, 18) == Button::TakeDose && button(Phase::Dose, 500) == Button::Tare && button(Phase::Dose, -20) == Button::Tare);
  Recipe r;
  r.doseG = NAN; r.waterG = 1e9f; r.bloomG = -5; r.pours = 0; r.totalS = 65000; r.planned = 200;
  clamp(r);
  CHECK(r.doseG == 18 && r.waterG == 2000 && r.bloomG == 0 && r.pours == 1 && r.totalS == 1140 && r.planned == kMaxSteps);
}

int main() {
  aeropress(); cues(); pouring(); buttons(); plans(); brew(); swap(); noScale(); edges();
  printf(failed ? "%d Fehler\n" : "alles in Ordnung\n", failed);
  return failed != 0;
}
