// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file filter_guide.h
 * @brief Führt nach Rezept durch Filterkaffee (Dosis wiegen, Blooming, Güsse, Durchlaufen) und AeroPress (nur Zeit).
 *
 * AeroPress: Auf der Waage zu pressen würde sie beschädigen. Hier zählt allein die Zeit, die Waage bleibt
 * unbeachtet: aufgießen, ziehen lassen, pressen.
 *
 * Filter: Es zählt nur die Waage (Mikrofon, Vibration und Maschine bleiben außen vor):
 *  - Start, sobald nach der Tara Wasser fließt (rückdatiert auf den ersten Tropfen).
 *    Ein Sprung ist kein Wasser, sondern etwas Abgestelltes: dann wird neu tariert.
 *  - Ende, wenn nach dem letzten Guss der Filter abgenommen wird. Kurz anheben zum
 *    Schwenken beendet nichts.
 *  - Ohne Waage führt allein die Zeit, Start und Ende kommen von der Taste.
 * Reine Logik ohne Hardware, am PC testbar (test/filter_guide.cpp).
 */
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>

namespace filter {

constexpr size_t kMaxSteps = 10;            ///< Blooming und Güsse
constexpr float kMinDoseG = 3.0f, kMaxDoseG = 100.0f;
constexpr float kReachedG = 3.0f;           ///< so nah am Ziel gilt ein Guss als fertig
constexpr float kOverPourG = 8.0f;          ///< erst so weit über dem Ziel gilt es als verfrühter nächster Guss
constexpr float kFlowStartG = 3.0f;         ///< so viel Wasser startet die Zeit
constexpr float kMaxPourGs = 40.0f;         ///< schneller gießt niemand, dann wurde etwas abgestellt
constexpr float kLiftG = 25.0f;             ///< plötzlich so viel weniger: Filter angehoben
constexpr uint32_t kLiftEndMs = 6000;       ///< so lange angehoben: abgenommen
constexpr uint32_t kSettleMs = 1000;        ///< so lange ruhig, bevor neu tariert wird
constexpr uint32_t kTareTimeoutMs = 3000;   ///< dann die Tara wiederholen
constexpr uint32_t kDefaultPourGapMs = 45000;  ///< Abstand der Güsse ohne Gesamtzeit im Rezept
constexpr uint32_t kMinBrewMs = 10000;      ///< kürzer ist kein Filterkaffee
constexpr uint32_t kMaxBrewMs = 20 * 60000; ///< vergessen: ohne Eintrag beenden

constexpr uint32_t kTimedPourMs = 15000;    ///< Kind::Timed: so lange heißt es "aufgießen"
constexpr uint32_t kDefaultPressMs = 30000;
constexpr float kMaxTargetGs = 20.0f;       ///< größte einstellbare Gießgeschwindigkeit
constexpr uint32_t kPaceAfterMs = 1500;     ///< so lange fließt es, bevor die Geschwindigkeit bewertet wird
constexpr uint32_t kFlowGapMs = 1200;       ///< so lange kein Gramm mehr: es fließt nichts

/// Was an einem Platz zubereitet wird. Die Werte stehen im NVS: nicht umnummerieren.
enum class Kind : uint8_t {
  Espresso,  ///< Erkennung über Mikrofon, Vibration oder Maschine
  Filter,    ///< geführt, nur mit der Waage
  Timed,     ///< geführt, nur nach Zeit (AeroPress)
};

/// Rezept. 0 = nicht angegeben.
struct Recipe {
  float doseG = 18.0f;
  float waterG = 288.0f;
  float bloomG = 40.0f;
  uint16_t bloomS = 40;
  uint8_t pours = 3;      ///< Güsse nach dem Blooming
  uint16_t totalS = 180;
  uint16_t pressS = 30;   ///< Kind::Timed: Pressen am Ende, in totalS enthalten
  /// Eigener Ablauf (Zeit, Wasser insgesamt), geht vor Blooming und Güssen
  uint8_t planned = 0;
  uint16_t planS[kMaxSteps] = {};
  float planG[kMaxSteps] = {};
  float pourGs = 0;       ///< Ziel für die Gießgeschwindigkeit in g/s
};

/// Startwerte, solange es kein Rezept gibt.
inline Recipe defaults(Kind k) {
  Recipe r;
  if (k == Kind::Timed) {
    r.doseG = 15.0f;
    r.waterG = 220.0f;
    r.bloomG = 0.0f;
    r.bloomS = 0;
    r.pours = 1;
    r.totalS = 120;
  }
  return r;
}

/// Werte aus Speicher, Webseite oder brewdb auf sinnvolle Bereiche bringen.
inline void clamp(Recipe& r) {
  const auto in = [](float v, float lo, float hi, float fallback) { return isnan(v) ? fallback : v < lo ? lo : v > hi ? hi : v; };
  r.doseG = in(r.doseG, kMinDoseG, kMaxDoseG, 18.0f);
  r.waterG = in(r.waterG, 20.0f, 2000.0f, 288.0f);
  r.bloomG = in(r.bloomG, 0.0f, r.waterG / 2, 0.0f);
  if (r.bloomS > 300) r.bloomS = 300;
  if (r.pours < 1) r.pours = 1;
  if (r.pours > kMaxSteps - 1) r.pours = kMaxSteps - 1;
  if (r.totalS > kMaxBrewMs / 1000 - 60) r.totalS = kMaxBrewMs / 1000 - 60;
  if (r.pressS > 300) r.pressS = 300;
  if (r.planned > kMaxSteps) r.planned = kMaxSteps;
  r.pourGs = in(r.pourGs, 0.0f, kMaxTargetGs, 0.0f);
  if (r.pourGs < 1.0f) r.pourGs = 0;
}

inline bool same(const Recipe& a, const Recipe& b) {
  if (a.doseG != b.doseG || a.waterG != b.waterG || a.bloomG != b.bloomG || a.bloomS != b.bloomS || a.pours != b.pours ||
      a.totalS != b.totalS || a.pressS != b.pressS || a.planned != b.planned || a.pourGs != b.pourGs) return false;
  for (size_t i = 0; i < a.planned && i < kMaxSteps; ++i) {
    if (a.planS[i] != b.planS[i] || a.planG[i] != b.planG[i]) return false;
  }
  return true;
}

struct Step {
  uint32_t startMs = 0;
  float untilG = 0;       ///< Wasser insgesamt nach diesem Guss
  bool bloom = false;
};

struct Plan {
  Step steps[kMaxSteps];
  uint8_t count = 0;
  uint32_t totalMs = 0;   ///< geplante Gesamtzeit, 0 = keine
  float waterG() const { return count ? steps[count - 1].untilG : 0.0f; }
};

/// Schritte aus dem Rezept. Weicht die gewogene Dosis ab, bleibt das Verhältnis zum Wasser gleich.
inline Plan makePlan(const Recipe& r, float doseG = NAN) {
  Plan p;
  float scale = 1.0f;
  if (r.doseG > 0 && !isnan(doseG) && doseG > 0) {
    scale = doseG / r.doseG;
    if (scale < 0.5f || scale > 2.0f) scale = 1.0f;  // offenbar etwas anderes gewogen
  }
  const auto add = [&](uint32_t ms, float g, bool bloom) {
    if (p.count >= kMaxSteps || g <= 0) return;
    if (p.count && (g * scale <= p.steps[p.count - 1].untilG || ms < p.steps[p.count - 1].startMs)) return;
    p.steps[p.count++] = {ms, roundf(g * scale), bloom};
  };
  p.totalMs = r.totalS * 1000UL;
  if (r.planned) {
    for (size_t i = 0; i < r.planned && i < kMaxSteps; ++i) {
      add(r.planS[i] * 1000UL, r.planG[i], i == 0 && r.planned > 1 && r.bloomG > 0 && r.planG[i] <= r.bloomG + 1);
    }
    return p;
  }
  if (r.waterG <= 0) return p;
  const bool bloom = r.bloomG > 0 && r.bloomG < r.waterG;
  const uint32_t from = bloom ? (r.bloomS ? r.bloomS : 40) * 1000UL : 0;
  if (bloom) add(0, r.bloomG, true);
  const size_t room = kMaxSteps - p.count;
  const size_t n = r.pours < 1 ? 1 : r.pours > room ? room : r.pours;
  uint32_t gap = kDefaultPourGapMs;
  if (p.totalMs > from) gap = (p.totalMs - from) / n;  // der letzte Abschnitt ist das Durchlaufen
  gap = (gap + 2500) / 5000 * 5000;                    // auf 5 s gerundet liest es sich leichter
  const float first = bloom ? r.bloomG : 0.0f;
  for (size_t i = 0; i < n; ++i) add(from + i * gap, first + (r.waterG - first) * (i + 1) / n, false);
  return p;
}

enum class Phase : uint8_t {
  Dose,      ///< Kaffeemehl wiegen
  Ready,     ///< tariert (oder tariert gerade), wartet auf Wasser
  Brewing,
  Done,
};

/// Was gerade zu tun ist (nur Phase::Brewing).
enum class Task : uint8_t { Pour, Wait, Drain, Steep, Press, Over };  // Steep bis Over nur bei Kind::Timed

/// Alles für die Anzeige.
struct View {
  Phase phase = Phase::Dose;
  Task task = Task::Pour;
  Plan plan;
  uint8_t step = 0;          ///< laufender bzw. nächster Schritt, count = alle gegossen
  float doseG = NAN;
  float waterG = NAN;        ///< Wasser bisher, NAN = ohne Waage
  uint32_t elapsedMs = 0;
  uint32_t waitMs = 0;       ///< Task::Wait: bis zum nächsten Guss. Steep: bis zum Pressen. Drain, Press: bis zur geplanten Zeit (0 = darüber)
  bool taring = false;       ///< Phase::Ready: Tara läuft noch
  bool lifted = false;
  uint32_t flowingMs = 0;    ///< so lange fließt gerade Wasser, 0 = nicht
  float lastGs = NAN;        ///< mittlere Geschwindigkeit des letzten Gusses
};

/// Gießgeschwindigkeit gegenüber dem Ziel.
enum class Pace : uint8_t { None, Slow, Good, Fast };

/// Erlaubte Abweichung vom Ziel: ein Drittel, mindestens 1,5 g/s.
inline float paceTolerance(float targetGs) { return fmaxf(1.5f, targetGs / 3); }

inline Pace pace(float gs, float targetGs, uint32_t flowingMs) {
  if (targetGs <= 0 || flowingMs < kPaceAfterMs) return Pace::None;
  const float d = gs - targetGs, tol = paceTolerance(targetGs);
  return d < -tol ? Pace::Slow : d > tol ? Pace::Fast : Pace::Good;
}

/// Die eine Taste, die den Ablauf weiterschaltet.
enum class Button : uint8_t {
  Tare,      ///< es steht noch etwas auf der Waage (oder sie ist im Minus)
  TakeDose,
  SkipDose,  ///< nichts auf der Waage: ohne Dosis weiter
  Start,
  Finish,
  Restart,   ///< nächster Kaffee
};

/// @param g Gewicht auf der Waage, NAN = ohne Waage
inline Button button(Phase phase, float g) {
  switch (phase) {
    case Phase::Dose:
      if (isnan(g)) return Button::Start;
      if (g < -2.0f || g > kMaxDoseG) return Button::Tare;
      return g < kMinDoseG ? Button::SkipDose : Button::TakeDose;
    case Phase::Ready: return Button::Start;
    case Phase::Brewing: return Button::Finish;
    default: return Button::Restart;
  }
}

/// Was die App auslösen soll.
struct Actions {
  bool tare = false;
  bool started = false;
  bool finished = false;     ///< stopMs gilt, waterG steht fest
  bool aborted = false;      ///< ohne Eintrag beenden
};

class Guide {
 public:
  void setRecipe(const Recipe& r, Kind kind = Kind::Filter) {
    recipe_ = r;
    timed_ = kind == Kind::Timed;
    if (phase_ != Phase::Brewing && phase_ != Phase::Done) plan_ = makePlan(recipe_, dose_);
  }

