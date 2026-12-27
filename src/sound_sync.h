// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file sound_sync.h
 * @brief Wer hat den neueren Stand des Eingelernten, Gerät oder brewdb? Reine Logik ohne Hardware, am PC testbar.
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace soundsync {

/// Je Setup, Maschine und Mühle gibt es einen Stand.
enum class Kind : uint8_t { Setup, Machine, Grinder };

/// Womit das Gerät zuletzt mit brewdb gleich war.
struct Base {
  uint32_t rev = 0;   ///< Stand auf brewdb, 0 = noch nie abgeglichen
  uint32_t hash = 0;  ///< Prüfsumme der Daten am Gerät dazu
};

enum class State : uint8_t {
  Unknown,   ///< brewdb hat noch nichts dazu gesagt
  Nothing,   ///< nirgends etwas eingelernt
  Saved,     ///< am Gerät und auf brewdb gleich
  Upload,    ///< nur am Gerät neu: wird von selbst gesichert
  Newer,     ///< nur auf brewdb neu: kann geladen werden
  Conflict,  ///< auf beiden Seiten verschieden: der Benutzer entscheidet
};

inline State judge(bool has, uint32_t hash, const Base& base, uint32_t serverRev) {
  if (!has) return serverRev ? State::Newer : State::Nothing;
  if (!serverRev) return State::Upload;
  const bool clean = base.rev && base.hash == hash;
  if (base.rev == serverRev) return clean ? State::Saved : State::Upload;
  return clean ? State::Newer : State::Conflict;
}

/// Zustand eines ganzen Setups aus dem seiner Teile: Was eine Entscheidung braucht, gewinnt.
inline State combine(State a, State b) { return a > b ? a : b; }

/// FNV-1a
inline uint32_t hashOf(const uint8_t* data, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; ++i) h = (h ^ data[i]) * 16777619u;
  return h;
}

}  // namespace soundsync
