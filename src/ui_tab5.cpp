// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file ui_tab5.cpp
 * @brief Bedienoberfläche für den M5Stack Tab5 (1280x720, quer, Touch).
 *
 * Gleiche Funktionen wie auf dem CoreS3 (ui.cpp), aber für das große Display:
 *  - kantengeglättete Schriften (Inter, VLW-Dateien in assets/tab5/) mit Umlauten
 *  - Hauptseite: großer Timer links, rechts Karten für Maschine, Waage,
 *    Erkennung und die letzten Bezüge
 *  - Menü mit Reitern (Übersicht, Erkennung, Waage, Maschine, Gelernt, Gerät);
 *    jede Zeile hat ihre eigenen Bedienelemente (Schalter, -/+, Aktion) und die
 *    Liste lässt sich mit dem Finger verschieben
 *
 * Gezeichnet wird in einen Sprite im PSRAM (1280x720x16 Bit = 1,8 MB) und dann
 * komplett übertragen. Touch-Flächen werden beim Zeichnen registriert, so dass
 * Darstellung und Bedienung nie auseinanderlaufen.
 */
#include "ui.h"

#ifdef COFFEE_TAB5

#include <M5Unified.h>
#include <Preferences.h>

#include <algorithm>

#include "app.h"
#include "battery.h"
#include "datetime.h"
#include "fonts_tab5.h"
#include "machine.h"
#include "net_manager.h"
#include "scale.h"
#include "settings.h"
#include "ui_model.h"
#include "vibration.h"