  /// Von vorn: Dosis wiegen.
  void reset() {
    phase_ = Phase::Dose;
    dose_ = water_ = last_ = NAN;
    step_ = 0;
    lifted_ = hasScale_ = taring_ = moved_ = false;
    rising_ = false;
    plan_ = makePlan(recipe_);
  }

  static bool plausibleDose(float g) { return g >= kMinDoseG && g <= kMaxDoseG; }

  /// Taste DOSIS ÜBERNEHMEN. @return false, wenn das keine Dosis sein kann
  bool takeDose(float g, uint32_t nowMs, Actions& a) {
    if (phase_ != Phase::Dose || isnan(g) || !plausibleDose(g)) return false;
    dose_ = g;
    arm(nowMs, a);
    return true;
  }

  /// Ohne Dosis weiter: tarieren und auf Wasser warten.
  void skipDose(uint32_t nowMs, Actions& a) {
    if (phase_ != Phase::Dose) return;
    dose_ = NAN;
    arm(nowMs, a);
  }

  /// Taste START (ohne Waage oder wenn man nicht auf das Wasser warten will).
  void start(uint32_t nowMs, Actions& a) {
    if (phase_ == Phase::Brewing || phase_ == Phase::Done) return;
    begin(nowMs, a);
  }

  /// Taste FERTIG.
  void finish(uint32_t nowMs, Actions& a) {
    if (phase_ == Phase::Brewing) end(lifted_ ? liftMs_ : nowMs, a);
  }

