// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file fonts_tab5.h
 * @brief Kantengeglättete Schriften der Tab5-Oberfläche.
 *
 * Die Schriften liegen als VLW-Dateien in assets/tab5/ (erzeugt mit
 * tools/make_fonts.py aus Inter, SIL Open Font License 1.1) und werden über
 * board_build.embed_files (platformio.ini) unverändert in die Firmware gelinkt.
 * Der Linker legt dafür je Datei ein Start- und End-Symbol an.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define FONTS_TAB5_DECLARE(n)                                          \
  extern "C" const uint8_t _binary_assets_tab5_##n##_vlw_start[];      \
  extern "C" const uint8_t _binary_assets_tab5_##n##_vlw_end[];

FONTS_TAB5_DECLARE(small)
FONTS_TAB5_DECLARE(text)
FONTS_TAB5_DECLARE(bold)
FONTS_TAB5_DECLARE(title)
FONTS_TAB5_DECLARE(value)
FONTS_TAB5_DECLARE(huge)
FONTS_TAB5_DECLARE(big)

namespace fonts_tab5 {

/// Daten einer eingebetteten Schrift.
struct Blob {
  const uint8_t* data;
  size_t size;
};

#define FONTS_TAB5_BLOB(n)                                                    \
  inline Blob n() {                                                           \
    return {_binary_assets_tab5_##n##_vlw_start,                              \
            size_t(_binary_assets_tab5_##n##_vlw_end - _binary_assets_tab5_##n##_vlw_start)}; \
  }

FONTS_TAB5_BLOB(small)   ///< 20 px – Hinweise
FONTS_TAB5_BLOB(text)    ///< 26 px – Fließtext, Werte
FONTS_TAB5_BLOB(bold)    ///< 26 px halbfett – Beschriftungen, Buttons
FONTS_TAB5_BLOB(title)   ///< 34 px halbfett – Überschriften
FONTS_TAB5_BLOB(value)   ///< 60 px – große Werte in Karten
FONTS_TAB5_BLOB(huge)    ///< 330 px – Timer/Gewicht (nur Ziffern)
FONTS_TAB5_BLOB(big)     ///< 220 px – dasselbe, wenn die Zahl zu breit ist

#undef FONTS_TAB5_BLOB
#undef FONTS_TAB5_DECLARE

}  // namespace fonts_tab5
