// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
#pragma once
/**
 * Sprache der Oberfläche (Display, Webseite, Meldungen): Deutsch, Englisch,
 * Französisch, Spanisch, Italienisch. Texte stehen direkt an der Stelle, an der
 * sie gebraucht werden: TR("Bereit", "Ready", "Prêt", "Listo", "Pronto").
 * Wichtig: TR() nur zur Laufzeit auswerten (nicht in statischen Tabellen),
 * sonst folgt der Text keinem Sprachwechsel. Serielle Logs bleiben deutsch.
 */
#include <Arduino.h>

namespace i18n {

enum class Lang : uint8_t { De, En, Fr, Es, It, Count };
constexpr uint8_t kLangCount = static_cast<uint8_t>(Lang::Count);

/// Gespeicherte Sprache laden (Standard: Deutsch).
void begin();
Lang lang();
/// Sprache wechseln und speichern.
void setLang(Lang l);
/// Name der Sprache in ihrer eigenen Sprache ("Deutsch", "English" …).
const char* name(Lang l);
/// Kürzel für die Webseite ("de", "en", "fr", "es", "it").
const char* code(Lang l);
/// Kürzel -> Sprache (unbekannt = Deutsch).
Lang fromCode(const char* c);

inline const char* tr(const char* de, const char* en, const char* fr, const char* es, const char* it) {
  switch (lang()) {
    case Lang::En: return en;
    case Lang::Fr: return fr;
    case Lang::Es: return es;
    case Lang::It: return it;
    default:       return de;
  }
}

}  // namespace i18n

#define TR(de, en, fr, es, it) ::i18n::tr(de, en, fr, es, it)