  /// Neuer Messwert der Waage.
  void sample(uint32_t ms, float g, Actions& a) {
    if (isnan(g) || timed_) return;
    hasScale_ = true;
    if (phase_ == Phase::Ready) ready(ms, g, a);
    else if (phase_ == Phase::Brewing) brewing(ms, g);
    last_ = g;
    lastMs_ = ms;
  }

  /// Regelmäßig aufrufen, auch ohne Messwerte. scale: Waage verbunden
  void tick(uint32_t nowMs, bool scale, Actions& a) {
    if (!scale) hasScale_ = false;
    if (phase_ != Phase::Brewing) return;
    const uint32_t t = since(nowMs, startMs_);
    if (t >= kMaxBrewMs) {
      phase_ = Phase::Done;
      stopMs_ = nowMs;
      a.aborted = true;
      return;
    }
    if (lifted_ && step_ >= plan_.count && since(nowMs, liftMs_) >= kLiftEndMs) {
      end(liftMs_, a);
      return;
    }
    if (timed_) {
      while (step_ < plan_.count && t >= pourEnd(step_)) ++step_;
      return;
    }
    // Ohne Waage ist ein Guss fertig, wenn der nächste beginnt, der letzte nach einem halben Abstand
    if (!hasScale_) {
      while (step_ < plan_.count) {
        const uint32_t from = plan_.steps[step_].startMs;
        const uint32_t next = step_ + 1 < plan_.count ? plan_.steps[step_ + 1].startMs
                              : from + (plan_.totalMs > from ? (plan_.totalMs - from) / 2 : kDefaultPourGapMs / 2);
        if (t < next) break;
        ++step_;
      }
    }
  }

