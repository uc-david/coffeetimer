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
 * komplett übertragen. Der Sprite liegt hochkant wie das Panel (720x1280) und ist
 * selbst gedreht; beim Übertragen ist das Display ungedreht, so dass M5GFX Zeile
 * für Zeile kopiert statt jedes Pixel einzeln zu drehen (sonst >1 s pro Bild,
 * und in der Zeit wird der Touch nicht abgefragt). Touch-Flächen werden beim Zeichnen registriert, so dass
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
/// Farbschema. Alle Farben kommen aus C, umschaltbar im Menü (Reiter "Gerät").
struct Palette {
  const char* name;
  uint16_t bg, card, raised, line;  ///< Hintergrund, Karten, erhabene Flächen, Linien
  uint16_t text, muted, faint;      ///< Schrift: normal, gedämpft, schwach
  uint16_t accent, run, ok, warn, err;
  uint16_t dark;                    ///< Schrift auf farbigen Flächen (accent, ok, err …)
  uint16_t flow;                    ///< Durchfluss in der Brühkurve
};
const Palette kThemes[] = {
    {"Espresso", rgb(27, 20, 17), rgb(42, 32, 27), rgb(56, 43, 36), rgb(74, 58, 48),
     rgb(243, 235, 228), rgb(179, 161, 151), rgb(120, 104, 95),
     rgb(224, 164, 88), rgb(255, 179, 71), rgb(95, 191, 119), rgb(230, 180, 80), rgb(229, 96, 90),
     rgb(42, 26, 10), rgb(110, 190, 230)},
    {"Nacht", rgb(13, 16, 22), rgb(24, 29, 38), rgb(36, 43, 55), rgb(52, 61, 76),
     rgb(232, 237, 245), rgb(150, 162, 180), rgb(96, 108, 126),
     rgb(96, 165, 250), rgb(251, 146, 60), rgb(74, 222, 128), rgb(250, 204, 21), rgb(248, 113, 113),
     rgb(10, 18, 32), rgb(45, 212, 191)},
    {"Hell", rgb(242, 238, 233), rgb(255, 255, 255), rgb(228, 221, 212), rgb(212, 202, 191),
     rgb(38, 28, 22), rgb(108, 94, 84), rgb(158, 144, 134),
     rgb(168, 98, 26), rgb(214, 110, 0), rgb(30, 135, 70), rgb(176, 118, 0), rgb(196, 48, 44),
     rgb(255, 255, 255), rgb(0, 122, 168)},
    {"Kontrast", rgb(0, 0, 0), rgb(22, 22, 22), rgb(44, 44, 44), rgb(80, 80, 80),
     rgb(255, 255, 255), rgb(200, 200, 200), rgb(140, 140, 140),
     rgb(255, 204, 0), rgb(255, 140, 0), rgb(0, 224, 110), rgb(255, 204, 0), rgb(255, 72, 72),
     rgb(0, 0, 0), rgb(0, 200, 255)},
};
constexpr uint8_t kThemeCount = sizeof(kThemes) / sizeof(kThemes[0]);
uint8_t theme = 0;
Palette C = kThemes[0];

/// Panel (nativ hochkant); der Zeichenpuffer hat immer diese Größe.
constexpr int kPanelW = 720;
constexpr int kPanelH = 1280;
constexpr int kHeaderH = 64;
constexpr int kMargin = 24;
constexpr int kBarH = 88;
constexpr int kRadius = 16;
constexpr int kContentTop = kHeaderH + 20;
constexpr int kSideW = 300;    ///< Menü quer: Reiterspalte links
constexpr int kTabH = 64;      ///< Menü hochkant: Reiter oben (zwei Reihen)

// Layout: hängt von der Ausrichtung ab (applyLayout). Quer 1280x720, hochkant 720x1280.
bool portrait = false;
int scrW = 1280, scrH = 720;
int barY = 616;            ///< Button-Leiste unten
int contentBottom = 596;   ///< Unterkante des Inhalts über der Button-Leiste
int leftW = 800;           ///< Hauptseite quer: linke Spalte (Timer)
int rightX = 848, rightW = 408;  ///< Hauptseite: Kartenspalte (hochkant volle Breite)
int paneX = 348, paneW = 908;    ///< Menü: Liste
int paneTop = 148, paneBottom = 704;
int rowH = 92;             ///< Menü: Zeilenhöhe

void applyLayout(uint8_t rot) {
  portrait = (rot & 1) == 0;
  scrW = portrait ? kPanelW : kPanelH;
  scrH = portrait ? kPanelH : kPanelW;
  barY = scrH - 16 - kBarH;
  contentBottom = barY - 20;
  leftW = portrait ? scrW - 2 * kMargin : 800;
  rightX = portrait ? kMargin : kMargin + leftW + 24;
  rightW = scrW - kMargin - rightX;
  if (portrait) {
    // Reiter in zwei Reihen oben, Liste darunter, ZURÜCK als Leiste unten
    paneX = kMargin;
    paneTop = kContentTop + 2 * kTabH + 8 + 20;
    paneBottom = barY - 16;
    rowH = 150;  // Bezeichnung oben, Bedienelemente darunter
  } else {
    paneX = kMargin + kSideW + 24;
    paneTop = kContentTop + 64;  // unter der Überschrift
    paneBottom = scrH - 16;
    rowH = 92;
  }
  paneW = scrW - kMargin - paneX;
}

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
  Tab, ItemMinus, ItemPlus, ItemToggle, ItemAction, Rotate, Theme,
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
int clipTop = 0, clipBottom = scrH;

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
uint8_t rotation = 3;  ///< 3 = quer (Standard), 1 = quer gedreht, 0/2 = hochkant

/// Reihenfolge beim Umschalten der Ausrichtung im Menü.
constexpr uint8_t kRotationOrder[] = {3, 1, 0, 2};
const char* rotationLabel(uint8_t r) {
  switch (r) {
    case 1:  return "Quer, gedreht";
    case 0:  return "Hochkant";
    case 2:  return "Hochkant, gedreht";
    default: return "Quer";
  }
}

/// Finger darf sich so weit bewegen und es zählt trotzdem als Antippen. M5Unified
/// wertet schon 8 Pixel als Wischen – auf dem großen Display verrutscht ein
/// Finger beim Tippen leicht weiter, und das Tippen ging verloren.
constexpr int kTapSlop = 40;

/// Touch-Ereignisse seit der letzten Auswertung. Ein Bild braucht einige hundert
/// Millisekunden; damit ein kurzes Antippen in der Zeit nicht verloren geht, wird
/// der Touch auch während des Zeichnens abgefragt (pollTouch) und hier gesammelt.
struct TouchLatch {
  bool pressed = false;    ///< Finger aufgesetzt
  bool clicked = false;    ///< angetippt und losgelassen, an (x, y)
  int16_t x = 0, y = 0;
  int dragDy = 0;          ///< senkrechte Wischbewegung (Summe)
  int16_t dragX = -1, dragY = -1;  ///< wo die Wischbewegung begann
};
TouchLatch touchLatch;
uint32_t lastTouchPollMs = 0;

/// Laufende Berührung: Startpunkt und ob der Finger weiter als kTapSlop gewandert ist.
int16_t gestureX = 0, gestureY = 0;
bool gestureMoved = false;