namespace {

using namespace uimodel;

// ---------------------------------------------------------------------------
// Farben (RGB565) und Layout
// ---------------------------------------------------------------------------
constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
constexpr uint16_t kColBg     = rgb(27, 20, 17);
constexpr uint16_t kColCard   = rgb(42, 32, 27);
constexpr uint16_t kColRaised = rgb(56, 43, 36);
constexpr uint16_t kColLine   = rgb(74, 58, 48);
constexpr uint16_t kColText   = rgb(243, 235, 228);
constexpr uint16_t kColMuted  = rgb(179, 161, 151);
constexpr uint16_t kColFaint  = rgb(120, 104, 95);
constexpr uint16_t kColAccent = rgb(224, 164, 88);
constexpr uint16_t kColRun    = rgb(255, 179, 71);
constexpr uint16_t kColOk     = rgb(95, 191, 119);
constexpr uint16_t kColWarn   = rgb(230, 180, 80);
constexpr uint16_t kColErr    = rgb(229, 96, 90);
constexpr uint16_t kColDark   = rgb(42, 26, 10);

constexpr int kW = 1280;
constexpr int kH = 720;
constexpr int kHeaderH = 64;
constexpr int kMargin = 24;
constexpr int kBarY = 616;     ///< Button-Leiste unten
constexpr int kBarH = 88;
constexpr int kRadius = 16;

/// Bildwiederholung: 1,8 MB je Bild – etwas seltener als beim CoreS3 genügt
/// (der Timer zeigt Zehntelsekunden).
constexpr uint32_t kDrawIntervalMs = 80;

// ---------------------------------------------------------------------------
// Schriften (VLW, kantengeglättet). Jede Schrift hat ihren eigenen Datenzeiger,
// damit mehrere gleichzeitig geladen bleiben können.
// ---------------------------------------------------------------------------
struct SmoothFont {
  lgfx::PointerWrapper data;
  lgfx::VLWfont font;
  void load(const fonts_tab5::Blob& b) {
    data.set(b.data, b.size);
    if (!font.loadFont(&data)) Serial.println("[ui] Schrift konnte nicht geladen werden");
  }
};
SmoothFont fSmall, fText, fBold, fTitle, fValue, fHuge, fBig;
/// Einheitliche Ziffernbreite der großen Zahlen (der Timer springt nicht hin und her).
int hugeDigitW = 0, bigDigitW = 0;

M5Canvas canvas(&M5.Display);

void font(SmoothFont& f) { canvas.setFont(&f.font); }

// ---------------------------------------------------------------------------
// Touch-Flächen: werden beim Zeichnen registriert und beim nächsten Tippen geprüft.
// ---------------------------------------------------------------------------
enum class Act : uint8_t {
  None, Teach, Reset, Menu, Back, BigToggle,
  LearnPump, LearnGrinder, LearnNoise,
  ResetAll, ResetTimer, ResetTare, ResetScale,
  TeachFinish, TeachSave, TeachAdd, TeachRetry, TeachCancel,
  Tab, ItemMinus, ItemPlus, ItemToggle, ItemAction, Rotate,
};

struct Zone {
  int16_t x, y, w, h;
  Act act;
  int16_t arg;
};
constexpr size_t kMaxZones = 96;
Zone zones[kMaxZones];
size_t zoneCount = 0;
/// Sichtbarer Bereich (Scroll-Liste): Flächen außerhalb werden nicht registriert.
int clipTop = 0, clipBottom = kH;

void addZone(int x, int y, int w, int h, Act act, int arg = 0) {
  if (zoneCount >= kMaxZones) return;
  const int top = std::max(y, clipTop), bottom = std::min(y + h, clipBottom);
  if (bottom <= top) return;
  zones[zoneCount++] = {(int16_t)x, (int16_t)top, (int16_t)w, (int16_t)(bottom - top), act, (int16_t)arg};
}

// ---------------------------------------------------------------------------
// Zustand
// ---------------------------------------------------------------------------
enum class Screen { Main, TeachSelect, Teach, Menu, ResetMenu };
Screen screen = Screen::Main;

/// Große Anzeige: automatisch (beim Mahlen Gewicht, sonst Timer) oder per
/// Antippen fest auf Timer bzw. Gewicht.
enum class BigView { Auto, Timer, Weight };
BigView bigView = BigView::Auto;
bool bigShowsWeight = false;
bool lastDoseMode = false;
bool lastTimerRunning = false;

/// Menü-Reiter. Übersicht zeigt Netzwerk/Profil/KI, die anderen die Einstellungen.
enum class Tab : uint8_t { Overview, Detection, Scale, Machine, Learned, Device, Count };
Tab tab = Tab::Overview;
int menuScroll = 0;      ///< Verschiebung der Liste in Pixeln
int menuContentH = 0;    ///< Höhe des Listeninhalts (aus dem letzten Bild)

uint32_t lastDrawMs = 0;
bool swallowTouch = false;  ///< Berührung hat nur geweckt -> nicht als Klick werten

Preferences uiPrefs;
uint8_t rotation = 1;  ///< 1 oder 3 (um 180° gedreht)

SetGroup tabGroup(Tab t) {
  switch (t) {
    case Tab::Detection: return SetGroup::Detection;
    case Tab::Scale:     return SetGroup::Scale;
    case Tab::Machine:   return SetGroup::Machine;
    case Tab::Learned:   return SetGroup::Learned;
    case Tab::Device:    return SetGroup::Device;
    default:             return SetGroup::All;
  }
}

const char* tabLabel(Tab t) { return t == Tab::Overview ? "Übersicht" : groupLabel(tabGroup(t)); }

// ---------------------------------------------------------------------------
// Zeichen-Hilfen
// ---------------------------------------------------------------------------

/// Kürzt Text mit "…" auf die angegebene Breite (aktuelle Schrift).
String fit(String s, int maxW) {
  if (canvas.textWidth(s) <= maxW) return s;
  while (s.length() > 1 && canvas.textWidth(s + "…") > maxW) {
    // UTF-8: ganze Zeichen entfernen
    int cut = s.length() - 1;
    while (cut > 0 && (static_cast<uint8_t>(s[cut]) & 0xC0) == 0x80) --cut;
    s.remove(cut);
  }
  return s + "…";
}

void text(const String& s, int x, int y, SmoothFont& f, uint16_t col, textdatum_t datum) {
  font(f);
  canvas.setTextColor(col);
  canvas.setTextDatum(datum);
  canvas.drawString(s, x, y);
}

/// Text mit Wortumbruch. @return y unterhalb der letzten Zeile
int drawWrapped(const char* s, int x, int y, int w, int lineH, int maxY) {
  canvas.setTextDatum(textdatum_t::top_left);
  String line, word;
  auto flush = [&]() {
    if (y + lineH <= maxY) canvas.drawString(line, x, y);
    y += lineH;
    line = "";
  };
  for (const char* p = s;; ++p) {
    const char c = *p;
    if (c == ' ' || c == '\0') {
      if (!word.isEmpty()) {
        const String candidate = line.isEmpty() ? word : line + " " + word;
        if (canvas.textWidth(candidate) > w && !line.isEmpty()) {
          flush();
          line = word;
        } else {
          line = candidate;
        }
        word = "";
      }
      if (c == '\0') break;
    } else {
      word += c;
    }
  }
  if (!line.isEmpty()) flush();
  return y;
}

void card(int x, int y, int w, int h, uint16_t col = kColCard) { canvas.fillSmoothRoundRect(x, y, w, h, kRadius, col); }

/// Button mit zentrierter Beschriftung; registriert die Touch-Fläche.
void button(int x, int y, int w, int h, const char* label, uint16_t bg, uint16_t fg, Act act, int arg = 0,
            SmoothFont* f = nullptr) {
  canvas.fillSmoothRoundRect(x, y, w, h, std::min(kRadius, h / 2), bg);
  font(f ? *f : fBold);
  canvas.setTextColor(fg);
  canvas.setTextDatum(textdatum_t::middle_center);
  canvas.drawString(label, x + w / 2, y + h / 2 + 1);
  addZone(x, y, w, h, act, arg);
}

/// Button-Leiste unten: gleichmäßig verteilt.
struct BarButton {
  const char* label;
  uint16_t bg, fg;
  Act act;
};
void buttonBar(const BarButton* b, int n) {
  constexpr int gap = 16;
  const int w = (kW - 2 * kMargin - (n - 1) * gap) / n;
  for (int i = 0; i < n; ++i) {
    button(kMargin + i * (w + gap), kBarY, w, kBarH, b[i].label, b[i].bg, b[i].fg, b[i].act, 0, &fTitle);
  }
}

/// Balken mit optionaler Schwellenmarke (value/threshold 0..1, threshold < 0 = keine).
void bar(int x, int y, int w, int h, float value, float threshold, uint16_t fill) {
  canvas.fillSmoothRoundRect(x, y, w, h, h / 2, kColLine);
  const int fw = static_cast<int>(constrain(value, 0.0f, 1.0f) * w);
  if (fw >= h) canvas.fillSmoothRoundRect(x, y, fw, h, h / 2, fill);
  else if (fw > 0) canvas.fillSmoothCircle(x + h / 2, y + h / 2, h / 2, fill);
  if (threshold >= 0.0f) {
    const int tx = x + static_cast<int>(constrain(threshold, 0.0f, 1.0f) * (w - 4));
    canvas.fillSmoothRoundRect(tx, y - 5, 4, h + 10, 2, kColText);
  }
}

/// Ein/Aus-Schalter (state -1 = unbekannt).
void toggleSwitch(int x, int y, int state) {
  constexpr int w = 96, h = 52;
  const bool on = state > 0;
  canvas.fillSmoothRoundRect(x, y, w, h, h / 2, on ? kColOk : kColLine);
  const int r = h / 2 - 6;
  const int cx = on ? x + w - h / 2 : x + h / 2;
  canvas.fillSmoothCircle(cx, y + h / 2, r, state < 0 ? kColFaint : kColText);
}

// --- Symbole (einfache Vektorgrafik, kantengeglättet) -----------------------

void iconCup(int cx, int cy, int s, uint16_t col, uint16_t bg) {
  // Henkel als Ring, dann Tasse darüber, Untertasse, Dampf
  canvas.fillSmoothCircle(cx + s * 30 / 100, cy + s * 8 / 100, s * 17 / 100, col);
  canvas.fillSmoothCircle(cx + s * 30 / 100, cy + s * 8 / 100, s * 8 / 100, bg);
  canvas.fillSmoothRoundRect(cx - s * 38 / 100, cy - s * 14 / 100, s * 62 / 100, s * 48 / 100, s * 14 / 100, col);
  canvas.fillSmoothRoundRect(cx - s * 50 / 100, cy + s * 38 / 100, s * 92 / 100, s * 9 / 100, s * 4 / 100, col);
  for (int i = -1; i <= 1; ++i) {
    const int x = cx - s * 7 / 100 + i * s * 15 / 100;
    canvas.drawWideLine(x, cy - s * 24 / 100, x + s * 4 / 100, cy - s * 34 / 100, s * 3 / 100, col);
    canvas.drawWideLine(x + s * 4 / 100, cy - s * 34 / 100, x, cy - s * 44 / 100, s * 3 / 100, col);
  }
}

void iconGrinder(int cx, int cy, int s, uint16_t col, uint16_t bg) {
  // Bohnenbehälter (Trichter), Gehäuse mit Mahlwerk, Fuß
  canvas.fillTriangle(cx - s * 34 / 100, cy - s * 46 / 100, cx + s * 34 / 100, cy - s * 46 / 100, cx,
                      cy - s * 8 / 100, col);
  canvas.fillSmoothRoundRect(cx - s * 28 / 100, cy - s * 14 / 100, s * 56 / 100, s * 46 / 100, s * 8 / 100, col);
  canvas.fillSmoothCircle(cx, cy + s * 8 / 100, s * 10 / 100, bg);
  canvas.fillSmoothCircle(cx, cy + s * 8 / 100, s * 4 / 100, col);
  canvas.fillSmoothRoundRect(cx - s * 42 / 100, cy + s * 36 / 100, s * 84 / 100, s * 10 / 100, s * 5 / 100, col);
}

void iconNoise(int cx, int cy, int s, uint16_t col) {
  // Lautsprecher mit Schallwellen
  canvas.fillSmoothRoundRect(cx - s * 42 / 100, cy - s * 12 / 100, s * 18 / 100, s * 24 / 100, s * 3 / 100, col);
  canvas.fillTriangle(cx - s * 28 / 100, cy - s * 12 / 100, cx - s * 4 / 100, cy - s * 34 / 100, cx - s * 4 / 100,
                      cy, col);
  canvas.fillTriangle(cx - s * 28 / 100, cy + s * 12 / 100, cx - s * 4 / 100, cy + s * 34 / 100, cx - s * 4 / 100,
                      cy, col);
  canvas.fillRect(cx - s * 28 / 100, cy - s * 12 / 100, s * 24 / 100, s * 24 / 100, col);
  for (int i = 0; i < 3; ++i) {
    const int r = s * (16 + i * 14) / 100;
    canvas.fillArc(cx + s * 2 / 100, cy, r, r + s * 5 / 100, -45, 45, col);
  }
}

void iconReset(int cx, int cy, int s, uint16_t col) {
  // Kreispfeil
  canvas.fillArc(cx, cy, s * 30 / 100, s * 38 / 100, -60, 240, col);
  const int ax = cx + s * 17 / 100, ay = cy - s * 29 / 100;
  canvas.fillTriangle(ax - s * 4 / 100, ay - s * 16 / 100, ax + s * 16 / 100, ay + s * 2 / 100, ax - s * 8 / 100,
                      ay + s * 14 / 100, col);
}

void iconScale(int cx, int cy, int s, uint16_t col) {
  canvas.fillSmoothRoundRect(cx - s * 46 / 100, cy + s * 6 / 100, s * 92 / 100, s * 30 / 100, s * 8 / 100, col);
  canvas.fillSmoothRoundRect(cx - s * 30 / 100, cy - s * 4 / 100, s * 60 / 100, s * 8 / 100, s * 4 / 100, col);
}

/// WLAN-Stärke als drei Balken (level 0..3).
void iconWifi(int x, int bottom, int level, uint16_t col) {
  for (int i = 0; i < 3; ++i) {
    const int h = 10 + i * 8;
    canvas.fillSmoothRoundRect(x + i * 11, bottom - h, 7, h, 3, i < level ? col : kColLine);
  }
}

/// Akku mit Füllstand; rechtsbündig an right. @return linke Kante
int drawBattery(int right, int cy) {
  const int lvl = battery::level();
  char txt[8];
  if (lvl >= 0) snprintf(txt, sizeof(txt), "%d %%", lvl);
  else snprintf(txt, sizeof(txt), "– %%");
  font(fBold);
  const int tw = canvas.textWidth(txt);
  text(txt, right, cy, fBold, kColText, textdatum_t::middle_right);
  constexpr int bw = 44, bh = 22;
  const int bx = right - tw - 12 - bw - 4;
  const int by = cy - bh / 2;
  const uint16_t col = lvl < 0 ? kColMuted : (lvl > 50 ? kColOk : (lvl > 20 ? kColWarn : kColErr));
  canvas.fillSmoothRoundRect(bx, by, bw, bh, 5, kColMuted);
  canvas.fillSmoothRoundRect(bx + 2, by + 2, bw - 4, bh - 4, 4, kColCard);
  canvas.fillSmoothRoundRect(bx + bw + 1, cy - 5, 4, 10, 2, kColMuted);
  if (lvl > 0) canvas.fillSmoothRoundRect(bx + 4, by + 4, std::max(4, (bw - 8) * lvl / 100), bh - 8, 2, col);
  if (battery::charging()) {
    const int mx = bx + bw / 2;
    canvas.fillTriangle(mx + 3, by - 3, mx - 7, cy + 2, mx, cy + 2, kColAccent);
    canvas.fillTriangle(mx - 3, by + bh + 3, mx + 7, cy - 2, mx, cy - 2, kColAccent);
  }
  return bx;
}

/// Kleines Status-Etikett (z. B. "Waage"); rechtsbündig an right. @return linke Kante
int chip(int right, int cy, const char* label, uint16_t dot) {
  font(fSmall);
  const int w = canvas.textWidth(label) + 44;
  const int x = right - w;
  canvas.fillSmoothRoundRect(x, cy - 17, w, 34, 17, kColRaised);
  canvas.fillSmoothCircle(x + 18, cy, 6, dot);
  text(label, x + 32, cy, fSmall, kColText, textdatum_t::middle_left);
  return x;
}

void drawHeader() {
  canvas.fillRect(0, 0, kW, kHeaderH, kColCard);
  const int cy = kHeaderH / 2;
  char clock[24];
  datetime::format(clock, sizeof(clock));
  iconCup(kMargin + 18, cy + 2, 40, kColAccent, kColCard);
  text(clock[0] ? clock : "Coffee Timer", kMargin + 52, cy, fTitle, kColAccent, textdatum_t::middle_left);

  int right = drawBattery(kW - kMargin, cy) - 28;
  // WLAN
  String netTxt;
  uint16_t col = kColMuted;
  int level = 0;
  if (net::connected()) {
    netTxt = net::ip();
    col = kColOk;
    level = 3;
  } else if (net::apActive()) {
    netTxt = "AP " + net::ip();
    col = kColWarn;
    level = 2;
  } else {
    netTxt = "WLAN …";
  }
  text(netTxt, right, cy, fBold, col, textdatum_t::middle_right);
  font(fBold);
  right -= canvas.textWidth(netTxt) + 12;
  iconWifi(right - 30, cy + 14, level, col);
  right -= 30 + 24;
  // Bluetooth-Geräte
  if (snap.machineEnabled) {
    right = chip(right, cy, "Maschine", snap.machineConnected ? kColOk : kColFaint) - 12;
  }
  if (snap.scaleEnabled) {
    right = chip(right, cy, "Waage", snap.scaleConnected ? kColOk : kColFaint) - 12;
  }
}

/**
 * Große Zahl (Timer bzw. Gewicht) mit fester Ziffernbreite. Passt sie nicht in
 * maxW, kommt die kleinere Ziffernschrift (scharf) und erst danach Skalierung.
 * Einheit klein dahinter.
 */
void drawBigNumber(const char* num, const char* unit, int cx, int baseline, int maxW, uint16_t col) {
  font(fValue);
  const int unitW = canvas.textWidth(unit) + 16;
  int digitW = hugeDigitW;
  auto cellW = [&](char c) { return (c >= '0' && c <= '9') ? digitW : canvas.textWidth(String(c)); };
  auto measure = [&]() {
    int w = 0;
    for (const char* p = num; *p; ++p) w += cellW(*p);
    return w;
  };
  font(fHuge);
  int numW = measure();
  if (numW + unitW > maxW) {
    font(fBig);
    digitW = bigDigitW;
    numW = measure();
  }
  const float scale = numW + unitW > maxW ? float(maxW - unitW) / numW : 1.0f;
  const int total = static_cast<int>(numW * scale) + unitW;
  int x = cx - total / 2;
  canvas.setTextSize(scale);
  canvas.setTextColor(col);
  canvas.setTextDatum(textdatum_t::baseline_center);
  for (const char* p = num; *p; ++p) {
    const int w = static_cast<int>(cellW(*p) * scale);
    canvas.drawString(String(*p), x + w / 2, baseline);
    x += w;
  }
  canvas.setTextSize(1);
  text(unit, x + 16, baseline, fValue, kColMuted, textdatum_t::baseline_left);
}

// ---------------------------------------------------------------------------
// Hauptseite
// ---------------------------------------------------------------------------
constexpr int kLeftW = 800;              ///< linke Spalte (Timer)
constexpr int kRightX = kMargin + kLeftW + 24;
constexpr int kRightW = kW - kMargin - kRightX;
constexpr int kContentTop = kHeaderH + 20;
constexpr int kContentBottom = kBarY - 20;

void statusLine(const char*& txt, uint16_t& col) {
  if (!snap.lastSaveOk) {
    txt = "Speichern fehlgeschlagen!";
    col = kColErr;
  } else if (snap.pumpRunning) {
    txt = snap.shotFromMachine && snap.machine.backflush ? "Rückspülen" : "Pumpe läuft";
    col = kColRun;
  } else if (snap.grinderOn) {
    static char grindTxt[GrinderProfile::kNameLen + 8];
    const bool named = snap.grinderActive >= 0 && snap.grinderActive < snap.grinderCount;
    snprintf(grindTxt, sizeof(grindTxt), "%s läuft", named ? snap.grinderNames[snap.grinderActive] : "Mühle");
    txt = grindTxt;
    col = kColAccent;
  } else if (snap.detector.rejected) {
    txt = "Störgeräusch – ignoriert";
    col = kColMuted;
  } else {
    txt = "Bereit";
    col = kColOk;
  }
}

/// Karte "Maschine". @return Höhe
int cardMachine(int x, int y, int w) {
  const machine::Status& m = snap.machine;
  if (!snap.machineConnected) {
    constexpr int h = 76;
    card(x, y, w, h);
    text("Maschine", x + 20, y + h / 2, fBold, kColMuted, textdatum_t::middle_left);
    font(fText);
    text(fit(machine::stateText(), w - 180), x + w - 20, y + h / 2, fText, kColFaint, textdatum_t::middle_right);
    return h;
  }
  constexpr int h = 196;
  card(x, y, w, h);
  const String title = String(m.model[0] ? m.model : "Maschine");
  text(fit(title, w - 200), x + 20, y + 30, fBold, kColText, textdatum_t::middle_left);
  text(machine::modeText(m.mode), x + w - 20, y + 30, fBold, m.mode == machine::Mode::On ? kColOk : kColMuted,
       textdatum_t::middle_right);
  // Kaffee- und Dampftemperatur nebeneinander
  const int colW = (w - 40) / 2;
  auto temp = [&](int cx, const char* label, const String& value, bool off) {
    text(label, cx, y + 68, fSmall, kColMuted, textdatum_t::middle_left);
    if (off) {
      text("aus", cx, y + 140, fTitle, kColFaint, textdatum_t::baseline_left);
      return;
    }
    text(value, cx, y + 140, fValue, kColText, textdatum_t::baseline_left);
    font(fValue);
    text("°C", cx + canvas.textWidth(value) + 6, y + 140, fBold, kColMuted, textdatum_t::baseline_left);
  };
  temp(x + 20, "Kaffee", formatTemp(m.coffeeTemp), false);
  temp(x + 20 + colW, "Dampf", formatTemp(m.steamTemp), m.steamEnabled == 0);
  if (m.waterOk == 0) {
    text("Wassertank leer!", x + 20, y + h - 22, fBold, kColErr, textdatum_t::middle_left);
  } else {
    text(snap.shotFromMachine ? "Timer folgt der Maschine" : "Timer: Mikrofon / Vibration", x + 20, y + h - 22,
         fSmall, kColFaint, textdatum_t::middle_left);
  }
  return h;
}

/// Karte "Waage". @return Höhe
int cardScale(int x, int y, int w) {
  if (isnan(snap.scaleWeight)) {
    constexpr int h = 76;
    card(x, y, w, h);
    text("Waage", x + 20, y + h / 2, fBold, kColMuted, textdatum_t::middle_left);
    text(fit(snap.scaleState, w - 140), x + w - 20, y + h / 2, fText, kColFaint, textdatum_t::middle_right);
    return h;
  }
  constexpr int h = 132;
  card(x, y, w, h);
  text(bigShowsWeight ? "Bezugszeit" : snap.scaleDoseMode ? "Kaffeemehl" : "Waage", x + 20, y + 30, fBold, kColMuted, textdatum_t::middle_left);
  if (snap.scaleBattery >= 0) {
    char b[16];
    snprintf(b, sizeof(b), "Akku %d %%", snap.scaleBattery);
    text(b, x + w - 20, y + 30, fSmall, kColFaint, textdatum_t::middle_right);
  }
  char buf[24];
  if (bigShowsWeight) {
    // Gewicht steht groß links -> hier die Bezugszeit
    snprintf(buf, sizeof(buf), "%s", formatSeconds(snap.timerMs).c_str());
    text(buf, x + 20, y + h - 24, fValue, kColText, textdatum_t::baseline_left);
    font(fValue);
    text("s", x + 26 + canvas.textWidth(buf), y + h - 24, fBold, kColMuted, textdatum_t::baseline_left);
  } else {
    snprintf(buf, sizeof(buf), "%.1f", snap.scaleWeight);
    text(buf, x + 20, y + h - 24, fValue, kColText, textdatum_t::baseline_left);
    font(fValue);
    text("g", x + 26 + canvas.textWidth(buf), y + h - 24, fBold, kColMuted, textdatum_t::baseline_left);
  }
  if (snap.timerRunning) {
    snprintf(buf, sizeof(buf), "%.1f g/s", snap.scaleFlow);
    text(buf, x + w - 20, y + h - 24, fTitle, kColRun, textdatum_t::baseline_right);
  } else if (!isnan(snap.doseG) && !snap.scaleDoseMode) {
    snprintf(buf, sizeof(buf), "Dosis %.1f g", snap.doseG);
    text(buf, x + w - 20, y + h - 24, fText, kColMuted, textdatum_t::baseline_right);
  }
  return h;
}

/// Karte "Erkennung" mit Messbalken. @return Höhe
int cardMeters(int x, int y, int w) {
  struct Meter { const char* label; float value; float threshold; };
  const DetectorSettings& st = snap.settings;
  const FrameScores& sc = snap.detector.scores;
  Meter meters[3];
  int count = 0;
  const bool useMic = snap.vibMode != static_cast<uint8_t>(vibration::Mode::Vib) || !snap.vibAvailable;
  const bool useVib = snap.vibMode != static_cast<uint8_t>(vibration::Mode::Mic) && snap.vibAvailable;
  if (useMic) {
    meters[count++] = {"Pegel", sc.levelRatio, st.levelThreshold};
    if (sc.clsActive && sc.clsPumpKnown) meters[count++] = {"KI Pumpe", sc.clsPump, cfg::kClsMinProb};
  }
  if (useVib) {
    const float over = snap.vibLevelDb - snap.vibBaselineDb;
    meters[count++] = {"Vibration", over / (2.0f * snap.vibThresholdDb), 0.5f};
  }
  const int h = 56 + count * 44;
  card(x, y, w, h);
  text("Erkennung", x + 20, y + 30, fBold, kColMuted, textdatum_t::middle_left);
  int yy = y + 76;
  for (int i = 0; i < count; ++i, yy += 44) {
    text(meters[i].label, x + 20, yy, fText, kColText, textdatum_t::middle_left);
    bar(x + 150, yy - 8, w - 170, 16, meters[i].value, meters[i].threshold,
        meters[i].value >= meters[i].threshold ? kColOk : kColAccent);
  }
  return h;
}

/// Karte "Letzte Bezüge" (füllt den restlichen Platz).
void cardHistory(int x, int y, int w, int h) {
  if (h < 90) return;
  card(x, y, w, h);
  text("Letzte Bezüge", x + 20, y + 30, fBold, kColMuted, textdatum_t::middle_left);
  if (snap.historyCount == 0) {
    text("noch keine", x + 20, y + 76, fText, kColFaint, textdatum_t::middle_left);
    return;
  }
  constexpr int rowH = 42;
  const size_t rows = std::min<size_t>(snap.historyCount, (h - 60) / rowH);
  for (size_t i = 0; i < rows; ++i) {
    const ShotRecord& r = snap.history[i];
    const int cy = y + 76 + i * rowH;
    if (i) canvas.drawFastHLine(x + 20, cy - rowH / 2, w - 40, kColLine);
    // Uhrzeit des Bezugs (falls bekannt)
    if (r.endEpoch > cfg::kValidEpoch) {
      struct tm t;
      localtime_r(&r.endEpoch, &t);
      char hm[8];
      strftime(hm, sizeof(hm), "%H:%M", &t);
      text(hm, x + 20, cy, fText, kColFaint, textdatum_t::middle_left);
    }
    const String secs = formatSeconds(r.durationMs) + " s";
    text(secs, x + 210, cy, fTitle, i == 0 ? kColText : kColMuted, textdatum_t::middle_right);
    if (!isnan(r.weightG)) {
      char buf[32];
      if (!isnan(r.doseG) && r.doseG > 0.1f) {
        snprintf(buf, sizeof(buf), "%.1f g  ·  1:%.1f", r.weightG, r.weightG / r.doseG);
      } else {
        snprintf(buf, sizeof(buf), "%.1f g", r.weightG);
      }
      text(buf, x + w - 20, cy, fText, kColMuted, textdatum_t::middle_right);
    }
  }
}

void drawMain() {
  // --- linke Spalte: Status und große Zahl ---------------------------------------
  const char* statusTxt;
  uint16_t statusCol;
  statusLine(statusTxt, statusCol);
  const int sy = kContentTop + 28;
  canvas.fillSmoothCircle(kMargin + 12, sy, 10, statusCol);
  text(statusTxt, kMargin + 34, sy, fTitle, statusCol, textdatum_t::middle_left);
  {
    font(fTitle);
    const int left = kMargin + 34 + canvas.textWidth(statusTxt) + 24;
    String prof = "Profil " + String(snap.activeSlot + 1) + ": " + snap.profileName;
    if (snap.profileDefault) prof += " (Standard)";
    font(fText);
    text(fit(prof, kMargin + kLeftW - left), kMargin + kLeftW, sy, fText, kColMuted, textdatum_t::middle_right);
  }

  // Automatik: beim Mahlen Gewicht, sonst Timer; Zustandswechsel heben das Antippen auf
  if (snap.scaleDoseMode != lastDoseMode || snap.timerRunning != lastTimerRunning) {
    bigView = BigView::Auto;
    lastDoseMode = snap.scaleDoseMode;
    lastTimerRunning = snap.timerRunning;
  }
  const bool weightKnown = snap.scaleEnabled && !isnan(snap.scaleWeight);
  const bool showDose = snap.scaleDoseMode && !snap.timerRunning;
  bigShowsWeight = weightKnown && (bigView == BigView::Weight || (bigView == BigView::Auto && showDose));

  const int cx = kMargin + kLeftW / 2;
  constexpr int kBaseline = 430;
  if (bigShowsWeight) {
    char num[16];
    snprintf(num, sizeof(num), "%.1f", snap.scaleWeight);
    drawBigNumber(num, "g", cx, kBaseline, kLeftW, snap.timerRunning ? kColRun : kColAccent);
  } else {
    drawBigNumber(formatSeconds(snap.timerMs).c_str(), "s", cx, kBaseline, kLeftW,
                  snap.timerRunning ? kColRun : kColText);
  }
  if (weightKnown) {
    addZone(kMargin, kContentTop + 70, kLeftW, kBaseline - kContentTop - 30, Act::BigToggle);
    text(bigShowsWeight ? "Antippen: Bezugszeit" : "Antippen: Gewicht", cx, kBaseline + 40, fSmall, kColFaint,
         textdatum_t::middle_center);
  }

  // Unter der Zahl: Hinweis beim Mahlen bzw. (ohne Waage) der letzte Bezug
  char buf[48] = "";
  if (bigShowsWeight && snap.scaleDoseMode) {
    snprintf(buf, sizeof(buf), "Kaffee gemahlen");
  } else if (!snap.scaleEnabled && snap.historyCount > 0 && !snap.timerRunning) {
    snprintf(buf, sizeof(buf), "Letzter Bezug %s s", formatSeconds(snap.history[0].durationMs).c_str());
  }
  if (buf[0]) text(buf, cx, kBaseline + 100, fTitle, kColMuted, textdatum_t::middle_center);

  // --- rechte Spalte: Karten -------------------------------------------------------
  int y = kContentTop;
  constexpr int gap = 16;
  if (snap.machineEnabled) y += cardMachine(kRightX, y, kRightW) + gap;
  if (snap.scaleEnabled) y += cardScale(kRightX, y, kRightW) + gap;
  if (!snap.machineEnabled || kContentBottom - y > 320) y += cardMeters(kRightX, y, kRightW) + gap;
  cardHistory(kRightX, y, kRightW, kContentBottom - y);

  const BarButton b[] = {{"TEACH", kColAccent, kColDark, Act::Teach},
                         {"RESET", kColRaised, kColText, Act::Reset},
                         {"MENÜ", kColRaised, kColText, Act::Menu}};
  buttonBar(b, 3);
}

// ---------------------------------------------------------------------------
// Teach-Auswahl, Reset-Menü
// ---------------------------------------------------------------------------

/// Große Kachel mit Symbol, Titel und Untertitel.
void tile(int x, int y, int w, int h, const char* title, const char* sub, uint16_t bg, uint16_t fg, Act act,
          void (*icon)(int, int, int, uint16_t, uint16_t)) {
  canvas.fillSmoothRoundRect(x, y, w, h, kRadius + 4, bg);
  const bool withIcon = icon && h >= 260;
  if (withIcon) icon(x + w / 2, y + h / 2 - 50, 120, fg, bg);
  const int ty = withIcon ? y + h - 96 : y + h / 2 - 18;
  text(title, x + w / 2, ty, fTitle, fg, textdatum_t::middle_center);
  font(fText);
  text(fit(sub, w - 32), x + w / 2, ty + 42, fText, fg, textdatum_t::middle_center);
  addZone(x, y, w, h, act);
}

void drawTeachSelect() {
  text("Was soll gelernt werden?", kMargin, kContentTop + 24, fTitle, kColAccent, textdatum_t::middle_left);
  const int y = kContentTop + 70;
  const int h = kBarY - 24 - y - 50;
  constexpr int gap = 20;
  const int w = (kW - 2 * kMargin - 2 * gap) / 3;
  tile(kMargin, y, w, h, "PUMPE", "Ruhe + ein Bezug", kColAccent, kColDark, Act::LearnPump, iconCup);
  tile(kMargin + w + gap, y, w, h, "MÜHLE", "mahlen lassen", kColRaised, kColText, Act::LearnGrinder, iconGrinder);
  tile(kMargin + 2 * (w + gap), y, w, h, "STÖRGERÄUSCH", "z. B. Milchaufschäumer", kColRaised, kColText,
       Act::LearnNoise, [](int cx, int cy, int s, uint16_t c, uint16_t) { iconNoise(cx, cy, s, c); });
  text("Jede Aufnahme misst zuerst 3 s Ruhe – die Reihenfolge ist egal.", kMargin, kBarY - 40, fText, kColMuted,
       textdatum_t::middle_left);
  const BarButton b[] = {{"ZURÜCK", kColRaised, kColText, Act::Back}};
  buttonBar(b, 1);
}

void drawResetMenu() {
  text("Was soll auf 0?", kMargin, kContentTop + 24, fTitle, kColAccent, textdatum_t::middle_left);
  const int y = kContentTop + 70;
  constexpr int gap = 20;
  const int fullW = kW - 2 * kMargin;
  const int h1 = 200;
  tile(kMargin, y, fullW, h1, "ALLES AUF 0", "Bezugszeit, Gewicht und Timer der Waage", kColAccent, kColDark,
       Act::ResetAll, nullptr);
  const int y2 = y + h1 + gap;
  const int h2 = kBarY - 24 - y2;
  const int w = (fullW - 2 * gap) / 3;
  tile(kMargin, y2, w, h2, "BEZUGSZEIT", "nur hier am Display", kColRaised, kColText, Act::ResetTimer, nullptr);
  tile(kMargin + w + gap, y2, w, h2, "GEWICHT", "Waage tarieren", kColRaised, kColText, Act::ResetTare, nullptr);
  tile(kMargin + 2 * (w + gap), y2, w, h2, "WAAGEN-ZEIT", "Timer der Waage", kColRaised, kColText,
       Act::ResetScale, nullptr);
  const BarButton b[] = {{"ZURÜCK", kColRaised, kColText, Act::Back}};
  buttonBar(b, 1);
}

// ---------------------------------------------------------------------------
// Teach
// ---------------------------------------------------------------------------
const char* teachTitle(TeachMode m) {
  switch (m) {
    case TeachMode::Pump:    return "Teach: Pumpe";
    case TeachMode::Noise:   return "Teach: Störgeräusch";
    case TeachMode::Grinder: return "Teach: Mühle";
  }
  return "Teach";
}

void drawTeach() {
  const bool done = snap.teachPhase == TeachPhase::Done;
  const int x = kMargin, w = kW - 2 * kMargin;

  if (!done) {
    text(teachTitle(snap.teachMode), x, kContentTop + 24, fTitle, kColAccent, textdatum_t::middle_left);
    card(x, kContentTop + 60, w, 190);
    font(fTitle);
    canvas.setTextColor(kColText);
    drawWrapped(snap.teachInstruction, x + 32, kContentTop + 88, w - 64, 46, kContentTop + 240);

    // Fortschritt
    text("Fortschritt", x, 372, fBold, kColMuted, textdatum_t::middle_left);
    bar(x + 200, 360, w - 200, 24, snap.teachProgress, -1.0f, kColAccent);

    // Mikrofonpegel -90..0 dBFS; Marke = Auslöseschwelle für "Pumpe läuft"
    const bool showBg = snap.teachPhase == TeachPhase::WaitPump || snap.teachPhase == TeachPhase::RecordPump;
    const float trigger = snap.teachBgDb + cfg::kTeachPumpTriggerDb;
    auto norm = [](float db) { return (db + 90.0f) / 90.0f; };
    text("Pegel", x, 430, fBold, kColMuted, textdatum_t::middle_left);
    bar(x + 200, 416, w - 200, 28, norm(snap.teachLiveDb), showBg ? norm(trigger) : -1.0f,
        showBg && snap.teachLiveDb >= trigger ? kColOk : kColAccent);

    char buf[80];
    if (snap.teachPhase == TeachPhase::RecordPump) {
      snprintf(buf, sizeof(buf), "Aufnahme %.1f s   ·   Pegel %.1f dB", snap.teachRecordedMs / 1000.0f,
               snap.teachLiveDb);
    } else if (showBg) {
      snprintf(buf, sizeof(buf), "Pegel %.1f dB   ·   Hintergrund %.1f dB", snap.teachLiveDb, snap.teachBgDb);
    } else {
      snprintf(buf, sizeof(buf), "Pegel %.1f dB", snap.teachLiveDb);
    }
    text(buf, x + 200, 486, fText, kColMuted, textdatum_t::middle_left);
  } else {
    // --- Ergebnis ---------------------------------------------------------------
    const TeachResult& r = snap.teachResult;
    const char* title;
    uint16_t col;
    switch (r.quality) {
      case TeachQuality::Ok:      title = "Aufnahme OK";             col = kColOk;   break;
      case TeachQuality::Warning: title = "OK mit Einschränkungen"; col = kColWarn; break;
      default:                    title = "Nicht verwendbar";        col = kColErr;  break;
    }
    const int by = kContentTop + 8;
    canvas.fillSmoothRoundRect(x, by, w, 72, kRadius, col);
    text(title, x + 28, by + 36, fTitle, kColDark, textdatum_t::middle_left);
    char score[24];
    snprintf(score, sizeof(score), "%d / 100", r.score);
    text(score, x + w - 28, by + 36, fTitle, kColDark, textdatum_t::middle_right);

    // Begründungen
    card(x, by + 88, w, kBarY - 24 - (by + 88));
    font(fText);
    canvas.setTextColor(kColText);
    int y = by + 112;
    const int maxY = kBarY - 40;
    for (uint8_t i = 0; i < r.messageCount && y < maxY - 34; ++i) {
      canvas.fillSmoothCircle(x + 34, y + 16, 6, col);
      y = drawWrapped(r.messages[i], x + 56, y, w - 88, 34, maxY) + 10;
    }
  }

  // Buttons je nach Phase (Logik wie beim CoreS3)
  const bool usable = done && snap.teachResult.quality != TeachQuality::Error;
  const bool pumpMode = snap.teachMode == TeachMode::Pump;
  const bool grinderMode = snap.teachMode == TeachMode::Grinder;
  const bool learned = snap.profileValid && !snap.profileDefault;
  BarButton b[4];
  int n = 0;
  if (snap.teachPhase == TeachPhase::RecordPump) b[n++] = {"FERTIG", kColOk, kColDark, Act::TeachFinish};
  if (usable && !(grinderMode && snap.grinderCount >= cfg::kMaxGrinders)) {
    const char* label = pumpMode && learned                   ? "ERSETZEN"
                        : grinderMode && snap.grinderCount > 0 ? "NEUE MÜHLE"
                                                                : "SPEICHERN";
    b[n++] = {label, kColOk, kColDark, Act::TeachSave};
  }
  const bool canAdd = usable && (pumpMode ? learned : grinderMode ? snap.grinderCount > 0 : snap.noiseCount > 0);
  if (canAdd) b[n++] = {"ERGÄNZEN", kColAccent, kColDark, Act::TeachAdd};
  if (done && !canAdd) b[n++] = {"WIEDERHOLEN", kColRaised, kColText, Act::TeachRetry};
  b[n++] = {done ? "VERWERFEN" : "ABBRECHEN", kColErr, kColText, Act::TeachCancel};
  buttonBar(b, n);
}

// ---------------------------------------------------------------------------
// Menü: Reiter links, Einträge rechts
// ---------------------------------------------------------------------------
constexpr int kSideW = 300;
constexpr int kPaneX = kMargin + kSideW + 24;
constexpr int kPaneW = kW - kMargin - kPaneX;
constexpr int kPaneTop = kContentTop + 64;   ///< unter der Überschrift
constexpr int kPaneBottom = kH - 16;
constexpr int kRowH = 92;

void drawSidebar() {
  const int x = kMargin, y0 = kContentTop;
  constexpr int itemH = 74, gap = 8;
  for (int i = 0; i < static_cast<int>(Tab::Count); ++i) {
    const Tab t = static_cast<Tab>(i);
    const int y = y0 + i * (itemH + gap);
    const bool sel = t == tab;
    canvas.fillSmoothRoundRect(x, y, kSideW, itemH, kRadius, sel ? kColRaised : kColCard);
    if (sel) canvas.fillSmoothRoundRect(x, y + 14, 6, itemH - 28, 3, kColAccent);
    text(tabLabel(t), x + 28, y + itemH / 2, sel ? fTitle : fText, sel ? kColText : kColMuted,
         textdatum_t::middle_left);
    addZone(x, y, kSideW, itemH, Act::Tab, i);
  }
  button(x, kH - 16 - kBarH, kSideW, kBarH, "ZURÜCK", kColAccent, kColDark, Act::Back, 0, &fTitle);
}

/// Zeile mit Bezeichnung + Hinweis links, Bedienelementen rechts.
void drawItemRow(SetItem it, int y) {
  const int x = kPaneX, w = kPaneW;
  card(x, y, w, kRowH - 10);
  const int cy = y + (kRowH - 10) / 2;
  int right = x + w - 18;  // Bedienelemente von rechts nach links

  constexpr int ctlH = 60;
  const int ctlY = cy - ctlH / 2;
  // Aktion (Löschen, Suchen, Koppeln …)
  if (hasAction(it)) {
    const bool conf = confirming(it);
    constexpr int aw = 170;
    right -= aw;
    const uint16_t bg = conf ? kColErr : isHarmless(it) ? kColAccent : kColRaised;
    const uint16_t fg = conf || !isHarmless(it) ? (conf ? kColText : kColErr) : kColDark;
    button(right, ctlY, aw, ctlH, conf ? "SICHER?" : actionLabel(it), bg, fg, Act::ItemAction,
           static_cast<int>(it));
    right -= 16;
  }
  // Wert: Schalter oder -/+ mit Anzeige
  const String value = itemValue(it);
  if (isToggle(it)) {
    right -= 96;
    toggleSwitch(right, cy - 26, toggleState(it));
    addZone(right - 20, y, 96 + 40, kRowH - 10, Act::ItemToggle, static_cast<int>(it));
    // Zustandstext (z. B. "verbunden") links neben dem Schalter
    if (value != "an" && value != "aus") {
      font(fText);
      const String v = fit(value, 220);
      right -= 16;
      text(v, right, cy, fText, kColAccent, textdatum_t::middle_right);
      right -= canvas.textWidth(v);
    }
  } else if (hasValue(it)) {
    constexpr int bw = 68;
    const int vw = hasAction(it) ? 210 : 290;  // mit Aktions-Button bleibt Platz für die Beschriftung
    right -= bw;
    button(right, ctlY, bw, ctlH, "+", kColRaised, kColText, Act::ItemPlus, static_cast<int>(it), &fTitle);
    right -= vw;
    font(fBold);
    text(fit(value, vw - 12), right + vw / 2, cy, fBold, kColAccent, textdatum_t::middle_center);
    right -= bw;
    button(right, ctlY, bw, ctlH, "–", kColRaised, kColText, Act::ItemMinus, static_cast<int>(it), &fTitle);
  } else {
    font(fBold);
    const String v = fit(value, 300);
    text(v, right, cy, fBold, kColAccent, textdatum_t::middle_right);
    right -= canvas.textWidth(v);
  }

  // Bezeichnung: ausführlich, wenn Platz ist
  const int labelW = right - x - 40;
  font(fBold);
  const char* label = canvas.textWidth(itemLabelLong(it)) <= labelW ? itemLabelLong(it) : itemLabel(it);
  text(fit(label, labelW), x + 24, cy - 15, fBold, kColText, textdatum_t::middle_left);
  font(fSmall);
  text(fit(itemHint(it), labelW), x + 24, cy + 19, fSmall, kColMuted, textdatum_t::middle_left);
}

/// Zusätzliche Zeile im Reiter "Gerät": Display um 180° drehen.
void drawRotateRow(int y) {
  const int x = kPaneX, w = kPaneW;
  card(x, y, w, kRowH - 10);
  const int cy = y + (kRowH - 10) / 2;
  button(x + w - 18 - 170, cy - 30, 170, 60, "DREHEN", kColAccent, kColDark, Act::Rotate);
  text("Display drehen", x + 24, cy - 15, fBold, kColText, textdatum_t::middle_left);
  text("Anzeige um 180° drehen (Tab5 andersherum aufgestellt)", x + 24, cy + 19, fSmall, kColMuted,
       textdatum_t::middle_left);
}

/// Übersicht: Netzwerk, Profil, KI, Firmware (nur Anzeige).
int drawOverview(int y) {
  char buf[96];
  const int x = kPaneX, w = kPaneW;
  struct Line { const char* label; String value; uint16_t col; };
  Line lines[12];
  int n = 0;
  lines[n++] = {"WLAN",
                net::apActive() ? "Access-Point " + net::networkName()
                                : (net::connected() ? net::networkName() : String("verbinde …")),
                net::connected() ? kColOk : kColWarn};
  lines[n++] = {"Webseite", "http://" + net::ip() + "   ·   http://coffeetimer.local", kColText};
  snprintf(buf, sizeof(buf), "%u: %s%s", snap.activeSlot + 1, snap.profileName,
           snap.profileDefault ? " (Standard)" : "");
  lines[n++] = {"Profil", buf, snap.profileDefault ? kColWarn : kColOk};
  if (snap.profileDefault) {
    lines[n++] = {"Pumpe", "Standard (ohne Teach)", kColWarn};
  } else {
    snprintf(buf, sizeof(buf), "%u Aufnahme(n), Qualität %.0f", snap.profileRecordings, snap.profileQuality);
    lines[n++] = {"Pumpe", buf, kColText};
  }
  if (snap.clsReady) {
    snprintf(buf, sizeof(buf), "%u Klassen, %.0f %% richtig erkannt", snap.clsClasses, snap.clsAccuracy * 100.0f);
    lines[n++] = {"KI", buf, kColOk};
  } else {
    lines[n++] = {"KI", "noch nicht trainiert", kColWarn};
  }
  snprintf(buf, sizeof(buf), "%u Mühle(n), %u Störgeräusch(e)", snap.grinderCount, snap.noiseCount);
  lines[n++] = {"Gelernt", buf, kColText};
  snprintf(buf, sizeof(buf), "Verstärkung %ux%s", snap.micGain, snap.clipRatio > 0.001f ? "  –  ÜBERSTEUERT!" : "");
  lines[n++] = {"Mikrofon", buf, snap.clipRatio > 0.001f ? kColErr : kColText};
  snprintf(buf, sizeof(buf), "Pegel-Schwelle %.0f %%   ·   Ein %u ms   ·   Aus %u ms",
           snap.settings.levelThreshold * 100.0f, snap.settings.onDelayMs, snap.settings.offDelayMs);
  lines[n++] = {"Erkennung", buf, kColText};
  lines[n++] = {"Vibration", snap.vibAvailable ? "Sensor bereit" : "kein Sensor", kColText};
  lines[n++] = {"Firmware", cfg::kFirmwareVersion, kColMuted};

  constexpr int lineH = 52;
  const int h = 24 + n * lineH;
  card(x, y, w, h);
  for (int i = 0; i < n; ++i) {
    const int cy = y + 12 + lineH / 2 + i * lineH;
    if (i) canvas.drawFastHLine(x + 24, cy - lineH / 2, w - 48, kColLine);
    text(lines[i].label, x + 24, cy, fBold, kColMuted, textdatum_t::middle_left);
    font(fText);
    text(fit(lines[i].value, w - 260), x + 230, cy, fText, lines[i].col, textdatum_t::middle_left);
  }
  return h;
}

void drawMenu() {
  drawSidebar();
  text(tabLabel(tab), kPaneX, kContentTop + 24, fTitle, kColAccent, textdatum_t::middle_left);

  // Liste mit Verschiebung, auf den Bereich unter der Überschrift begrenzt
  const int viewH = kPaneBottom - kPaneTop;
  menuScroll = constrain(menuScroll, 0, std::max(0, menuContentH - viewH));
  canvas.setClipRect(kPaneX, kPaneTop, kPaneW, viewH);
  clipTop = kPaneTop;
  clipBottom = kPaneBottom;
  int y = kPaneTop - menuScroll;
  if (tab == Tab::Overview) {
    y += drawOverview(y);
  } else {
    SetItem items[kMaxSetItems];
    const int n = buildItems(items, tabGroup(tab));
    for (int i = 0; i < n; ++i, y += kRowH) drawItemRow(items[i], y);
    if (tab == Tab::Device) {
      drawRotateRow(y);
      y += kRowH;
    }
  }
  menuContentH = y + menuScroll - kPaneTop;
  canvas.clearClipRect();
  clipTop = 0;
  clipBottom = kH;

  // Hinweis, dass die Liste weitergeht
  if (menuContentH > viewH) {
    const int trackH = viewH - 20;
    const int thumbH = std::max(40, trackH * viewH / menuContentH);
    const int thumbY = kPaneTop + 10 + (trackH - thumbH) * menuScroll / std::max(1, menuContentH - viewH);
    canvas.fillSmoothRoundRect(kW - 12, thumbY, 6, thumbH, 3, kColFaint);
  }
}

// ---------------------------------------------------------------------------
// Touch
// ---------------------------------------------------------------------------
void handleAct(const Zone& z) {
  const SetItem it = static_cast<SetItem>(z.arg);
  switch (z.act) {
    case Act::Teach: screen = Screen::TeachSelect; break;
    case Act::Reset:
      // Mit Waage: Auswahl, was auf 0 gesetzt wird; ohne Waage sofort den Timer
      if (snap.scaleConnected) screen = Screen::ResetMenu;
      else app().cmdResetTimer();
      break;
    case Act::Menu:
      screen = Screen::Menu;
      menuScroll = 0;
      break;
    case Act::Back:
      if (screen == Screen::Menu) app().flushSettings();  // Änderungen beim Verlassen sofort sichern
      screen = Screen::Main;
      break;
    case Act::BigToggle: bigView = bigShowsWeight ? BigView::Timer : BigView::Weight; break;
    case Act::LearnPump:    app().cmdStartTeach(TeachMode::Pump);    screen = Screen::Teach; break;
    case Act::LearnGrinder: app().cmdStartTeach(TeachMode::Grinder); screen = Screen::Teach; break;
    case Act::LearnNoise:   app().cmdStartTeach(TeachMode::Noise);   screen = Screen::Teach; break;
    case Act::ResetAll:   app().cmdResetTimer();      screen = Screen::Main; break;
    case Act::ResetTimer: app().cmdResetTimer(false); screen = Screen::Main; break;
    case Act::ResetTare:  scale::tare();              screen = Screen::Main; break;
    case Act::ResetScale:
      scale::timerStop();
      scale::timerReset();
      screen = Screen::Main;
      break;
    case Act::TeachFinish: app().cmdFinishTeach(); break;
    case Act::TeachSave:   if (app().cmdSaveTeach(false)) screen = Screen::Main; break;
    case Act::TeachAdd:    if (app().cmdSaveTeach(true)) screen = Screen::Main; break;
    case Act::TeachRetry:  app().cmdStartTeach(snap.teachMode); break;
    case Act::TeachCancel:
      app().cmdCancelTeach();
      screen = Screen::Main;
      break;
    case Act::Tab:
      tab = static_cast<Tab>(z.arg);
      menuScroll = 0;
      clearConfirm();
      break;
    case Act::ItemMinus:  adjustItem(it, -1); break;
    case Act::ItemPlus:   adjustItem(it, +1); break;
    case Act::ItemToggle: adjustItem(it, toggleState(it) > 0 ? -1 : +1); break;
    case Act::ItemAction: pressAction(it); break;
    case Act::Rotate:
      rotation = rotation == 1 ? 3 : 1;
      M5.Display.setRotation(rotation);
      uiPrefs.putUChar("rot", rotation);
      break;
    case Act::None: break;
  }
}

void handleTouch() {
  const auto t = M5.Touch.getDetail();
  if (t.wasPressed()) {
    if (power() != Power::Awake) swallowTouch = true;  // erste Berührung weckt nur
    wake();
  }
  if (swallowTouch) {
    if (!t.isPressed()) swallowTouch = false;
    return;
  }
  // Menü-Liste mit dem Finger verschieben
  if (screen == Screen::Menu && t.isDragging() && t.base_x >= kPaneX) {
    menuScroll -= t.deltaY();
    return;
  }
  if (!t.wasClicked()) return;
  // Letzte passende Fläche gewinnt (später gezeichnet = oben)
  for (size_t i = zoneCount; i-- > 0;) {
    const Zone& z = zones[i];
    if (t.x >= z.x && t.x < z.x + z.w && t.y >= z.y && t.y < z.y + z.h) {
      handleAct(z);
      lastDrawMs = 0;  // sofort neu zeichnen
      return;
    }
  }
}

void beginFrame() {
  zoneCount = 0;
  canvas.fillScreen(kColBg);
  drawHeader();
}

}  // namespace