  View view(uint32_t nowMs) const {
    View v;
    v.phase = phase_;
    v.plan = plan_;
    v.step = step_;
    v.doseG = dose_;
    v.waterG = phase_ == Phase::Brewing && !hasScale_ ? NAN : water_;
    v.taring = phase_ == Phase::Ready && taring_;
    v.lifted = lifted_;
    if (phase_ == Phase::Done) v.elapsedMs = stopMs_ - startMs_;
    if (phase_ != Phase::Brewing) return v;
    v.elapsedMs = since(nowMs, startMs_);
    if (hasScale_ && !lifted_) {
      if (flowing_ && since(nowMs, flowSeenMs_) < kFlowGapMs) v.flowingMs = since(nowMs, flowFromMs_) + 1;
      v.lastGs = lastGs_;
    }
    if (timed_) {
      const uint32_t press = pressAt();
      if (v.elapsedMs >= press || plan_.totalMs <= press) {
        v.task = v.elapsedMs < plan_.totalMs ? Task::Press : Task::Over;
        v.waitMs = v.elapsedMs < plan_.totalMs ? plan_.totalMs - v.elapsedMs : 0;
      } else if (step_ >= plan_.count) {
        v.task = Task::Steep;
        v.waitMs = press - v.elapsedMs;
      } else if (v.elapsedMs < plan_.steps[step_].startMs) {
        v.task = Task::Wait;
        v.waitMs = plan_.steps[step_].startMs - v.elapsedMs;
      }
      return v;
    }
    if (step_ >= plan_.count) {
      v.task = Task::Drain;
      v.waitMs = plan_.totalMs > v.elapsedMs ? plan_.totalMs - v.elapsedMs : 0;
    } else if (v.elapsedMs < plan_.steps[step_].startMs && !pouring_) {
      v.task = Task::Wait;
      v.waitMs = plan_.steps[step_].startMs - v.elapsedMs;
    }
    return v;
  }