/// Aktuellen Touch-Zustand von M5.Touch übernehmen. Antippen erkennen wir selbst
/// (Loslassen nahe am Startpunkt, egal wie lange), Wischen ist bei M5Unified
/// "flick" (schnell) oder "drag" (nach dem Halten) – beides verschiebt Listen.
void latchTouch() {
  const auto t = M5.Touch.getDetail();
  if (t.wasPressed()) {
    touchLatch.pressed = true;
    gestureX = t.x;
    gestureY = t.y;
    gestureMoved = false;
  }
  if (t.isPressed()) {
    if (abs(t.x - gestureX) > kTapSlop || abs(t.y - gestureY) > kTapSlop) gestureMoved = true;
    if (t.isFlicking() || t.isDragging()) {
      touchLatch.dragDy += t.deltaY();
      touchLatch.dragX = gestureX;
      touchLatch.dragY = gestureY;
    }
  }
  if (t.wasReleased() && !gestureMoved) {
    touchLatch.clicked = true;
    touchLatch.x = gestureX;  // Startpunkt: dort hat der Finger getroffen
    touchLatch.y = gestureY;
  }
}

/// Touch zwischendurch abfragen (beim Zeichnen), höchstens alle 15 ms.
void pollTouch() {
  const uint32_t now = millis();
  if (now - lastTouchPollMs < 15) return;
  lastTouchPollMs = now;
  M5.Touch.update(now);
  latchTouch();
}

/// Sprite unverändert ins Bildspeicher-Panel kopieren (siehe Dateikopf).
void pushFrame() {
  pollTouch();  // nicht während der Übertragung: da ist das Display ungedreht
  M5.Display.setRotation(0);
  canvas.pushSprite(0, 0);
  M5.Display.setRotation(rotation);  // Touch-Koordinaten folgen der Display-Drehung
  pollTouch();
}

/// Drehung für Display (Touch), Sprite (Zeichnen) und Layout gemeinsam setzen.
void applyRotation() {
  M5.Display.setRotation(rotation);
  canvas.setRotation(rotation);
  applyLayout(rotation);
}

void applyTheme() { C = kThemes[theme < kThemeCount ? theme : 0]; }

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
  pollTouch();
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

void card(int x, int y, int w, int h, uint16_t col = C.card) { canvas.fillSmoothRoundRect(x, y, w, h, kRadius, col); }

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
  const int w = (scrW - 2 * kMargin - (n - 1) * gap) / n;
  for (int i = 0; i < n; ++i) {
    button(kMargin + i * (w + gap), barY, w, kBarH, b[i].label, b[i].bg, b[i].fg, b[i].act, 0, &fTitle);
  }
}

/// Balken mit optionaler Schwellenmarke (value/threshold 0..1, threshold < 0 = keine).
void bar(int x, int y, int w, int h, float value, float threshold, uint16_t fill) {
  canvas.fillSmoothRoundRect(x, y, w, h, h / 2, C.line);
  const int fw = static_cast<int>(constrain(value, 0.0f, 1.0f) * w);
  if (fw >= h) canvas.fillSmoothRoundRect(x, y, fw, h, h / 2, fill);
  else if (fw > 0) canvas.fillSmoothCircle(x + h / 2, y + h / 2, h / 2, fill);
  if (threshold >= 0.0f) {
    const int tx = x + static_cast<int>(constrain(threshold, 0.0f, 1.0f) * (w - 4));
    canvas.fillSmoothRoundRect(tx, y - 5, 4, h + 10, 2, C.text);
  }
}

