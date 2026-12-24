// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
#include "i18n.h"

#include <Preferences.h>

#include <atomic>

namespace i18n {
namespace {
std::atomic<uint8_t> current{0};
constexpr const char* kNames[kLangCount] = {"Deutsch", "English", "Français", "Español", "Italiano"};
constexpr const char* kCodes[kLangCount] = {"de", "en", "fr", "es", "it"};
}  // namespace

void begin() {
  Preferences p;
  if (!p.begin("i18n", true)) return;  // noch nie gespeichert -> Deutsch
  const uint8_t l = p.getUChar("lang", 0);
  p.end();
  current = l < kLangCount ? l : 0;
}

Lang lang() { return static_cast<Lang>(current.load()); }

void setLang(Lang l) {
  const uint8_t v = static_cast<uint8_t>(l);
  if (v >= kLangCount || v == current.load()) return;
  current = v;
  Preferences p;
  if (p.begin("i18n", false)) {
    p.putUChar("lang", v);
    p.end();
  }
}

const char* name(Lang l) {
  const uint8_t v = static_cast<uint8_t>(l);
  return v < kLangCount ? kNames[v] : kNames[0];
}

const char* code(Lang l) {
  const uint8_t v = static_cast<uint8_t>(l);
  return v < kLangCount ? kCodes[v] : kCodes[0];
}

Lang fromCode(const char* c) {
  for (uint8_t i = 0; c && i < kLangCount; ++i)
    if (!strcasecmp(c, kCodes[i])) return static_cast<Lang>(i);
  return Lang::De;
}

}  // namespace i18n