namespace ui {

void begin() {
  uiPrefs.begin("uitab5", false);
  rotation = uiPrefs.getUChar("rot", 1) == 3 ? 3 : 1;
  M5.Display.setRotation(rotation);  // quer: 1280x720
  beginPower();

  fSmall.load(fonts_tab5::small());
  fText.load(fonts_tab5::text());
  fBold.load(fonts_tab5::bold());
  fTitle.load(fonts_tab5::title());
  fValue.load(fonts_tab5::value());
  fHuge.load(fonts_tab5::huge());
  fBig.load(fonts_tab5::big());
  for (char c = '0'; c <= '9'; ++c) {
    canvas.setFont(&fHuge.font);
    hugeDigitW = std::max(hugeDigitW, (int)canvas.textWidth(String(c)));
    canvas.setFont(&fBig.font);
    bigDigitW = std::max(bigDigitW, (int)canvas.textWidth(String(c)));
  }

  canvas.setColorDepth(16);
  canvas.setPsram(true);
  if (!canvas.createSprite(kW, kH)) Serial.println("[ui] Zeichenpuffer konnte nicht angelegt werden");
  Serial.printf("[ui] Tab5 %dx%d, Rotation %u\n", M5.Display.width(), M5.Display.height(), rotation);
}

void loop() {
  handleTouch();

  const uint32_t now = millis();
  const uint32_t interval = power() == Power::Awake ? kDrawIntervalMs : cfg::kDisplayDimIntervalMs;
  if (lastDrawMs && now - lastDrawMs < interval) return;
  lastDrawMs = now;

  app().snapshot(snap);
  updatePower();
  if (power() == Power::Off) return;

  // Teach-Modus wurde ggf. über die Webseite gestartet/beendet -> Screen folgen.
  if (snap.teachPhase != TeachPhase::Idle) {
    screen = Screen::Teach;
  } else if (screen == Screen::Teach) {
    screen = Screen::Main;
  }

  beginFrame();
  switch (screen) {
    case Screen::Main:        drawMain(); break;
    case Screen::TeachSelect: drawTeachSelect(); break;
    case Screen::Teach:       drawTeach(); break;
    case Screen::Menu:        drawMenu(); break;
    case Screen::ResetMenu:   drawResetMenu(); break;
  }
  const uint32_t drawn = millis();
  canvas.pushSprite(0, 0);

  // Diagnose: Zeichen- und Übertragungsdauer gelegentlich ausgeben
  static uint32_t lastLog = 0;
  if (now - lastLog > 30000) {
    lastLog = now;
    Serial.printf("[ui] Bild: zeichnen %lu ms, übertragen %lu ms\n", (unsigned long)(drawn - now),
                  (unsigned long)(millis() - drawn));
  }
}

void showUpdateProgress(int percent, const char* title) {
  static int lastPercent = -2;
  if (percent == lastPercent && percent >= 0 && percent < 100) return;
  lastPercent = percent;
  wake();

  beginFrame();
  text(title, kW / 2, 250, fTitle, percent < 0 ? kColErr : kColAccent, textdatum_t::middle_center);
  if (percent >= 0) {
    bar(160, 320, kW - 320, 32, percent / 100.0f, -1.0f, kColAccent);
    char buf[8];
    snprintf(buf, sizeof(buf), "%d %%", percent);
    text(buf, kW / 2, 420, fValue, kColText, textdatum_t::middle_center);
    text("Bitte nicht ausschalten", kW / 2, 500, fText, kColMuted, textdatum_t::middle_center);
  }
  canvas.pushSprite(0, 0);
}

}  // namespace ui

#endif  // COFFEE_TAB5