/// Ein/Aus-Schalter (state -1 = unbekannt).
void toggleSwitch(int x, int y, int state) {
  constexpr int w = 96, h = 52;
  const bool on = state > 0;
  canvas.fillSmoothRoundRect(x, y, w, h, h / 2, on ? C.ok : C.line);
  const int r = h / 2 - 6;
  const int cx = on ? x + w - h / 2 : x + h / 2;
  canvas.fillSmoothCircle(cx, y + h / 2, r, state < 0 ? C.faint : C.text);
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

/// WLAN-Stärke als drei Balken (level 0..3).
void iconWifi(int x, int bottom, int level, uint16_t col) {
  for (int i = 0; i < 3; ++i) {
    const int h = 10 + i * 8;
    canvas.fillSmoothRoundRect(x + i * 11, bottom - h, 7, h, 3, i < level ? col : C.line);
  }
}

/// Akku mit Füllstand; rechtsbündig an right. @return linke Kante
int drawBattery(int right, int cy) {
  const int lvl = battery::level();
  char txt[16];
  if (lvl >= 0) snprintf(txt, sizeof(txt), "%d %%", lvl);
  else snprintf(txt, sizeof(txt), "– %%");
  font(fBold);
  const int tw = canvas.textWidth(txt);
  text(txt, right, cy, fBold, C.text, textdatum_t::middle_right);
  constexpr int bw = 44, bh = 22;
  const int bx = right - tw - 12 - bw - 4;
  const int by = cy - bh / 2;
  const uint16_t col = lvl < 0 ? C.muted : (lvl > 50 ? C.ok : (lvl > 20 ? C.warn : C.err));
  canvas.fillSmoothRoundRect(bx, by, bw, bh, 5, C.muted);
  canvas.fillSmoothRoundRect(bx + 2, by + 2, bw - 4, bh - 4, 4, C.card);
  canvas.fillSmoothRoundRect(bx + bw + 1, cy - 5, 4, 10, 2, C.muted);
  if (lvl > 0) canvas.fillSmoothRoundRect(bx + 4, by + 4, std::max(4, (bw - 8) * lvl / 100), bh - 8, 2, col);
  if (battery::charging()) {
    const int mx = bx + bw / 2;
    canvas.fillTriangle(mx + 3, by - 3, mx - 7, cy + 2, mx, cy + 2, C.accent);
    canvas.fillTriangle(mx - 3, by + bh + 3, mx + 7, cy - 2, mx, cy - 2, C.accent);
  }
  return bx;
}

/// Kleines Status-Etikett (z. B. "Waage"); rechtsbündig an right. @return linke Kante
int chip(int right, int cy, const char* label, uint16_t dot) {
  font(fSmall);
  const int w = canvas.textWidth(label) + 44;
  const int x = right - w;
  canvas.fillSmoothRoundRect(x, cy - 17, w, 34, 17, C.raised);
  canvas.fillSmoothCircle(x + 18, cy, 6, dot);
  text(label, x + 32, cy, fSmall, C.text, textdatum_t::middle_left);
  return x;
}

void drawHeader() {
  canvas.fillRect(0, 0, scrW, kHeaderH, C.card);
  const int cy = kHeaderH / 2;
  char clock[24];
  datetime::format(clock, sizeof(clock));
  iconCup(kMargin + 18, cy + 2, 40, C.accent, C.card);
  text(clock[0] ? clock : "Coffee Timer", kMargin + 52, cy, fTitle, C.accent, textdatum_t::middle_left);

  int right = drawBattery(scrW - kMargin, cy) - 28;
  // WLAN
  String netTxt;
  uint16_t col = C.muted;
  int level = 0;
  if (net::connected()) {
    netTxt = net::ip();
    col = C.ok;
    level = 3;
  } else if (net::apActive()) {
    netTxt = "AP " + net::ip();
    col = C.warn;
    level = 2;
  } else {
    netTxt = "WLAN …";
  }
  if (!portrait) {  // hochkant fehlt der Platz, die IP steht in der Übersicht
    text(netTxt, right, cy, fBold, col, textdatum_t::middle_right);
    font(fBold);
    right -= canvas.textWidth(netTxt) + 12;
  }
  iconWifi(right - 30, cy + 14, level, col);
  right -= 30 + 24;
  // Bluetooth-Geräte
  if (snap.machineEnabled) {
    right = chip(right, cy, "Maschine", snap.machineConnected ? C.ok : C.faint) - 12;
  }
  if (snap.scaleEnabled) {
    right = chip(right, cy, "Waage", snap.scaleConnected ? C.ok : C.faint) - 12;
  }
}

/**
 * Große Zahl (Timer bzw. Gewicht) mit fester Ziffernbreite. Passt sie nicht in
 * maxW (oder compact), kommt die kleinere Ziffernschrift (scharf) und erst danach Skalierung.
 * Einheit klein dahinter.
 */
void drawBigNumber(const char* num, const char* unit, int cx, int baseline, int maxW, uint16_t col,
                   bool compact = false) {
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
  if (compact || numW + unitW > maxW) {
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
  text(unit, x + 16, baseline, fValue, C.muted, textdatum_t::baseline_left);
}

// ---------------------------------------------------------------------------
// Hauptseite
// ---------------------------------------------------------------------------

void statusLine(const char*& txt, uint16_t& col) {
  if (!snap.lastSaveOk) {
    txt = "Speichern fehlgeschlagen!";
    col = C.err;
  } else if (snap.pumpRunning) {
    txt = snap.shotFromMachine && snap.machine.backflush ? "Rückspülen" : "Pumpe läuft";
    col = C.run;
  } else if (snap.grinderOn) {
    static char grindTxt[GrinderProfile::kNameLen + 8];
    const bool named = snap.grinderActive >= 0 && snap.grinderActive < snap.grinderCount;
    snprintf(grindTxt, sizeof(grindTxt), "%s läuft", named ? snap.grinderNames[snap.grinderActive] : "Mühle");
    txt = grindTxt;
    col = C.accent;
  } else if (snap.detector.rejected) {
    txt = "Störgeräusch – ignoriert";
    col = C.muted;
  } else {
    txt = "Bereit";
    col = C.ok;
  }
}

/// Karte "Maschine". @return Höhe
int cardMachine(int x, int y, int w) {
  const machine::Status& m = snap.machine;
  if (!snap.machineConnected) {
    constexpr int h = 76;
    card(x, y, w, h);
    text("Maschine", x + 20, y + h / 2, fBold, C.muted, textdatum_t::middle_left);
    font(fText);
    text(fit(machine::stateText(), w - 180), x + w - 20, y + h / 2, fText, C.faint, textdatum_t::middle_right);
    return h;
  }
  constexpr int h = 196;
  card(x, y, w, h);
  const String title = String(m.model[0] ? m.model : "Maschine");
  text(fit(title, w - 200), x + 20, y + 30, fBold, C.text, textdatum_t::middle_left);
  text(machine::modeText(m.mode), x + w - 20, y + 30, fBold, m.mode == machine::Mode::On ? C.ok : C.muted,
       textdatum_t::middle_right);
  // Kaffee- und Dampftemperatur nebeneinander
  const int colW = (w - 40) / 2;
  auto temp = [&](int cx, const char* label, const String& value, bool off) {
    text(label, cx, y + 68, fSmall, C.muted, textdatum_t::middle_left);
    if (off) {
      text("aus", cx, y + 140, fTitle, C.faint, textdatum_t::baseline_left);
      return;
    }
    text(value, cx, y + 140, fValue, C.text, textdatum_t::baseline_left);
    font(fValue);
    text("°C", cx + canvas.textWidth(value) + 6, y + 140, fBold, C.muted, textdatum_t::baseline_left);
  };
  temp(x + 20, "Kaffee", formatTemp(m.coffeeTemp), false);
  temp(x + 20 + colW, "Dampf", formatTemp(m.steamTemp), m.steamEnabled == 0);
  if (m.waterOk == 0) {
    text("Wassertank leer!", x + 20, y + h - 22, fBold, C.err, textdatum_t::middle_left);
  } else {
    text(snap.shotFromMachine ? "Timer folgt der Maschine" : "Timer: Mikrofon / Vibration", x + 20, y + h - 22,
         fSmall, C.faint, textdatum_t::middle_left);
  }
  return h;
}

/// Karte "Waage". @return Höhe
int cardScale(int x, int y, int w) {
  if (isnan(snap.scaleWeight)) {
    constexpr int h = 76;
    card(x, y, w, h);
    text("Waage", x + 20, y + h / 2, fBold, C.muted, textdatum_t::middle_left);
    text(fit(snap.scaleState, w - 140), x + w - 20, y + h / 2, fText, C.faint, textdatum_t::middle_right);
    return h;
  }
  constexpr int h = 132;
  card(x, y, w, h);
  text(bigShowsWeight ? "Bezugszeit" : snap.scaleDoseMode ? "Kaffeemehl" : "Waage", x + 20, y + 30, fBold, C.muted, textdatum_t::middle_left);
  if (snap.scaleBattery >= 0) {
    char b[24];
    snprintf(b, sizeof(b), "Akku %d %%", snap.scaleBattery);
    text(b, x + w - 20, y + 30, fSmall, C.faint, textdatum_t::middle_right);
  }
  char buf[24];
  if (bigShowsWeight) {
    // Gewicht steht groß links -> hier die Bezugszeit
    snprintf(buf, sizeof(buf), "%s", formatSeconds(snap.timerMs).c_str());
    text(buf, x + 20, y + h - 24, fValue, C.text, textdatum_t::baseline_left);
    font(fValue);
    text("s", x + 26 + canvas.textWidth(buf), y + h - 24, fBold, C.muted, textdatum_t::baseline_left);
  } else {
    snprintf(buf, sizeof(buf), "%.1f", snap.scaleWeight);
    text(buf, x + 20, y + h - 24, fValue, C.text, textdatum_t::baseline_left);
    font(fValue);
    text("g", x + 26 + canvas.textWidth(buf), y + h - 24, fBold, C.muted, textdatum_t::baseline_left);
  }
  if (snap.timerRunning) {
    snprintf(buf, sizeof(buf), "%.1f g/s", snap.scaleFlow);
    text(buf, x + w - 20, y + h - 24, fTitle, C.run, textdatum_t::baseline_right);
  } else if (!isnan(snap.doseG) && !snap.scaleDoseMode) {
    snprintf(buf, sizeof(buf), "Dosis %.1f g", snap.doseG);
    text(buf, x + w - 20, y + h - 24, fText, C.muted, textdatum_t::baseline_right);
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
  text("Erkennung", x + 20, y + 30, fBold, C.muted, textdatum_t::middle_left);
  int yy = y + 76;
  for (int i = 0; i < count; ++i, yy += 44) {
    text(meters[i].label, x + 20, yy, fText, C.text, textdatum_t::middle_left);
    bar(x + 150, yy - 8, w - 170, 16, meters[i].value, meters[i].threshold,
        meters[i].value >= meters[i].threshold ? C.ok : C.accent);
  }
  return h;
}

/// Karte "Letzte Bezüge" (füllt den restlichen Platz).
void cardHistory(int x, int y, int w, int h) {
  if (h < 90) return;
  card(x, y, w, h);
  text("Letzte Bezüge", x + 20, y + 30, fBold, C.muted, textdatum_t::middle_left);
  if (snap.historyCount == 0) {
    text("noch keine", x + 20, y + 76, fText, C.faint, textdatum_t::middle_left);
    return;
  }
  constexpr int rowH = 42;
  const size_t rows = std::min<size_t>(snap.historyCount, (h - 60) / rowH);
  for (size_t i = 0; i < rows; ++i) {
    const ShotRecord& r = snap.history[i];
    const int cy = y + 76 + i * rowH;
    if (i) canvas.drawFastHLine(x + 20, cy - rowH / 2, w - 40, C.line);
    // Uhrzeit des Bezugs (falls bekannt)
    if (r.endEpoch > cfg::kValidEpoch) {
      struct tm t;
      localtime_r(&r.endEpoch, &t);
      char hm[8];
      strftime(hm, sizeof(hm), "%H:%M", &t);
      text(hm, x + 20, cy, fText, C.faint, textdatum_t::middle_left);
    }
    const String secs = formatSeconds(r.durationMs) + " s";
    text(secs, x + 210, cy, fTitle, i == 0 ? C.text : C.muted, textdatum_t::middle_right);
    if (!isnan(r.weightG)) {
      char buf[32];
      if (!isnan(r.doseG) && r.doseG > 0.1f) {
        snprintf(buf, sizeof(buf), "%.1f g  ·  1:%.1f", r.weightG, r.weightG / r.doseG);
      } else {
        snprintf(buf, sizeof(buf), "%.1f g", r.weightG);
      }
      text(buf, x + w - 20, cy, fText, C.muted, textdatum_t::middle_right);
    }
  }
}

// ---------------------------------------------------------------------------
// Brühkurve: Gewicht und Durchfluss über die Bezugszeit
// ---------------------------------------------------------------------------
struct CurvePoint {
  uint32_t t;   ///< Bezugszeit in ms
  float g;      ///< Gewicht in g
  float flow;   ///< Durchfluss in g/s
};
/// Jeder Messwert der Waage (meist 10/s) wird ein Punkt: 120 s ohne Ausdünnen.
constexpr size_t kCurveMax = 1200;
constexpr uint32_t kCurveMinStepMs = 50;   ///< dichter als 20 Punkte/s nicht
constexpr uint32_t kCurveFlowMs = 1000;    ///< Zeitfenster für den Durchfluss
/// Fällt das Gewicht zwischen zwei Messwerten um mehr, wurde tariert.
constexpr float kCurveTareDropG = 2.0f;
CurvePoint curve[kCurveMax];
size_t curveN = 0;
uint32_t curveStepMs = kCurveMinStepMs;  ///< Mindestabstand (verdoppelt sich beim Ausdünnen)
bool curveShot = false;       ///< Bezug läuft (Aufzeichnung aktiv)
uint32_t curveStartMs = 0;    ///< millis() bei Bezugszeit 0
uint32_t curveLastMs = 0;     ///< Empfangszeit des zuletzt übernommenen Messwerts
uint32_t snapMs = 0;          ///< millis() beim letzten Snapshot (für die Bezugszeit)

void clearCurve() {
  curveN = 0;
  curveStepMs = kCurveMinStepMs;
}

void addCurvePoint(uint32_t t, float g) {
  if (curveN) {
    const CurvePoint& last = curve[curveN - 1];
    // Tara während des Bezugs (z. B. automatisch beim Pumpenstart): bisherige
    // Punkte mitverschieben, damit die Kurve ohne Sprung weiterläuft.
    if (g < last.g - kCurveTareDropG) {
      const float shift = g - last.g;
      for (size_t i = 0; i < curveN; ++i) curve[i].g += shift;
    }
    if (t < last.t + curveStepMs) return;
  } else if (t > 0) {
    curve[curveN++] = {0, g, 0.0f};  // Kurve beginnt bei Bezugszeit 0
  }
  if (curveN >= kCurveMax) {  // voll: jeden zweiten Punkt verwerfen
    for (size_t i = 0; i < kCurveMax / 2; ++i) curve[i] = curve[2 * i];
    curveN = kCurveMax / 2;
    curveStepMs *= 2;
  }
  // Durchfluss: Steigung gegenüber dem Punkt ~1 s davor
  float flow = 0.0f;
  size_t j = curveN;
  while (j > 0 && t - curve[j - 1].t <= kCurveFlowMs) --j;
  if (j < curveN) {
    const CurvePoint& ref = curve[j];
    if (t - ref.t >= 200) flow = std::max(0.0f, (g - ref.g) * 1000.0f / (t - ref.t));
  }
  curve[curveN++] = {t, g, flow};
}

/// Läuft bei jedem Durchlauf der Hauptschleife. Übernimmt alle Messwerte der
/// Waage mit ihrer Empfangszeit – unabhängig davon, wie lange das Zeichnen dauert.
void sampleCurve() {
  if (!snap.timerRunning) {
    curveShot = false;
    return;
  }
  if (!curveShot) {  // neuer Bezug
    curveShot = true;
    clearCurve();
    // Der Timer startet rückdatiert (Erkennung braucht einen Moment): schon
    // empfangene Messwerte ab Bezugszeit 0 mitnehmen.
    curveStartMs = snapMs - snap.timerMs;
    curveLastMs = curveStartMs - 1;
  }
  if (!snap.scaleEnabled) return;
  scale::WeightSample s[16];
  size_t n;
  do {
    n = scale::samplesSince(curveLastMs, s, 16);
    for (size_t i = 0; i < n; ++i) {
      addCurvePoint(s[i].ms - curveStartMs, s[i].g);
      curveLastMs = s[i].ms;
    }
  } while (n == 16);
}

/// Kurve anzeigen? Mit Waage während des Bezugs und danach bis zum Reset.
bool curveVisible() {
  return snap.scaleEnabled && (curveN >= 2 || (snap.timerRunning && snap.scaleConnected));
}

/// Rundet auf das nächste Vielfache von step auf (mindestens minimum).
float niceMax(float v, float step, float minimum) { return std::max(minimum, ceilf(v / step) * step); }

void cardCurve(int x, int y, int w, int h) {
  card(x, y, w, h);
  const CurvePoint* last = curveN ? &curve[curveN - 1] : nullptr;
  text("Brühkurve", x + 20, y + 28, fBold, C.muted, textdatum_t::middle_left);
  // Legende mit aktuellen Werten (rechts nach links)
  char buf[32];
  int right = x + w - 20;
  auto legend = [&](const char* s, uint16_t col) {
    font(fText);
    text(s, right, y + 28, fText, C.text, textdatum_t::middle_right);
    right -= canvas.textWidth(s) + 12;
    canvas.fillSmoothRoundRect(right - 22, y + 25, 22, 6, 3, col);
    right -= 22 + 28;
  };
  snprintf(buf, sizeof(buf), "%.1f g/s", last ? last->flow : 0.0f);
  legend(buf, C.flow);
  snprintf(buf, sizeof(buf), "%.1f g", last ? last->g : 0.0f);
  legend(buf, C.accent);

  // Achsen: Zeit unten, Gewicht links, Durchfluss rechts
  const int px = x + 64, py = y + 60;
  const int pw = w - 64 - 60, ph = h - 60 - 40;
  float maxG = 0, maxF = 0;
  for (size_t i = 0; i < curveN; ++i) {
    maxG = std::max(maxG, curve[i].g);
    maxF = std::max(maxF, curve[i].flow);
  }
  const float tMax = niceMax(last ? last->t / 1000.0f + 1.0f : 0.0f, 5.0f, 30.0f);
  const float gMax = niceMax(maxG * 1.1f, 10.0f, 40.0f);
  const float fMax = niceMax(maxF * 1.1f, 1.0f, 4.0f);
  constexpr int kRows = 4;
  font(fSmall);
  for (int i = 0; i <= kRows; ++i) {
    const int yy = py + ph - ph * i / kRows;
    canvas.drawFastHLine(px, yy, pw, C.line);
    snprintf(buf, sizeof(buf), "%.0f", gMax * i / kRows);
    text(buf, px - 10, yy, fSmall, C.accent, textdatum_t::middle_right);
    snprintf(buf, sizeof(buf), fMax < 8 ? "%.1f" : "%.0f", fMax * i / kRows);
    text(buf, px + pw + 10, yy, fSmall, C.flow, textdatum_t::middle_left);
  }
  const int tStep = tMax > 40 ? 10 : 5;
  for (int s = 0; s <= tMax; s += tStep) {
    const int xx = px + static_cast<int>(pw * s / tMax);
    canvas.drawFastVLine(xx, py + ph, 6, C.faint);
    snprintf(buf, sizeof(buf), "%d s", s);
    text(buf, xx, py + ph + 22, fSmall, C.muted, textdatum_t::middle_center);
  }
  if (curveN < 2) return;

  auto mapX = [&](uint32_t t) { return px + static_cast<int>(pw * (t / 1000.0f) / tMax); };
  auto mapY = [&](float v, float vMax) {
    return py + ph - static_cast<int>(ph * constrain(v / vMax, 0.0f, 1.0f));
  };
  // Durchfluss hinten, Gewicht vorne; Punkte im selben Pixel überspringen
  for (int pass = 0; pass < 2; ++pass) {
    const uint16_t col = pass ? C.accent : C.flow;
    const float vMax = pass ? gMax : fMax;
    int lx = mapX(curve[0].t), ly = mapY(pass ? curve[0].g : curve[0].flow, vMax);
    for (size_t i = 1; i < curveN; ++i) {
      const int nx = mapX(curve[i].t);
      if (nx == lx && i + 1 < curveN) continue;
      const int ny = mapY(pass ? curve[i].g : curve[i].flow, vMax);
      canvas.drawWideLine(lx, ly, nx, ny, pass ? 2.0f : 1.5f, col);  // Radius
      lx = nx;
      ly = ny;
    }
    pollTouch();
  }
}

void drawMain() {
  // --- Status und Profil -------------------------------------------------------------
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
    text(fit(prof, kMargin + leftW - left), kMargin + leftW, sy, fText, C.muted, textdatum_t::middle_right);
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

  // --- große Zahl; mit Brühkurve kleiner, die Kurve steht darunter ----------------------
  const bool withCurve = curveVisible();
  const int cx = kMargin + leftW / 2;
  const int baseline = withCurve ? kContentTop + 250 : (portrait ? kContentTop + 330 : 430);
  if (bigShowsWeight) {
    char num[16];
    snprintf(num, sizeof(num), "%.1f", snap.scaleWeight);
    drawBigNumber(num, "g", cx, baseline, leftW, snap.timerRunning ? C.run : C.accent, withCurve);
  } else {
    drawBigNumber(formatSeconds(snap.timerMs).c_str(), "s", cx, baseline, leftW,
                  snap.timerRunning ? C.run : C.text, withCurve);
  }
  if (weightKnown) addZone(kMargin, kContentTop + 70, leftW, baseline - kContentTop - 30, Act::BigToggle);

  int below = baseline + 24;  // Unterkante des Bereichs unter der Zahl
  if (withCurve) {
    const int h = portrait ? 360 : contentBottom - below;
    cardCurve(kMargin, below, leftW, h);
    below += h + 16;
  } else {
    if (weightKnown) {
      text(bigShowsWeight ? "Antippen: Bezugszeit" : "Antippen: Gewicht", cx, baseline + 40, fSmall, C.faint,
           textdatum_t::middle_center);
    }
    // Hinweis beim Mahlen bzw. (ohne Waage) der letzte Bezug
    char buf[48] = "";
    if (bigShowsWeight && snap.scaleDoseMode) {
      snprintf(buf, sizeof(buf), "Kaffee gemahlen");
    } else if (!snap.scaleEnabled && snap.historyCount > 0 && !snap.timerRunning) {
      snprintf(buf, sizeof(buf), "Letzter Bezug %s s", formatSeconds(snap.history[0].durationMs).c_str());
    }
    if (buf[0]) text(buf, cx, baseline + 100, fTitle, C.muted, textdatum_t::middle_center);
    below = baseline + 140;
  }

  // --- Karten: quer rechts daneben, hochkant unter der Zahl -----------------------------
  int y = portrait ? below : kContentTop;
  constexpr int gap = 16;
  if (snap.machineEnabled) y += cardMachine(rightX, y, rightW) + gap;
  if (snap.scaleEnabled) y += cardScale(rightX, y, rightW) + gap;
  if (!snap.machineEnabled || contentBottom - y > 320) y += cardMeters(rightX, y, rightW) + gap;
  cardHistory(rightX, y, rightW, contentBottom - y);

  const BarButton b[] = {{"TEACH", C.accent, C.dark, Act::Teach},
                         {"RESET", C.raised, C.text, Act::Reset},
                         {"MENÜ", C.raised, C.text, Act::Menu}};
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
  text("Was soll gelernt werden?", kMargin, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
  const int y = kContentTop + 70;
  const int avail = barY - 24 - y - 50;
  constexpr int gap = 20;
  // quer nebeneinander, hochkant untereinander
  const int w = portrait ? scrW - 2 * kMargin : (scrW - 2 * kMargin - 2 * gap) / 3;
  const int h = portrait ? (avail - 2 * gap) / 3 : avail;
  auto pos = [&](int i, int& tx, int& ty) {
    tx = portrait ? kMargin : kMargin + i * (w + gap);
    ty = portrait ? y + i * (h + gap) : y;
  };
  int tx, ty;
  pos(0, tx, ty);
  tile(tx, ty, w, h, "PUMPE", "Ruhe + ein Bezug", C.accent, C.dark, Act::LearnPump, iconCup);
  pos(1, tx, ty);
  tile(tx, ty, w, h, "MÜHLE", "mahlen lassen", C.raised, C.text, Act::LearnGrinder, iconGrinder);
  pos(2, tx, ty);
  tile(tx, ty, w, h, "STÖRGERÄUSCH", "z. B. Milchaufschäumer", C.raised, C.text,
       Act::LearnNoise, [](int cx, int cy, int s, uint16_t c, uint16_t) { iconNoise(cx, cy, s, c); });
  font(fText);
  text(fit("Jede Aufnahme misst zuerst 3 s Ruhe – die Reihenfolge ist egal.", scrW - 2 * kMargin), kMargin,
       barY - 40, fText, C.muted, textdatum_t::middle_left);
  const BarButton b[] = {{"ZURÜCK", C.raised, C.text, Act::Back}};
  buttonBar(b, 1);
}

void drawResetMenu() {
  text("Was soll auf 0?", kMargin, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
  const int y = kContentTop + 70;
  constexpr int gap = 20;
  const int fullW = scrW - 2 * kMargin;
  const int h1 = 200;
  tile(kMargin, y, fullW, h1, "ALLES AUF 0", "Bezugszeit, Gewicht und Timer der Waage", C.accent, C.dark,
       Act::ResetAll, nullptr);
  const int y2 = y + h1 + gap;
  const int avail = barY - 24 - y2;
  // quer nebeneinander, hochkant untereinander
  const int w = portrait ? fullW : (fullW - 2 * gap) / 3;
  const int h2 = portrait ? std::min(200, (avail - 2 * gap) / 3) : avail;
  auto px = [&](int i) { return portrait ? kMargin : kMargin + i * (w + gap); };
  auto py = [&](int i) { return portrait ? y2 + i * (h2 + gap) : y2; };
  tile(px(0), py(0), w, h2, "BEZUGSZEIT", "nur hier am Display", C.raised, C.text, Act::ResetTimer, nullptr);
  tile(px(1), py(1), w, h2, "GEWICHT", "Waage tarieren", C.raised, C.text, Act::ResetTare, nullptr);
  tile(px(2), py(2), w, h2, "WAAGEN-ZEIT", "Timer der Waage", C.raised, C.text, Act::ResetScale, nullptr);
  const BarButton b[] = {{"ZURÜCK", C.raised, C.text, Act::Back}};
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
  const int x = kMargin, w = scrW - 2 * kMargin;

  if (!done) {
    // hochkant ist die Anleitung schmaler und braucht mehr Zeilen
    const int extra = portrait ? 230 : 0;
    text(teachTitle(snap.teachMode), x, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
    card(x, kContentTop + 60, w, 190 + extra);
    font(fTitle);
    canvas.setTextColor(C.text);
    drawWrapped(snap.teachInstruction, x + 32, kContentTop + 88, w - 64, 46, kContentTop + 240 + extra);
    const int oy = extra;  // Verschiebung der Elemente darunter

    // Fortschritt
    text("Fortschritt", x, 372 + oy, fBold, C.muted, textdatum_t::middle_left);
    bar(x + 200, 360 + oy, w - 200, 24, snap.teachProgress, -1.0f, C.accent);

    // Mikrofonpegel -90..0 dBFS; Marke = Auslöseschwelle für "Pumpe läuft"
    const bool showBg = snap.teachPhase == TeachPhase::WaitPump || snap.teachPhase == TeachPhase::RecordPump;
    const float trigger = snap.teachBgDb + cfg::kTeachPumpTriggerDb;
    auto norm = [](float db) { return (db + 90.0f) / 90.0f; };
    text("Pegel", x, 430 + oy, fBold, C.muted, textdatum_t::middle_left);
    bar(x + 200, 416 + oy, w - 200, 28, norm(snap.teachLiveDb), showBg ? norm(trigger) : -1.0f,
        showBg && snap.teachLiveDb >= trigger ? C.ok : C.accent);

    char buf[80];
    if (snap.teachPhase == TeachPhase::RecordPump) {
      snprintf(buf, sizeof(buf), "Aufnahme %.1f s   ·   Pegel %.1f dB", snap.teachRecordedMs / 1000.0f,
               snap.teachLiveDb);
    } else if (showBg) {
      snprintf(buf, sizeof(buf), "Pegel %.1f dB   ·   Hintergrund %.1f dB", snap.teachLiveDb, snap.teachBgDb);
    } else {
      snprintf(buf, sizeof(buf), "Pegel %.1f dB", snap.teachLiveDb);
    }
    font(fText);
    text(fit(buf, w - 200), x + 200, 486 + oy, fText, C.muted, textdatum_t::middle_left);
  } else {
    // --- Ergebnis ---------------------------------------------------------------
    const TeachResult& r = snap.teachResult;
    const char* title;
    uint16_t col;
    switch (r.quality) {
      case TeachQuality::Ok:      title = "Aufnahme OK";             col = C.ok;   break;
      case TeachQuality::Warning: title = "OK mit Einschränkungen"; col = C.warn; break;
      default:                    title = "Nicht verwendbar";        col = C.err;  break;
    }
    const int by = kContentTop + 8;
    canvas.fillSmoothRoundRect(x, by, w, 72, kRadius, col);
    text(title, x + 28, by + 36, fTitle, C.dark, textdatum_t::middle_left);
    char score[24];
    snprintf(score, sizeof(score), "%d / 100", r.score);
    text(score, x + w - 28, by + 36, fTitle, C.dark, textdatum_t::middle_right);

    // Begründungen
    card(x, by + 88, w, barY - 24 - (by + 88));
    font(fText);
    canvas.setTextColor(C.text);
    int y = by + 112;
    const int maxY = barY - 40;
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
  if (snap.teachPhase == TeachPhase::RecordPump) b[n++] = {"FERTIG", C.ok, C.dark, Act::TeachFinish};
  if (usable && !(grinderMode && snap.grinderCount >= cfg::kMaxGrinders)) {
    const char* label = pumpMode && learned                   ? "ERSETZEN"
                        : grinderMode && snap.grinderCount > 0 ? "NEUE MÜHLE"
                                                                : "SPEICHERN";
    b[n++] = {label, C.ok, C.dark, Act::TeachSave};
  }
  const bool canAdd = usable && (pumpMode ? learned : grinderMode ? snap.grinderCount > 0 : snap.noiseCount > 0);
  if (canAdd) b[n++] = {"ERGÄNZEN", C.accent, C.dark, Act::TeachAdd};
  if (done && !canAdd) b[n++] = {"WIEDERHOLEN", C.raised, C.text, Act::TeachRetry};
  b[n++] = {done ? "VERWERFEN" : "ABBRECHEN", C.err, C.text, Act::TeachCancel};
  buttonBar(b, n);
}

// ---------------------------------------------------------------------------
// Menü: Reiter links, Einträge rechts
// ---------------------------------------------------------------------------

/// Reiter: quer als Spalte links (mit ZURÜCK unten), hochkant in zwei Reihen oben.
void drawTabs() {
  const int count = static_cast<int>(Tab::Count);
  for (int i = 0; i < count; ++i) {
    const Tab t = static_cast<Tab>(i);
    const bool sel = t == tab;
    int x, y, w, h;
    if (portrait) {
      constexpr int cols = 3, gap = 8;
      w = (scrW - 2 * kMargin - (cols - 1) * gap) / cols;
      h = kTabH;
      x = kMargin + (i % cols) * (w + gap);
      y = kContentTop + (i / cols) * (h + gap);
    } else {
      constexpr int gap = 8;
      w = kSideW;
      h = 74;
      x = kMargin;
      y = kContentTop + i * (h + gap);
    }
    canvas.fillSmoothRoundRect(x, y, w, h, kRadius, sel ? C.raised : C.card);
    if (sel) {
      if (portrait) canvas.fillSmoothRoundRect(x + 20, y + h - 8, w - 40, 5, 2, C.accent);
      else canvas.fillSmoothRoundRect(x, y + 14, 6, h - 28, 3, C.accent);
    }
    SmoothFont& f = sel ? fTitle : fText;
    font(f);
    const String label = fit(tabLabel(t), w - 32);
    if (portrait) text(label, x + w / 2, y + h / 2, f, sel ? C.text : C.muted, textdatum_t::middle_center);
    else text(label, x + 28, y + h / 2, f, sel ? C.text : C.muted, textdatum_t::middle_left);
    addZone(x, y, w, h, Act::Tab, i);
  }
  if (portrait) {
    const BarButton b[] = {{"ZURÜCK", C.accent, C.dark, Act::Back}};
    buttonBar(b, 1);
  } else {
    button(kMargin, scrH - 16 - kBarH, kSideW, kBarH, "ZURÜCK", C.accent, C.dark, Act::Back, 0, &fTitle);
  }
}

/// Rahmen einer Menüzeile. Quer: Bezeichnung links, Bedienelemente rechts daneben.
/// Hochkant: Bezeichnung oben über die volle Breite, Bedienelemente darunter.
struct RowFrame {
  int x, y, w;
  int ctlCy;   ///< Mitte der Bedienelemente
  int right;   ///< Bedienelemente von rechts nach links
};
RowFrame rowFrame(int y) {
  const int x = paneX, w = paneW;
  card(x, y, w, rowH - 10);
  const int ctlCy = portrait ? y + rowH - 10 - 46 : y + (rowH - 10) / 2;
  return {x, y, w, ctlCy, x + w - 18};
}

/// Bezeichnung und Hinweis einer Zeile; right = linke Kante der Bedienelemente.
void rowLabels(const RowFrame& r, const char* labelLong, const char* label, const char* hint) {
  const int labelW = portrait ? r.w - 48 : r.right - r.x - 40;
  const int ly = portrait ? r.y + 32 : r.ctlCy - 15;
  const int hy = portrait ? r.y + 64 : r.ctlCy + 19;
  font(fBold);
  const char* l = canvas.textWidth(labelLong) <= labelW ? labelLong : label;
  text(fit(l, labelW), r.x + 24, ly, fBold, C.text, textdatum_t::middle_left);
  font(fSmall);
  text(fit(hint, labelW), r.x + 24, hy, fSmall, C.muted, textdatum_t::middle_left);
}

void drawItemRow(SetItem it, int y) {
  RowFrame r = rowFrame(y);
  constexpr int ctlH = 60;
  const int cy = r.ctlCy;
  const int ctlY = cy - ctlH / 2;
  int& right = r.right;
  // Aktion (Löschen, Suchen, Koppeln …)
  if (hasAction(it)) {
    const bool conf = confirming(it);
    constexpr int aw = 170;
    right -= aw;
    const uint16_t bg = conf ? C.err : isHarmless(it) ? C.accent : C.raised;
    const uint16_t fg = conf || !isHarmless(it) ? (conf ? C.text : C.err) : C.dark;
    button(right, ctlY, aw, ctlH, conf ? "SICHER?" : actionLabel(it), bg, fg, Act::ItemAction,
           static_cast<int>(it));
    right -= 16;
  }
  // Wert: Schalter oder -/+ mit Anzeige
  const String value = itemValue(it);
  if (isToggle(it)) {
    right -= 96;
    toggleSwitch(right, cy - 26, toggleState(it));
    // quer: Fläche um den Schalter; hochkant: Zeile bis zum Schalter (ohne Aktions-Button)
    if (portrait) addZone(r.x, y, right + 96 + 20 - r.x, rowH - 10, Act::ItemToggle, static_cast<int>(it));
    else addZone(right - 20, y, 96 + 40, rowH - 10, Act::ItemToggle, static_cast<int>(it));
    // Zustandstext (z. B. "verbunden") links neben dem Schalter
    if (value != "an" && value != "aus") {
      font(fText);
      const String v = fit(value, 220);
      right -= 16;
      text(v, right, cy, fText, C.accent, textdatum_t::middle_right);
      right -= canvas.textWidth(v);
    }
  } else if (hasValue(it)) {
    constexpr int bw = 68;
    // mit Aktions-Button bleibt Platz für die Beschriftung
    const int vw = portrait ? (hasAction(it) ? 200 : 260) : (hasAction(it) ? 210 : 290);
    right -= bw;
    button(right, ctlY, bw, ctlH, "+", C.raised, C.text, Act::ItemPlus, static_cast<int>(it), &fTitle);
    right -= vw;
    font(fBold);
    text(fit(value, vw - 12), right + vw / 2, cy, fBold, C.accent, textdatum_t::middle_center);
    right -= bw;
    button(right, ctlY, bw, ctlH, "–", C.raised, C.text, Act::ItemMinus, static_cast<int>(it), &fTitle);
  } else {
    font(fBold);
    const String v = fit(value, portrait ? r.w - 48 : 300);
    text(v, right, cy, fBold, C.accent, textdatum_t::middle_right);
    right -= canvas.textWidth(v);
  }
  rowLabels(r, itemLabelLong(it), itemLabel(it), itemHint(it));
}

/// Zusätzliche Zeile im Reiter "Gerät": Wert und ein Button zum Weiterschalten.
void drawCycleRow(int y, const char* label, const char* hint, const char* value, Act act) {
  RowFrame r = rowFrame(y);
  constexpr int aw = 170;
  r.right -= aw;
  button(r.right, r.ctlCy - 30, aw, 60, "WECHSELN", C.accent, C.dark, act);
  r.right -= 16;
  font(fBold);
  const String v = fit(value, 260);
  text(v, r.right, r.ctlCy, fBold, C.accent, textdatum_t::middle_right);
  r.right -= canvas.textWidth(v);
  rowLabels(r, label, label, hint);
}

/// Übersicht: Netzwerk, Profil, KI, Firmware (nur Anzeige).
int drawOverview(int y) {
  char buf[96];
  const int x = paneX, w = paneW;
  struct Line { const char* label; String value; uint16_t col; };
  Line lines[12];
  int n = 0;
  lines[n++] = {"WLAN",
                net::apActive() ? "Access-Point " + net::networkName()
                                : (net::connected() ? net::networkName() : String("verbinde …")),
                net::connected() ? C.ok : C.warn};
  lines[n++] = {"Webseite", "http://" + net::ip() + "   ·   http://coffeetimer.local", C.text};
  snprintf(buf, sizeof(buf), "%u: %s%s", snap.activeSlot + 1, snap.profileName,
           snap.profileDefault ? " (Standard)" : "");
  lines[n++] = {"Profil", buf, snap.profileDefault ? C.warn : C.ok};
  if (snap.profileDefault) {
    lines[n++] = {"Pumpe", "Standard (ohne Teach)", C.warn};
  } else {
    snprintf(buf, sizeof(buf), "%u Aufnahme(n), Qualität %.0f", snap.profileRecordings, snap.profileQuality);
    lines[n++] = {"Pumpe", buf, C.text};
  }
  if (snap.clsReady) {
    snprintf(buf, sizeof(buf), "%u Klassen, %.0f %% richtig erkannt", snap.clsClasses, snap.clsAccuracy * 100.0f);
    lines[n++] = {"KI", buf, C.ok};
  } else {
    lines[n++] = {"KI", "noch nicht trainiert", C.warn};
  }
  snprintf(buf, sizeof(buf), "%u Mühle(n), %u Störgeräusch(e)", snap.grinderCount, snap.noiseCount);
  lines[n++] = {"Gelernt", buf, C.text};
  snprintf(buf, sizeof(buf), "Verstärkung %ux%s", snap.micGain, snap.clipRatio > 0.001f ? "  –  ÜBERSTEUERT!" : "");
  lines[n++] = {"Mikrofon", buf, snap.clipRatio > 0.001f ? C.err : C.text};
  snprintf(buf, sizeof(buf), "Pegel-Schwelle %.0f %%   ·   Ein %u ms   ·   Aus %u ms",
           snap.settings.levelThreshold * 100.0f, snap.settings.onDelayMs, snap.settings.offDelayMs);
  lines[n++] = {"Erkennung", buf, C.text};
  lines[n++] = {"Vibration", snap.vibAvailable ? "Sensor bereit" : "kein Sensor", C.text};
  lines[n++] = {"Firmware", cfg::kFirmwareVersion, C.muted};

  constexpr int lineH = 52;
  const int valueX = portrait ? 170 : 230;
  const int h = 24 + n * lineH;
  card(x, y, w, h);
  for (int i = 0; i < n; ++i) {
    const int cy = y + 12 + lineH / 2 + i * lineH;
    if (i) canvas.drawFastHLine(x + 24, cy - lineH / 2, w - 48, C.line);
    text(lines[i].label, x + 24, cy, fBold, C.muted, textdatum_t::middle_left);
    font(fText);
    text(fit(lines[i].value, w - valueX - 30), x + valueX, cy, fText, lines[i].col, textdatum_t::middle_left);
  }
  return h;
}

void drawMenu() {
  drawTabs();
  if (!portrait) text(tabLabel(tab), paneX, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);

  // Liste mit Verschiebung, auf den Bereich unter der Überschrift begrenzt
  const int viewH = paneBottom - paneTop;
  menuScroll = constrain(menuScroll, 0, std::max(0, menuContentH - viewH));
  canvas.setClipRect(paneX, paneTop, paneW, viewH);
  clipTop = paneTop;
  clipBottom = paneBottom;
  int y = paneTop - menuScroll;
  if (tab == Tab::Overview) {
    y += drawOverview(y);
  } else {
    SetItem items[kMaxSetItems];
    const int n = buildItems(items, tabGroup(tab));
    for (int i = 0; i < n; ++i, y += rowH) drawItemRow(items[i], y);
    if (tab == Tab::Device) {
      drawCycleRow(y, "Ausrichtung", "Quer oder hochkant, jeweils auch um 180° gedreht", rotationLabel(rotation),
                   Act::Rotate);
      y += rowH;
      drawCycleRow(y, "Farbschema", "Farben der Anzeige", kThemes[theme].name, Act::Theme);
      y += rowH;
    }
  }
  menuContentH = y + menuScroll - paneTop;
  canvas.clearClipRect();
  clipTop = 0;
  clipBottom = scrH;

  // Hinweis, dass die Liste weitergeht
  if (menuContentH > viewH) {
    const int trackH = viewH - 20;
    const int thumbH = std::max(40, trackH * viewH / menuContentH);
    const int thumbY = paneTop + 10 + (trackH - thumbH) * menuScroll / std::max(1, menuContentH - viewH);
    canvas.fillSmoothRoundRect(scrW - 12, thumbY, 6, thumbH, 3, C.faint);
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
      if (snap.scaleConnected) {
        screen = Screen::ResetMenu;
      } else {
        app().cmdResetTimer();
        clearCurve();
      }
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
    case Act::ResetAll:   app().cmdResetTimer();      clearCurve(); screen = Screen::Main; break;
    case Act::ResetTimer: app().cmdResetTimer(false); clearCurve(); screen = Screen::Main; break;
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
    case Act::Rotate: {
      size_t i = 0;
      while (i < sizeof(kRotationOrder) && kRotationOrder[i] != rotation) ++i;
      rotation = kRotationOrder[(i + 1) % sizeof(kRotationOrder)];
      applyRotation();
      uiPrefs.putUChar("rot", rotation);
      break;
    }
    case Act::Theme:
      theme = (theme + 1) % kThemeCount;
      applyTheme();
      uiPrefs.putUChar("theme", theme);
      break;
    case Act::None: break;
  }
}

void handleTouch() {
  latchTouch();  // Zustand aus M5.update()
  const TouchLatch ev = touchLatch;
  touchLatch = TouchLatch{};
  const bool down = M5.Touch.getDetail().isPressed();

  if (ev.pressed) {
    if (power() != Power::Awake) swallowTouch = true;  // erste Berührung weckt nur
    wake();
  }
  if (swallowTouch) {
    if (!down) swallowTouch = false;
    return;
  }
  // Menü-Liste mit dem Finger verschieben
  if (screen == Screen::Menu && ev.dragDy != 0 && ev.dragX >= paneX && ev.dragY >= paneTop &&
      ev.dragY < paneBottom) {
    menuScroll -= ev.dragDy;
    lastDrawMs = 0;
    return;
  }
  if (!ev.clicked) return;
  // Letzte passende Fläche gewinnt (später gezeichnet = oben)
  for (size_t i = zoneCount; i-- > 0;) {
    const Zone& z = zones[i];
    if (ev.x >= z.x && ev.x < z.x + z.w && ev.y >= z.y && ev.y < z.y + z.h) {
      handleAct(z);
      lastDrawMs = 0;  // sofort neu zeichnen
      return;
    }
  }
}

void beginFrame() {
  zoneCount = 0;
  clipTop = 0;
  clipBottom = scrH;
  canvas.fillScreen(C.bg);
  drawHeader();
}

}  // namespace

namespace ui {

void begin() {
  uiPrefs.begin("uitab5", false);
  rotation = uiPrefs.getUChar("rot", 3) & 3;
  theme = uiPrefs.getUChar("theme", 0);
  if (theme >= kThemeCount) theme = 0;
  applyTheme();
  M5.Display.setRotation(rotation);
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

  // Farbformat des Panels (RGB565 ohne Byte-Tausch), damit beim Übertragen nichts
  // umgerechnet werden muss
  canvas.setColorDepth(lgfx::color_depth_t::rgb565_nonswapped);
  canvas.setPsram(true);
  // hochkant wie das Panel anlegen, die Drehung macht ihn 1280x720 (siehe pushFrame)
  if (!canvas.createSprite(kPanelW, kPanelH)) Serial.println("[ui] Zeichenpuffer konnte nicht angelegt werden");
  applyRotation();
  Serial.printf("[ui] Tab5 %dx%d, Rotation %u\n", (int)M5.Display.width(), (int)M5.Display.height(), rotation);
}

void loop() {
  handleTouch();
  sampleCurve();  // Brühkurve unabhängig von der Bildrate aufzeichnen

  const uint32_t now = millis();
  const uint32_t interval = power() == Power::Awake ? kDrawIntervalMs : cfg::kDisplayDimIntervalMs;
  if (lastDrawMs && now - lastDrawMs < interval) return;
  lastDrawMs = now;

  app().snapshot(snap);
  snapMs = millis();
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
  pushFrame();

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
  const int top = scrH / 2 - 110;  // Block mittig, quer wie hochkant
  const int inset = portrait ? 60 : 160;
  text(title, scrW / 2, top, fTitle, percent < 0 ? C.err : C.accent, textdatum_t::middle_center);
  if (percent >= 0) {
    bar(inset, top + 70, scrW - 2 * inset, 32, percent / 100.0f, -1.0f, C.accent);
    char buf[16];
    snprintf(buf, sizeof(buf), "%d %%", percent);
    text(buf, scrW / 2, top + 170, fValue, C.text, textdatum_t::middle_center);
    text("Bitte nicht ausschalten", scrW / 2, top + 250, fText, C.muted, textdatum_t::middle_center);
  }
  pushFrame();
}

}  // namespace ui

#endif  // COFFEE_TAB5