  Phase phase() const { return phase_; }
  uint32_t startMs() const { return startMs_; }
  uint32_t stopMs() const { return stopMs_; }
  float doseG() const { return dose_; }
  float waterG() const { return water_; }

 private:
  /// Vergangene Zeit; Messwerte können etwas jünger sein als nowMs.
  static uint32_t since(uint32_t now, uint32_t then) {
    const int32_t d = static_cast<int32_t>(now - then);
    return d > 0 ? d : 0;
  }

  /// Kind::Timed: wann das Pressen beginnt.
  uint32_t pressAt() const {
    const uint32_t press = recipe_.pressS ? recipe_.pressS * 1000UL : kDefaultPressMs;
    return plan_.totalMs > press ? plan_.totalMs - press : 0;
  }
  /// Kind::Timed: bis wann ein Guss angezeigt wird.
  uint32_t pourEnd(uint8_t i) const {
    const uint32_t end = plan_.steps[i].startMs + kTimedPourMs;
    return i + 1 < plan_.count && plan_.steps[i + 1].startMs < end ? plan_.steps[i + 1].startMs : end;
  }

  void arm(uint32_t nowMs, Actions& a) {
    phase_ = Phase::Ready;
    plan_ = makePlan(recipe_, dose_);
    tare(nowMs, a);
  }

  void tare(uint32_t nowMs, Actions& a) {
    a.tare = true;
    taring_ = true;
    tareMs_ = nowMs;
    rising_ = moved_ = false;
  }

  void begin(uint32_t startMs, Actions& a) {
    phase_ = Phase::Brewing;
    startMs_ = startMs;
    step_ = 0;
    lifted_ = pouring_ = false;
    water_ = hasScale_ ? 0.0f : NAN;
    flowing_ = false;
    lastGs_ = NAN;
    markG_ = 0;
    a.started = true;
  }

  void end(uint32_t ms, Actions& a) {
    phase_ = Phase::Done;
    stopMs_ = ms;
    lifted_ = false;
    if (!hasScale_) water_ = NAN;  // Waage unterwegs verloren: die Menge ist unvollständig
    if (ms - startMs_ < kMinBrewMs) a.aborted = true;
    else a.finished = true;
  }

  /// Schneller Sprung seit dem letzten Messwert: abgestellt oder weggenommen.
  bool jumped(uint32_t ms, float g) const {
    if (isnan(last_)) return false;
    const float dt = fmaxf(0.1f, since(ms, lastMs_) / 1000.0f);
    return fabsf(g - last_) > fmaxf(6.0f, kMaxPourGs * dt);
  }

  void ready(uint32_t ms, float g, Actions& a) {
    if (taring_) {
      if (fabsf(g) < 1.5f) taring_ = false;
      else if (since(ms, tareMs_) >= kTareTimeoutMs) tare(ms, a);
      return;
    }
    if (jumped(ms, g)) {  // Kanne oder Filter abgestellt bzw. weggenommen
      moved_ = true;
      rising_ = false;
      stillG_ = g;
      stillMs_ = ms;
      return;
    }
    if (moved_) {
      if (fabsf(g - stillG_) > 0.5f) {
        stillG_ = g;
        stillMs_ = ms;
      } else if (since(ms, stillMs_) >= kSettleMs) {
        // Wieder leer wie nach der Tara: nichts zu tun. Weggenommen: warten, bis wieder etwas steht
        if (fabsf(g) < 1.5f) moved_ = false;
        else if (g > 0) tare(ms, a);
      }
      return;
    }
    if (g < 0.8f) {
      rising_ = false;
      return;
    }
    if (!rising_) {
      rising_ = true;
      riseMs_ = ms;
    }
    if (g >= kFlowStartG) {
      // Langsames Wandern der Waage ist kein Wasser
      if (since(ms, riseMs_) > 8000) {
        tare(ms, a);
        return;
      }
      begin(riseMs_, a);
      water_ = g;
      pouring_ = true;
    }
  }

