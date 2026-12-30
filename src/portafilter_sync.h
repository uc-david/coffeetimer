// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file portafilter_sync.h
 * @brief Gewicht des leeren Siebträgers zwischen Gerät und Brühprofil abgleichen.
 *
 * Einer-, Zweiersieb und bodenloser Siebträger wiegen verschieden, deshalb steht das Gewicht im Brühprofil.
 * Neues Profil oder dort geändert: Das Gerät übernimmt es. Am Gerät gewogen: Es kommt ins Profil.
 * Nennt das Profil keins, gilt das am Gerät gespeicherte, bis man wiegt.
 * Reine Logik ohne Hardware, Test in test/portafilter_sync.cpp.
 */
#pragma once

#include <math.h>
#include <stdint.h>

namespace pfsync {

constexpr float kMinG = 50.0f, kMaxG = 2000.0f;  ///< wie auf dem Server (shots.py)

inline bool valid(float g) { return g >= kMinG && g <= kMaxG; }  // NAN: false
inline bool same(float a, float b) { return isnan(a) ? isnan(b) : fabsf(a - b) < 0.05f; }

/// Letzter Abgleich. Übersteht den Neustart, damit ein ohne Verbindung gewogenes Gewicht nicht verloren geht.
struct State {
  uint32_t recipe = 0;    ///< eigenes Brühprofil, 0 = keins
  float profileG = NAN;   ///< Gewicht, das dort zuletzt stand
  float deviceG = NAN;    ///< Gewicht am Gerät, das dazu gehört
  uint32_t weighed = 0;   ///< 1 = gewogen, aber noch nicht im Profil
};

enum class Do : uint8_t {
  Nothing,
  Take,  ///< Gewicht des Profils am Gerät übernehmen
  Send,  ///< Gewicht des Geräts ins Profil schreiben
};

struct Sync {
  State s;
  float sentG = NAN;  ///< unterwegs ins Profil

  /**
   * @param recipe   eingestelltes eigenes Brühprofil (0 = keins oder ein fremdes)
   * @param profileG dessen Gewicht (NAN = keins)  @param deviceG Gewicht am Gerät
   * @param weighed  seit dem letzten Aufruf gewogen  @param changed State hat sich geändert: speichern
   */
  Do step(uint32_t recipe, float profileG, float deviceG, bool weighed, bool& changed) {
    const State before = s;
    const Do todo = decide(recipe, valid(profileG) ? profileG : NAN, deviceG, weighed);
    changed = before.recipe != s.recipe || !same(before.profileG, s.profileG) || !same(before.deviceG, s.deviceG) || before.weighed != s.weighed;
    return todo;
  }

 private:
  void settle(uint32_t recipe, float profileG, float deviceG) {
    s = State{};
    s.recipe = recipe;
    s.profileG = profileG;
    s.deviceG = deviceG;
    sentG = NAN;
  }

  Do decide(uint32_t recipe, float profileG, float deviceG, bool weighed) {
    if (!recipe) {
      if (s.recipe) settle(0, NAN, NAN);
      return Do::Nothing;
    }
    const bool known = !isnan(profileG);
    if (recipe != s.recipe) {
      settle(recipe, profileG, known ? profileG : deviceG);
      return known && !same(profileG, deviceG) ? Do::Take : Do::Nothing;
    }
    if (weighed) s.weighed = 1;
    if (!same(profileG, s.profileG)) {
      if (known && same(profileG, sentG)) {  // eigenes Gewicht ist angekommen, inzwischen kann neu gewogen worden sein
        s.profileG = s.deviceG = profileG;
        sentG = NAN;
      } else {  // auf der Webseite oder an einem anderen Gerät geändert
        settle(recipe, profileG, known ? profileG : deviceG);
        return known && !same(profileG, deviceG) ? Do::Take : Do::Nothing;
      }
    }
    if (same(deviceG, profileG)) {
      if (s.weighed || !same(s.deviceG, deviceG)) settle(recipe, profileG, deviceG);
      return Do::Nothing;
    }
    return (s.weighed || !same(deviceG, s.deviceG)) && valid(deviceG) ? Do::Send : Do::Nothing;
  }
};

}  // namespace pfsync