  void brewing(uint32_t ms, float g) {
    if (isnan(water_)) water_ = g;  // Waage kam erst während des Brühens dazu
    if (lifted_) {
      if (g < water_ - kLiftG / 2) return;
      lifted_ = false;              // wieder abgestellt
    } else if (g < water_ - kLiftG) {
      lifted_ = true;
      liftMs_ = ms;
      pouring_ = false;
      return;
    } else if (jumped(ms, g) && g > last_) {
      return;                       // Druck auf die Waage, z. B. beim Abstellen
    }
    flow(ms, g);
    // Gießt gerade: in der letzten Sekunde kam Wasser dazu
    if (g > water_ + 0.4f) flowMs_ = ms;
    if (g > water_ || water_ - g < 5.0f) water_ = g;
    while (step_ < plan_.count && water_ >= plan_.steps[step_].untilG - kReachedG) ++step_;
    // Was nach dem erreichten Ziel noch nachläuft, ist kein neuer Guss
    pouring_ = since(ms, flowMs_) < 1000 && water_ > (step_ ? plan_.steps[step_ - 1].untilG + kOverPourG : 0.0f);
  }

  /// Merkt sich Beginn und Mittelwert eines Gusses, auch bei langsamem Gießen (Schritte von 1 g).
  void flow(uint32_t ms, float g) {
    if (g < markG_ - 1.0f) markG_ = g;
    if (g < markG_ + 1.0f) return;
    if (!flowing_ || since(ms, flowSeenMs_) >= kFlowGapMs) {
      flowing_ = true;
      flowFromMs_ = ms;
      flowFromG_ = g;
    }
    flowSeenMs_ = ms;
    markG_ = g;
    const uint32_t dt = since(ms, flowFromMs_);
    if (dt >= kPaceAfterMs) lastGs_ = (g - flowFromG_) * 1000.0f / dt;
  }

  Recipe recipe_;
  bool timed_ = false;
  Plan plan_ = makePlan(Recipe{});
  Phase phase_ = Phase::Dose;
  uint8_t step_ = 0;
  float dose_ = NAN, water_ = NAN, last_ = NAN;
  uint32_t lastMs_ = 0;
  uint32_t startMs_ = 0, stopMs_ = 0, tareMs_ = 0, liftMs_ = 0, riseMs_ = 0, flowMs_ = 0, stillMs_ = 0;
  float stillG_ = 0;
  bool flowing_ = false;
  uint32_t flowFromMs_ = 0, flowSeenMs_ = 0;
  float flowFromG_ = 0, markG_ = 0, lastGs_ = NAN;
  bool hasScale_ = false, taring_ = false, rising_ = false, moved_ = false, lifted_ = false, pouring_ = false;
};

/// Signalton.
enum class Cue : uint8_t {
  None,
  Reached,   ///< Schritt fertig: Zielmenge erreicht
  TimeUp,    ///< Zeit abgelaufen: nächster Guss, pressen, geplante Gesamtzeit
  Finished,  ///< Kaffee fertig
};

/// Macht aus aufeinanderfolgenden Ständen des Ablaufs die Signaltöne.
class Cues {
 public:
  Cue next(const View& v) {
    const Cue c = decide(v);
    phase_ = v.phase;
    task_ = v.task;
    step_ = v.step;
    waitMs_ = v.waitMs;
    return c;
  }

 private:
  Cue decide(const View& v) const {
    if (phase_ != Phase::Brewing) return Cue::None;
    if (v.phase == Phase::Done) return Cue::Finished;
    if (v.phase != Phase::Brewing) return Cue::None;
    if (v.step > step_) {
      if (v.task == Task::Pour && v.elapsedMs >= v.plan.steps[v.step].startMs) return Cue::TimeUp;
      // Ohne Waage ist das Ende des letzten Gusses nur geschätzt
      return isnan(v.waterG) && v.task == Task::Drain ? Cue::None : Cue::Reached;
    }
    // Verfrüht gegossen (Wait endet vor der Zeit): kein Ton
    if (task_ == Task::Wait && v.task == Task::Pour && v.elapsedMs >= v.plan.steps[v.step].startMs) return Cue::TimeUp;
    if (task_ == Task::Steep && v.task != Task::Steep) return Cue::TimeUp;
    if ((task_ == Task::Drain || task_ == Task::Press) && waitMs_ && !v.waitMs) return Cue::TimeUp;
    return Cue::None;
  }

  Phase phase_ = Phase::Dose;
  Task task_ = Task::Pour;
  uint8_t step_ = 0;
  uint32_t waitMs_ = 0;
};

}  // namespace filter
