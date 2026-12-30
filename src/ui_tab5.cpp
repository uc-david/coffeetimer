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
 *  - Menü mit Reitern (Übersicht, Kaffee, Waage, Maschine, Teach-in, Gerät); jede Zeile hat ihre eigenen Bedienelemente (Schalter, -/+, Aktion)
 *    und die Liste lässt sich mit dem Finger verschieben
 *  - alles, was die Webseite kann, außer Dateien hoch- und herunterladen
 *    (Firmware, Profil-Export/-Import): Texte (Namen, WLAN, La-Marzocco-Konto)
 *    über eine Bildschirmtastatur, Diagnosebericht und Profil-Klartext als
 *    verschiebbare Textansicht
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
#include <stdarg.h>

#include <algorithm>
#include <vector>

#include "app.h"
#include "battery.h"
#include "brewdb.h"
#include "datetime.h"
#include "fonts_tab5.h"
#include "fw_update.h"
#include "i18n.h"
#include "machine.h"
#include "net_manager.h"
#include "scale.h"
#include "settings.h"
#include "shot_log.h"
#include "shot_recorder.h"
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
constexpr int kTabH = 64;      ///< Menü hochkant: Reiter oben (mehrere Reihen)
constexpr int kTabCount = 6;   ///< Anzahl der Menü-Reiter (siehe enum Tab)
constexpr int kTabCols = 3;    ///< hochkant: Reiter je Reihe
constexpr int kTabRows = (kTabCount + kTabCols - 1) / kTabCols;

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
int plainRowH = 92;        ///< Zeile ohne Bedienelemente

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
    paneTop = kContentTop + kTabRows * (kTabH + 8) + 20;
    paneBottom = barY - 16;
    rowH = 168;  // Bezeichnung oben, Bedienelemente darunter
    plainRowH = 100;
  } else {
    paneX = kMargin + kSideW + 24;
    paneTop = kContentTop + 64;  // unter der Überschrift
    paneBottom = scrH - 16;
    rowH = 92;
    plainRowH = 92;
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
void beginFrame();  // neues Bild mit Kopfzeile (unten definiert)

// ---------------------------------------------------------------------------
// Touch-Flächen: werden beim Zeichnen registriert und beim nächsten Tippen geprüft.
// ---------------------------------------------------------------------------
enum class Act : uint8_t {
  None, Teach, Brew, Reset, Menu, Back, BigToggle,
  LearnPump, LearnGrinder, LearnNoise,
  ResetAll, ResetTimer, ResetTare, ResetScale,
  TeachFinish, TeachSave, TeachAdd, TeachRetry, TeachCancel,
  Tab, ItemMinus, ItemPlus, ItemToggle, ItemAction, Rotate, Theme, PortafilterTare, TakeDose,
  // Profile, Gelerntes, Konto, WLAN, Diagnose (Tab5-eigene Zeilen)
  SlotSelect, SlotRename, SlotText, SlotDelete, GearForget, GrinderLink, GrinderRename, GrinderDelete, NoiseDelete, NoiseClear,
  AccountEdit, WifiOpen, DiagOpen, TextReload, SdCheck,
  SdShots, SdShotOpen, SdOlder, SdNewer, SdReload, SdDelete, PowerOff, SdSave,
  BdKey, BdToggle, BdSetup, BdReplace, BdReplaceCancel, SoundLoad, SoundSave, BdCopyCurrent, BdRecipes, BdCoffees, BdSearch, BdGrind, BdPick, BdImport, BdCopy, BdNew, BdAll, BdGrindSave, BdGrindTime, BdGrindMeasured,
  RcEdit, RcMinus, RcPlus, RcSave,
  // geführtes Brühen
  GuideButton, KindCycle, SoundCycle, FiltMinus, FiltPlus,
  WifiScan, WifiPick, WifiForget, WifiOther, WifiAp,
  // Bildschirmtastatur
  Key, KbShift, KbSymbols, KbBackspace, KbShowPw, KbOk, KbCancel,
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
enum class Screen { Main, TeachSelect, Teach, Menu, ResetMenu, Keyboard, Wifi, TextView, ShotList, ShotDetail, Pick, Recipe };
Screen screen = Screen::Main;

/// Große Anzeige: automatisch (beim Mahlen Gewicht, sonst Timer) oder per
/// Antippen fest auf Timer bzw. Gewicht.
enum class BigView { Auto, Timer, Weight };
BigView bigView = BigView::Auto;
bool bigShowsWeight = false;
bool lastDoseMode = false;
bool lastTimerRunning = false;

/// Menü-Reiter. Übersicht zeigt Netzwerk/Setup/KI, die anderen die Einstellungen.
/// Setups und Detection haben keinen eigenen Reiter, sie öffnen sich über "Kaffee" bzw. "Teach-in" (parentTab).
enum class Tab : uint8_t { Overview, Brew, Scale, Machine, Learned, Device, Count, Setups = Count, Detection };
static_assert(static_cast<int>(Tab::Count) == kTabCount, "kTabCount anpassen");
Tab tab = Tab::Overview;
int menuScroll = 0;      ///< Verschiebung der Liste in Pixeln
int menuContentH = 0;    ///< Höhe des Listeninhalts (aus dem letzten Bild)

uint32_t lastDrawMs = 0;
bool swallowTouch = false;  ///< Berührung hat nur geweckt -> nicht als Klick werten

/// Kurze Meldung unten am Bild (wie die Hinweise auf der Webseite).
String toastText;
uint32_t toastUntil = 0;
void toast(const String& msg) {
  toastText = msg;
  toastUntil = millis() + 3500;
}

/// Rückfrage für Tab5-eigene Aktionen (Löschen …): erst das zweite Tippen
/// binnen 3 s führt aus, der Button zeigt dazwischen "SICHER?".
Act pendingAct = Act::None;
int pendingArg = 0;
uint32_t pendingUntil = 0;
bool pending(Act a, int arg) { return pendingAct == a && pendingArg == arg && millis() < pendingUntil; }
bool confirmTap(Act a, int arg) {
  if (pending(a, arg)) {
    pendingAct = Act::None;
    return true;
  }
  pendingAct = a;
  pendingArg = arg;
  pendingUntil = millis() + 3000;
  return false;
}

Preferences uiPrefs;
uint8_t rotation = 3;  ///< 3 = quer (Standard), 1 = quer gedreht, 0/2 = hochkant

/// Name des Farbschemas (übersetzt; kThemes[].name ist nur die deutsche Vorlage).
const char* themeName(uint8_t t) {
  switch (t) {
    case 1:  return TR("Nacht", "Night", "Nuit", "Noche", "Notte");
    case 2:  return TR("Hell", "Light", "Clair", "Claro", "Chiaro");
    case 3:  return TR("Kontrast", "Contrast", "Contraste", "Contraste", "Contrasto");
    default: return "Espresso";
  }
}

/// Reihenfolge beim Umschalten der Ausrichtung im Menü.
constexpr uint8_t kRotationOrder[] = {3, 1, 0, 2};
const char* rotationLabel(uint8_t r) {
  switch (r) {
    case 1:  return TR("Quer, gedreht", "Landscape, rotated", "Paysage, retourné", "Horizontal, girado", "Orizzontale, ruotato");
    case 0:  return TR("Hochkant", "Portrait", "Portrait", "Vertical", "Verticale");
    case 2:  return TR("Hochkant, gedreht", "Portrait, rotated", "Portrait, retourné", "Vertical, girado", "Verticale, ruotato");
    default: return TR("Quer", "Landscape", "Paysage", "Horizontal", "Orizzontale");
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
int16_t gestureLastY = 0;  ///< letzte Fingerposition beim Wischen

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
    if (!gestureMoved && (abs(t.x - gestureX) > kTapSlop || abs(t.y - gestureY) > kTapSlop)) {
      gestureMoved = true;
      gestureLastY = gestureY;  // ab hier verschiebt der Finger die Liste (ab Startpunkt)
    }
    if (gestureMoved) {
      touchLatch.dragDy += t.y - gestureLastY;
      gestureLastY = t.y;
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

/// Reiter, zu dem eine Unterseite gehört (sonst der Reiter selbst).
Tab parentTab(Tab t) { return t == Tab::Setups ? Tab::Brew : t == Tab::Detection ? Tab::Learned : t; }

const char* tabLabel(Tab t) {
  if (t == Tab::Overview) return TR("Übersicht", "Overview", "Aperçu", "Resumen", "Panoramica");
  if (t == Tab::Brew) return TR("Kaffee", "Coffee", "Café", "Café", "Caffè");
  if (t == Tab::Setups) return "Setups";
  return groupLabel(tabGroup(t));
}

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
    font(fTitle);
    SmoothFont& f = canvas.textWidth(b[i].label) <= w - 24 ? fTitle : fBold;  // lange Wörter hochkant kleiner
    button(kMargin + i * (w + gap), barY, w, kBarH, b[i].label, b[i].bg, b[i].fg, b[i].act, 0, &f);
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

/// Ein/Aus-Schalter (state -1 = unbekannt). busy: umgeschaltet, Bestätigung fehlt noch –
/// Knopf steht schon auf dem Ziel, die Bahn bleibt grau mit farbigem Rand.
void toggleSwitch(int x, int y, int state, bool busy = false) {
  constexpr int w = 96, h = 52;
  const bool on = state > 0;
  if (busy) {
    canvas.fillSmoothRoundRect(x, y, w, h, h / 2, C.accent);
    canvas.fillSmoothRoundRect(x + 4, y + 4, w - 8, h - 8, h / 2 - 4, C.line);
  } else {
    canvas.fillSmoothRoundRect(x, y, w, h, h / 2, on ? C.ok : C.line);
  }
  const int r = h / 2 - 6;
  const int cx = on ? x + w - h / 2 : x + h / 2;
  canvas.fillSmoothCircle(cx, y + h / 2, r, busy ? C.accent : state < 0 ? C.faint : C.text);
}

/// Umgeschaltete Schalter, deren neuer Zustand noch nicht zurückgemeldet ist (die
/// Maschine antwortet über Bluetooth erst nach einigen Sekunden). Solange zeigt der
/// Schalter schon das Ziel, weiteres Antippen wird ignoriert.
struct PendingToggle {
  SetItem item;
  bool target;
  uint32_t since;
};
constexpr uint32_t kToggleTimeoutMs = 12000;
PendingToggle pendingToggles[6];
size_t pendingToggleCount = 0;

const PendingToggle* pendingToggle(SetItem it) {
  for (size_t i = 0; i < pendingToggleCount; ++i)
    if (pendingToggles[i].item == it) return &pendingToggles[i];
  return nullptr;
}

void setPendingToggle(SetItem it, bool target) {
  for (size_t i = 0; i < pendingToggleCount; ++i) {
    if (pendingToggles[i].item == it) {
      pendingToggles[i] = {it, target, millis()};
      return;
    }
  }
  if (pendingToggleCount < sizeof(pendingToggles) / sizeof(pendingToggles[0]))
    pendingToggles[pendingToggleCount++] = {it, target, millis()};
}

void toast(const String& msg);

/// Nach jedem Snapshot: bestätigte bzw. abgelaufene Umschaltungen entfernen.
void updatePendingToggles() {
  for (size_t i = 0; i < pendingToggleCount;) {
    const PendingToggle& p = pendingToggles[i];
    const int st = toggleState(p.item);
    const bool done = st >= 0 && (st > 0) == p.target;
    const bool expired = millis() - p.since > kToggleTimeoutMs;
    if (done || expired) {
      if (!done) toast(String(itemLabelLong(p.item)) + TR(": keine Rückmeldung – nicht umgeschaltet", ": no response – not switched", " : pas de réponse – non commuté", ": sin respuesta – no se cambió", ": nessuna risposta – non commutato"));
      pendingToggles[i] = pendingToggles[--pendingToggleCount];
    } else {
      ++i;
    }
  }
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

/// Balken (1..3) zur Signalstärke in dBm.
int wifiLevel(int rssi) { return rssi > -60 ? 3 : rssi > -72 ? 2 : 1; }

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

/// Setup, wie es auf der Hauptseite heißt.
String setupTitle() {
  String name = snap.setupId ? String(snap.profileName) : String("Setup ") + String(snap.activeSlot + 1) + ": " + snap.profileName;
  if (snap.profileDefault) name += TR(" (Standard)", " (default)", " (par défaut)", " (estándar)", " (standard)");
  return name;
}

/// Steht das Setup in der Kopfzeile? Hochkant fehlt dort meist der Platz, dann zeigt es drawSetupInfo().
bool setupInHeader = false;

/// Kopfzeile; auf der Hauptseite mit dem Setup neben der Uhrzeit.
void drawHeader() {
  canvas.fillRect(0, 0, scrW, kHeaderH, C.card);
  const int cy = kHeaderH / 2;
  char clock[24];
  datetime::format(clock, sizeof(clock));
  iconCup(kMargin + 18, cy + 2, 40, C.accent, C.card);
  const char* title = clock[0] ? clock : "Coffee Timer";
  text(title, kMargin + 52, cy, fTitle, C.accent, textdatum_t::middle_left);
  const int setupLeft = kMargin + 52 + canvas.textWidth(title) + 28;

  int right = drawBattery(scrW - kMargin, cy) - 28;
  // WLAN: Balken = Empfang, grün = im Heimnetz, orange = eigener Access-Point. Die IP steht im Menü.
  uint16_t col = C.muted;
  int level = 0;
  if (net::connected()) {
    col = C.ok;
    level = wifiLevel(net::rssi());
  } else if (net::apActive()) {
    col = C.run;  // in allen Farbschemas orange, C.warn ist teils gelb
    level = 3;
  }
  iconWifi(right - 30, cy + 14, level, col);
  right -= 30 + 24;
  // Bluetooth-Geräte
  if (snap.machineEnabled) {
    right = chip(right, cy, TR("Maschine", "Machine", "Machine", "Máquina", "Macchina"), snap.machineConnected ? C.ok : C.faint) - 12;
  }
  if (snap.scaleEnabled) {
    right = chip(right, cy, TR("Waage", "Scale", "Balance", "Báscula", "Bilancia"), snap.scaleConnected ? C.ok : C.faint) - 12;
  }
  const String setup = screen == Screen::Main ? setupTitle() : String();
  setupInHeader = setup.length() && right - setupLeft >= 120;
  if (setupInHeader) {
    font(fBold);
    text(fit(setup, right - setupLeft), setupLeft, cy, fBold, C.text, textdatum_t::middle_left);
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

void appendf(char* buf, size_t size, const char* fmt, ...);

/// Zahl mit einer Nachkommastelle und Komma (Englisch: Punkt).
String decimal(float v) {
  String s(v, 1);
  if (i18n::lang() != i18n::Lang::En) s.replace(".", ",");
  return s;
}

/// Mahldauer: eine Nachkommastelle, zwei nur wenn nötig ("8,5", "2,25").
String grindSeconds(float v) {
  String s(v, 2);
  if (s.endsWith("0")) s.remove(s.length() - 1);
  if (i18n::lang() != i18n::Lang::En) s.replace(".", ",");
  return s;
}

// ---------------------------------------------------------------------------
// Hauptseite
// ---------------------------------------------------------------------------

void statusLine(const char*& txt, uint16_t& col) {
  if (!snap.lastSaveOk) {
    txt = TR("Speichern fehlgeschlagen!", "Saving failed!", "Échec de l’enregistrement !", "¡Error al guardar!", "Salvataggio non riuscito!");
    col = C.err;
  } else if (snap.pumpRunning && snap.filterOn) {
    static char brewTxt[32];
    snprintf(brewTxt, sizeof(brewTxt), TR("%s läuft", "%s brewing", "%s en cours", "%s en curso", "%s in corso"), kindName(snap.kind));
    txt = brewTxt;
    col = C.run;
  } else if (snap.pumpRunning) {
    txt = snap.shotFromMachine && snap.machine.backflush ? TR("Rückspülen", "Backflush", "Rétrolavage", "Retrolavado", "Controlavaggio") : TR("Pumpe läuft", "Pump running", "Pompe en marche", "Bomba en marcha", "Pompa in funzione");
    col = C.run;
  } else if (snap.grinderOn) {
    static char grindTxt[settings::GearLink::kNameLen + 32];
    const bool named = snap.grinderActive >= 0 && snap.grinderActive < snap.grinderCount;
    snprintf(grindTxt, sizeof(grindTxt), TR("%s läuft", "%s running", "%s en marche", "%s en marcha", "%s in funzione"), named ? snap.grinderNames[snap.grinderActive] : TR("Mühle", "Grinder", "Moulin", "Molino", "Macinino"));
    if (snap.grindMs) appendf(grindTxt, sizeof(grindTxt), "  ·  %s s", formatSeconds(snap.grindMs).c_str());
    txt = grindTxt;
    col = C.accent;
  // Störgeräusche ändern die Anzeige nicht (bleibt "Bereit")
  } else if (toastText.length() && millis() < toastUntil) {
    // Meldungen (gespeichert, Maschine, Tara …) stehen auf der Hauptseite hier statt unten
    txt = toastText.c_str();
    col = C.accent;
  } else if (snap.grindMs) {  // gemahlen, der Bezug kommt noch
    static char readyTxt[64];
    snprintf(readyTxt, sizeof(readyTxt), TR("Bereit  ·  %s s gemahlen", "Ready  ·  ground for %s s", "Prêt  ·  moulu %s s", "Listo  ·  molido %s s", "Pronto  ·  macinato %s s"), formatSeconds(snap.grindMs).c_str());
    txt = readyTxt;
    col = C.ok;
  } else {
    txt = TR("Bereit", "Ready", "Prêt", "Listo", "Pronto");
    col = C.ok;
  }
}

/// Karte "Maschine". @return Höhe
int cardMachine(int x, int y, int w) {
  const machine::Status& m = snap.machine;
  if (!snap.machineConnected) {
    constexpr int h = 76;
    card(x, y, w, h);
    text(TR("Maschine", "Machine", "Machine", "Máquina", "Macchina"), x + 20, y + h / 2, fBold, C.muted, textdatum_t::middle_left);
    font(fText);
    text(fit(machine::stateText(), w - 180), x + w - 20, y + h / 2, fText, C.faint, textdatum_t::middle_right);
    return h;
  }
  constexpr int h = 196;
  card(x, y, w, h);
  // Ein/Aus (Standby) direkt hier umschalten – wie der Schalter im Menü
  const PendingToggle* pend = pendingToggle(SetItem::MachinePower);
  const int sx = x + w - 20 - 96;
  toggleSwitch(sx, y + 10, pend ? pend->target : toggleState(SetItem::MachinePower), pend != nullptr);
  const char* modeTxt = pend ? TR("schaltet …", "switching …", "commutation …", "cambiando …", "commutazione …") : m.brewing ? (m.backflush ? TR("Rückspülen", "Backflush", "Rétrolavage", "Retrolavado", "Controlavaggio") : TR("Bezug", "Shot", "Extraction", "Extracción", "Erogazione")) : machine::modeText(m.mode);
  const uint16_t modeCol = pend ? C.accent : m.mode == machine::Mode::On ? C.ok : C.muted;
  text(modeTxt, sx - 16, y + 36, fBold, modeCol, textdatum_t::middle_right);
  font(fBold);
  const int modeLeft = sx - 16 - canvas.textWidth(modeTxt);
  addZone(modeLeft - 12, y, x + w - modeLeft + 12, 72, Act::ItemToggle, static_cast<int>(SetItem::MachinePower));
  const String title = String(m.model[0] ? m.model : TR("Maschine", "Machine", "Machine", "Máquina", "Macchina"));
  text(fit(title, modeLeft - 16 - (x + 20)), x + 20, y + 36, fBold, C.text, textdatum_t::middle_left);
  // Kaffee- und Dampftemperatur nebeneinander
  const int colW = (w - 40) / 2;
  auto temp = [&](int cx, const char* label, const String& value, bool off) {
    text(label, cx, y + 68, fSmall, C.muted, textdatum_t::middle_left);
    if (off) {
      text(TR("aus", "off", "arrêt", "apagado", "spento"), cx, y + 140, fTitle, C.faint, textdatum_t::baseline_left);
      return;
    }
    text(value, cx, y + 140, fValue, C.text, textdatum_t::baseline_left);
    font(fValue);
    text("°C", cx + canvas.textWidth(value) + 6, y + 140, fBold, C.muted, textdatum_t::baseline_left);
  };
  temp(x + 20, TR("Kaffee", "Coffee", "Café", "Café", "Caffè"), formatTemp(m.coffeeTemp), false);
  temp(x + 20 + colW, TR("Dampf", "Steam", "Vapeur", "Vapor", "Vapore"), formatTemp(m.steamTemp), m.steamEnabled == 0);
  if (m.waterOk == 0) {
    text(TR("Wassertank leer!", "Water tank empty!", "Réservoir d’eau vide !", "¡Depósito de agua vacío!", "Serbatoio acqua vuoto!"), x + 20, y + h - 22, fBold, C.err, textdatum_t::middle_left);
  } else {
    text(snap.shotFromMachine ? TR("Timer folgt der Maschine", "Timer follows the machine", "Le minuteur suit la machine", "El temporizador sigue a la máquina", "Il timer segue la macchina") : TR("Timer: Mikrofon / Vibration", "Timer: microphone / vibration", "Minuteur : micro / vibration", "Temporizador: micrófono / vibración", "Timer: microfono / vibrazione"), x + 20, y + h - 22,
         fSmall, C.faint, textdatum_t::middle_left);
  }
  return h;
}

/// Karte "Waage". @return Höhe
int cardScale(int x, int y, int w) {
  if (isnan(snap.scaleWeight)) {
    constexpr int h = 76;
    card(x, y, w, h);
    text(TR("Waage", "Scale", "Balance", "Báscula", "Bilancia"), x + 20, y + h / 2, fBold, C.muted, textdatum_t::middle_left);
    text(fit(snap.scaleState, w - 140), x + w - 20, y + h / 2, fText, C.faint, textdatum_t::middle_right);
    return h;
  }
  // Leerer Siebträger liegt auf (±5 g vom gespeicherten Gewicht): vor dem Mahlen tarieren
  const bool pfOn = !snap.timerRunning && scale::portafilterOnScale(5.0f);
  constexpr int h = 132;
  const bool offer = !pfOn && !isnan(snap.lateDoseG);  // voller Siebträger, aber keine Mühle gehört
  card(x, y, w, pfOn || offer ? h + 80 : h);
  text(bigShowsWeight ? TR("Bezugszeit", "Shot time", "Durée d’extraction", "Tiempo de extracción", "Tempo di erogazione") : snap.scaleDoseMode ? TR("Kaffeemehl", "Ground coffee", "Mouture", "Café molido", "Macinato") : TR("Waage", "Scale", "Balance", "Báscula", "Bilancia"), x + 20, y + 30, fBold, C.muted, textdatum_t::middle_left);
  if (snap.scaleBattery >= 0) {
    char b[24];
    snprintf(b, sizeof(b), TR("Akku %d %%", "Battery %d %%", "Batterie %d %%", "Batería %d %%", "Batteria %d %%"), snap.scaleBattery);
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
    snprintf(buf, sizeof(buf), TR("Dosis %.1f g", "Dose %.1f g", "Dose %.1f g", "Dosis %.1f g", "Dose %.1f g"), snap.doseG);
    text(buf, x + w - 20, y + h - 24, fText, C.muted, textdatum_t::baseline_right);
  }
  if (pfOn) {
    button(x + 16, y + h, w - 32, 64,
           TR("SIEBTRÄGER TARIEREN", "TARE PORTAFILTER", "TARER PORTE-FILTRE", "TARAR PORTAFILTRO", "TARA PORTAFILTRO"),
           C.accent, C.dark, Act::PortafilterTare);
    return h + 80;
  }
  if (offer) {
    snprintf(buf, sizeof(buf), TR("%.1f g ALS DOSIS", "USE %.1f g DOSE", "DOSE : %.1f g", "DOSIS: %.1f g", "DOSE: %.1f g"), snap.lateDoseG);
    button(x + 16, y + h, w - 32, 64, buf, C.accent, C.dark, Act::TakeDose);
    return h + 80;
  }
  return h;
}

/// Karte "Erkennung" mit Messbalken. @return Höhe
int cardMeters(int x, int y, int w) {
  struct Meter { const char* label; float value; float threshold; bool good; };
  const DetectorSettings& st = snap.settings;
  const FrameScores& sc = snap.detector.scores;
  Meter meters[4];
  int count = 0;
  const bool useMic = snap.vibMode != static_cast<uint8_t>(vibration::Mode::Vib) || !snap.vibAvailable;
  const bool useVib = snap.vibMode != static_cast<uint8_t>(vibration::Mode::Mic) && snap.vibAvailable;
  if (useMic) {
    meters[count++] = {TR("Pegel", "Level", "Niveau", "Nivel", "Livello"), sc.levelRatio, st.levelThreshold, sc.levelRatio >= st.levelThreshold};
    // Schwankung 0..6 dB: gut, solange unter der gelernten Grenze (wie auf der Webseite)
    const float steadyTh = snap.profileSteadyTh > 0.0f ? snap.profileSteadyTh : 3.0f;
    const float steady = fminf(sc.steadiness, 6.0f);
    meters[count++] = {TR("Gleichm.", "Steadiness", "Régularité", "Estabilidad", "Costanza"), steady / 6.0f, steadyTh / 6.0f, sc.steadiness <= steadyTh};
    if (sc.clsActive && sc.clsPumpKnown) {
      meters[count++] = {TR("KI Pumpe", "AI pump", "IA pompe", "IA bomba", "IA pompa"), sc.clsPump, cfg::kClsMinProb, sc.clsPump >= cfg::kClsMinProb};
    }
  }
  if (useVib) {
    const float over = snap.vibLevelDb - snap.vibBaselineDb;
    const float v = over / (2.0f * snap.vibThresholdDb);
    meters[count++] = {TR("Vibration", "Vibration", "Vibration", "Vibración", "Vibrazione"), v, 0.5f, v >= 0.5f};
  }
  const int h = 56 + count * 44;
  card(x, y, w, h);
  text(TR("Erkennung", "Detection", "Détection", "Detección", "Rilevamento"), x + 20, y + 30, fBold, C.muted, textdatum_t::middle_left);
  int yy = y + 76;
  for (int i = 0; i < count; ++i, yy += 44) {
    text(meters[i].label, x + 20, yy, fText, C.text, textdatum_t::middle_left);
    bar(x + 150, yy - 8, w - 170, 16, meters[i].value, meters[i].threshold, meters[i].good ? C.ok : C.accent);
  }
  return h;
}

/**
 * Die letzten Bezüge: von der SD-Karte, wenn eine steckt, sonst die seit dem Start gemerkten.
 * Ein Bezug, der noch nicht auf der Karte steht (Endgewicht läuft noch, Schreibfehler), steht vorn.
 */
const std::vector<shotlog::Entry>& recentShots() {
  constexpr size_t kMax = 16;
  static std::vector<shotlog::Entry> sd, out;
  static uint32_t rev = 0;
  if (!shotlog::available()) {
    sd.clear();
    rev = 0;
  } else if (rev != shotlog::revision()) {  // nur nach Änderungen lesen, nicht bei jedem Bild
    rev = shotlog::revision();
    sd.resize(kMax);
    sd.resize(shotlog::list(0, sd.data(), kMax));
  }
  const char* newest = "";
  for (const shotlog::Entry& e : sd) {
    if (strcmp(e.stamp, newest) > 0) newest = e.stamp;
  }
  out.clear();
  for (size_t i = 0; i < snap.historyCount; ++i) {
    const ShotRecord& r = snap.history[i];
    shotlog::Entry e;
    shotlog::formatStamp(r.endEpoch, e.stamp, sizeof(e.stamp));
    if (!sd.empty() && strcmp(e.stamp, newest) <= 0) continue;  // steht schon auf der Karte
    e.durationS = r.durationMs / 1000.0f;
    e.doseG = r.doseG;
    e.yieldG = r.weightG;
    e.kind = r.kind;
    out.push_back(e);
  }
  out.insert(out.end(), sd.begin(), sd.end());
  return out;
}

/// Dauer eines Bezugs: "28.4 s", bei Filterkaffee und AeroPress "3:05".
String shotTime(const shotlog::Entry& e) {
  if (isnan(e.durationS)) return "– s";
  if (e.kind != filter::Kind::Espresso) return formatClock(lroundf(e.durationS * 1000.0f));
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f s", e.durationS);
  return buf;
}

/// Karte "Letzte Bezüge" (füllt den restlichen Platz).
void cardHistory(int x, int y, int w, int h) {
  if (h < 90) return;
  card(x, y, w, h);
  if (shotlog::available()) {  // antippen: alle Bezüge von der SD-Karte
    addZone(x, y, w, h, Act::SdShots);
    text(TR("alle »", "all »", "toutes »", "todas »", "tutte »"), x + w - 20, y + 30, fText, C.accent, textdatum_t::middle_right);
  }
  text(TR("Letzte Bezüge", "Recent shots", "Dernières extractions", "Últimas extracciones", "Ultime erogazioni"), x + 20, y + 30, fBold, C.muted, textdatum_t::middle_left);
  const std::vector<shotlog::Entry>& shots = recentShots();
  if (shots.empty()) {
    text(TR("noch keine", "none yet", "aucune pour l’instant", "ninguna todavía", "ancora nessuna"), x + 20, y + 76, fText, C.faint, textdatum_t::middle_left);
    return;
  }
  char today[20];
  shotlog::formatStamp(time(nullptr), today, sizeof(today));
  constexpr int rowH = 42;
  const size_t rows = std::min<size_t>(shots.size(), (h - 60) / rowH);
  for (size_t i = 0; i < rows; ++i) {
    const shotlog::Entry& e = shots[i];
    const int cy = y + 76 + i * rowH;
    if (i) canvas.drawFastHLine(x + 20, cy - rowH / 2, w - 40, C.line);
    // Heute die Uhrzeit, sonst das Datum (falls bekannt)
    int M, D, hh, mm;
    if (sscanf(e.stamp, "%*d-%d-%d %d:%d", &M, &D, &hh, &mm) == 4) {
      char when[16];
      if (!strncmp(e.stamp, today, 10)) snprintf(when, sizeof(when), "%02d:%02d", hh, mm);
      else snprintf(when, sizeof(when), "%02d.%02d.", D, M);
      text(when, x + 20, cy, fText, C.faint, textdatum_t::middle_left);
    }
    char buf[32];
    text(shotTime(e), x + 210, cy, fTitle, i == 0 ? C.text : C.muted, textdatum_t::middle_right);
    if (!isnan(e.yieldG)) {
      if (!isnan(e.doseG) && e.doseG > 0.1f) {
        snprintf(buf, sizeof(buf), e.kind == filter::Kind::Espresso ? "%.1f g  ·  1:%.1f" : "%.0f g  ·  1:%.1f", e.yieldG, e.yieldG / e.doseG);
      } else {
        snprintf(buf, sizeof(buf), e.kind == filter::Kind::Espresso ? "%.1f g" : "%.0f g", e.yieldG);
      }
      text(buf, x + w - 20, cy, fText, C.muted, textdatum_t::middle_right);
    }
  }
}

// ---------------------------------------------------------------------------
// Brühkurve: Gewicht und Durchfluss über die Bezugszeit
// ---------------------------------------------------------------------------
using CurvePoint = shotlog::Point;  ///< Bezugszeit (ms), Gewicht (g), Durchfluss (g/s)
uint32_t snapMs = 0;  ///< millis() beim letzten Snapshot (für die Bezugszeit)
/// Toast nach dem Speichern (erst im nächsten Bild, toast() ist weiter unten definiert)
const char* sdMessage = nullptr;

/// Fertiger Bezug (Endgewicht steht fest): auf die SD-Karte und in die Warteschlange für brewdb.
void onShotFinished(const ShotRecord& r, const shotlog::ShotInfo& info, const CurvePoint* pts, size_t n) {
  brewdb::add(r, info, pts, n);
  if (shotlog::save(r, info, pts, n)) sdMessage = TR("Bezug auf der SD-Karte gespeichert", "Shot saved to the SD card", "Extraction enregistrée sur la carte SD", "Extracción guardada en la tarjeta SD", "Erogazione salvata sulla scheda SD");
  else if (shotlog::available()) sdMessage = TR("SD-Karte: Speichern fehlgeschlagen", "SD card: saving failed", "Carte SD : échec de l’enregistrement", "Tarjeta SD: error al guardar", "Scheda SD: salvataggio non riuscito");
}

/// Kurve anzeigen? Mit Waage während des Bezugs und danach bis zum Reset.
bool curveVisible() {
  return snap.scaleEnabled && (recorder::size() >= 2 || (snap.timerRunning && snap.scaleConnected));
}

/// Rundet auf das nächste Vielfache von step auf (mindestens minimum).
float niceMax(float v, float step, float minimum) { return std::max(minimum, ceilf(v / step) * step); }

/// Brühkurve in einer Karte: Gewicht (links) und Durchfluss (rechts) über der Bezugszeit.
void drawCurve(int x, int y, int w, int h, const CurvePoint* curve, size_t curveN) {
  card(x, y, w, h);
  const CurvePoint* last = curveN ? &curve[curveN - 1] : nullptr;
  text(TR("Brühkurve", "Brew curve", "Courbe d’extraction", "Curva de extracción", "Curva di erogazione"), x + 20, y + 28, fBold, C.muted, textdatum_t::middle_left);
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
  const int tStep = tMax > 600 ? 120 : tMax > 300 ? 60 : tMax > 90 ? 30 : tMax > 40 ? 10 : 5;
  for (int s = 0; s <= tMax; s += tStep) {
    const int xx = px + static_cast<int>(pw * s / tMax);
    canvas.drawFastVLine(xx, py + ph, 6, C.faint);
    if (tMax > 90) snprintf(buf, sizeof(buf), "%d:%02d", s / 60, s % 60);
    else snprintf(buf, sizeof(buf), "%d s", s);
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

void cardCurve(int x, int y, int w, int h) { drawCurve(x, y, w, h, recorder::points(), recorder::size()); }

String recipeTarget(float dose, float yield, float timeS);

/// Über der großen Zahl: Zubereitungsart rechts neben dem Status (ab kindLeft, falls dort Platz ist),
/// darunter Kaffee und Brühwerte, dann Maschine und Mühle, dann Siebträger mit Sieb. Das Setup steht in der
/// Kopfzeile, passt es dort nicht hin, vor Maschine und Mühle. @return Unterkante der letzten Zeile
int drawSetupInfo(int kindLeft, int statusY) {
  static String gear, brew, holder;
  static bool elsewhere = false;
  static uint32_t readMs = 0;
  static uint8_t slot = 0xFF;
  if (!readMs || millis() - readMs > 1000 || slot != snap.activeSlot) {
    readMs = millis();
    slot = snap.activeSlot;
    const brewdb::Setup bd = brewdb::setup();
    elsewhere = bd.recipeElsewhere;
    gear = snap.setupId && bd.setupId == snap.setupId ? bd.setupSub : String();
    // Siebträger und Sieb kommen mit dem Brühprofil. Von einem fremden oder für ein anderes Setup stecken sie hier nicht
    const bool here = bd.recipeMine && !bd.recipeElsewhere;
    holder = here ? bd.portafilter : String();
    if (here && holder.isEmpty() && bd.recipeBasket.length()) gear += (gear.length() ? "  ·  " : "") + bd.recipeBasket;
    brew = "";
    if (bd.coffee.length()) {
      brew = bd.coffee;
      if (bd.grind.length()) brew += String("  ·  ") + TR("Mahlgrad ", "grind ", "mouture ", "molienda ", "macinatura ") + bd.grind;
      if (!isnan(bd.grindTimeS)) brew += (bd.grind.length() ? " (" : "  ·  ") + grindSeconds(bd.grindTimeS) + (bd.grind.length() ? " s)" : " s");
      const String target = recipeTarget(bd.doseG, bd.yieldG, bd.timeS);
      if (target.length()) brew += "  ·  " + target;
    }
    if (snap.filterOn && !bd.guided) {  // Rezept vom Gerät
      const filter::Recipe& g = snap.filterRecipe;
      brew += (brew.length() ? "  ·  " : "") + recipeTarget(g.doseG, g.waterG, g.totalS ? g.totalS : NAN);
    }
  }
  const int right = kMargin + leftW;
  if (kindLeft < right - 120 && !(snap.pumpRunning && snap.filterOn)) {  // dann steht die Zubereitung schon im Status
    const char* kind = kindName(snap.kind);
    font(fTitle);
    SmoothFont& f = canvas.textWidth(kind) <= right - kindLeft ? fTitle : fBold;
    font(f);
    // Gehört das Brühprofil zu einem anderen Setup, warnt die Farbe wie im Menü
    text(fit(kind, right - kindLeft), right, statusY, f, elsewhere ? C.warn : C.text, textdatum_t::middle_right);
  }
  // Zu lange Zeilen (hochkant) zuerst kleiner, dann gekürzt
  int y = kContentTop + 68;
  const auto line = [&](const String& t, uint16_t col) {
    if (!t.length()) return;
    font(fText);
    SmoothFont& f = canvas.textWidth(t) <= leftW ? fText : fSmall;
    font(f);
    text(fit(t, leftW), kMargin, y, f, col, textdatum_t::middle_left);
    y += 33;
  };
  line(brew, C.accent);
  const String setup = setupInHeader ? String() : setupTitle();
  line(setup + (setup.length() && gear.length() ? "  ·  " : "") + gear, C.muted);
  line(holder, C.muted);
  return y - 33 + 14;
}

/// Karte mit den Schritten des Rezepts; der laufende ist hervorgehoben. @return Höhe
int cardPlan(int x, int y, int w, int maxH) {
  const filter::View& v = snap.filter;
  const bool timed = snap.kind == filter::Kind::Timed;
  struct Line { uint32_t ms; String label, value; bool now; };
  std::vector<Line> lines;
  const bool brewing = v.phase == filter::Phase::Brewing;
  uint8_t n = 0;
  for (uint8_t i = 0; i < v.plan.count; ++i) {
    const filter::Step& s = v.plan.steps[i];
    if (!s.bloom) ++n;
    lines.push_back({s.startMs, s.bloom ? String("Blooming") : v.plan.count == 1 ? String(TR("Aufgießen", "Pour", "Verser", "Verter", "Versare")) : String(TR("Guss ", "Pour ", "Versement ", "Vertido ", "Versata ")) + n, String(lroundf(s.untilG)) + " g",
                     brewing && (v.step == i && v.task != filter::Task::Wait || v.step == i + 1 && v.task == filter::Task::Wait)});
  }
  if (timed) {
    const uint32_t pressMs = snap.filterRecipe.pressS * 1000UL;
    lines.push_back({v.plan.totalMs > pressMs ? v.plan.totalMs - pressMs : 0, TR("Pressen", "Press", "Presser", "Presionar", "Premere"), formatClock(pressMs), brewing && v.task >= filter::Task::Press});
  }
  if (v.plan.totalMs) lines.push_back({v.plan.totalMs, TR("Fertig", "Done", "Terminé", "Listo", "Fatto"), "", brewing && !timed && v.task == filter::Task::Drain});
  const int rh = std::min(42, (maxH - 60) / std::max<int>(1, lines.size()));
  const int h = 60 + rh * static_cast<int>(lines.size());
  card(x, y, w, h);
  text(TR("Ablauf", "Steps", "Déroulement", "Pasos", "Fasi"), x + 20, y + 30, fBold, C.muted, textdatum_t::middle_left);
  for (size_t i = 0; i < lines.size(); ++i) {
    const Line& l = lines[i];
    const int cy = y + 54 + rh / 2 + static_cast<int>(i) * rh;
    if (l.now) canvas.fillSmoothRoundRect(x + 8, cy - rh / 2 + 1, w - 16, rh - 2, 10, C.raised);
    const uint16_t col = l.now ? C.accent : C.text;
    text(formatClock(l.ms), x + 20, cy, fText, C.muted, textdatum_t::middle_left);
    text(l.label, x + 100, cy, fText, col, textdatum_t::middle_left);
    text(l.value, x + w - 20, cy, fText, col, textdatum_t::middle_right);
  }
  return h;
}

/// Gießgeschwindigkeit: beim Gießen Wert, Urteil und Balken mit grünem Zielbereich, danach der Mittelwert des Gusses.
void cardPour(int x, int y, int w, int h) {
  const filter::View& v = snap.filter;
  const float target = snap.filterRecipe.pourGs;
  const bool pour = v.task == filter::Task::Pour;
  canvas.fillSmoothRoundRect(x, y, w, h, kRadius, C.raised);
  if (!pour) {
    if (!isnan(v.lastGs)) text(String(TR("letzter Guss ", "last pour ", "dernier versement ", "último vertido ", "ultima versata ")) + decimal(v.lastGs) + " g/s", x + w / 2, y + h / 2, fBold, C.muted, textdatum_t::middle_center);
    return;
  }
  const float gs = v.flowingMs ? snap.scaleFlow : 0.0f;
  const String value = decimal(gs) + " g/s";
  if (target <= 0) return text(value, x + w / 2, y + h / 2, fTitle, C.text, textdatum_t::middle_center);
  const filter::Pace p = guidePace();
  const uint16_t col = p == filter::Pace::Good ? C.ok : p == filter::Pace::None ? C.text : C.warn;
  const String say = p == filter::Pace::None ? String(TR("Ziel ", "Target ", "Objectif ", "Objetivo ", "Obiettivo ")) + decimal(target) + " g/s" : String(paceText(p));
  text(say, x + 20, y + 23, fBold, col, textdatum_t::middle_left);
  text(value, x + w - 20, y + 23, fBold, col, textdatum_t::middle_right);
  const int bx = x + 20, bw = w - 40, by = y + 45, bh = 12;
  const float full = target * 2.5f, tol = filter::paceTolerance(target);
  const auto at = [&](float g) { return bx + static_cast<int>(bw * constrain(g / full, 0.0f, 1.0f)); };
  canvas.fillSmoothRoundRect(bx, by, bw, bh, bh / 2, C.line);
  canvas.fillRect(at(target - tol), by, at(target + tol) - at(target - tol), bh, C.ok);
  if (v.flowingMs) canvas.fillSmoothRoundRect(constrain(at(gs) - 4, bx, bx + bw - 8), by - 5, 8, bh + 10, 4, C.text);
}

/// Hauptseite beim geführten Brühen (Filterkaffee mit Waage, AeroPress nach Zeit).
void drawGuided() {
  using filter::Phase;
  using filter::Task;
  const filter::View& v = snap.filter;
  const bool timed = snap.kind == filter::Kind::Timed;
  const bool brewing = v.phase == Phase::Brewing, done = v.phase == Phase::Done;
  const bool curve = done && curveVisible();
  const int x = kMargin, w = leftW, cx = x + w / 2;
  char buf[96];

  // --- Anweisung ------------------------------------------------------------------------
  constexpr int bandY = 206, bandH = 64;
  const bool act = brewing && (v.task == Task::Pour || v.task == Task::Press || v.task == Task::Over);
  const bool strong = act || guideSoon();
  String todo = guideText();
  if (done) {
    if (!isnan(v.doseG) && !isnan(v.waterG)) {
      snprintf(buf, sizeof(buf), "  ·  %s g → %.0f g  ·  1:%s", decimal(v.doseG).c_str(), v.waterG, decimal(v.waterG / v.doseG).c_str());
      todo += buf;
    }
    if (curve) todo += "  ·  " + formatClock(v.elapsedMs);
  }
  canvas.fillSmoothRoundRect(x, bandY, w, bandH, kRadius, act ? C.run : strong ? C.accent : C.raised);
  font(fTitle);
  SmoothFont& tf = canvas.textWidth(todo) <= w - 32 ? fTitle : fBold;
  font(tf);
  text(fit(todo, w - 32), cx, bandY + bandH / 2, tf, strong ? C.dark : C.text, textdatum_t::middle_center);

  // --- Wasser und Zeit, am Ende die Kurve -----------------------------------------------
  constexpr int baseline = 446, barTop = 468, labelY = 506;
  if (curve) {
    cardCurve(x, bandY + bandH + 12, w, 516 - bandY - bandH - 12);
  } else {
    const uint16_t col = brewing ? C.run : C.text;
    const bool scaleOn = !timed && !isnan(snap.scaleWeight);
    if (v.phase == Phase::Dose && scaleOn) {
      snprintf(buf, sizeof(buf), "%.1f", snap.scaleWeight);
      drawBigNumber(buf, "g", cx, baseline, w, C.accent, true);
    } else if (timed) {
      // Beim Warten und Pressen zählt die Restzeit
      const bool left = brewing && v.waitMs;
      drawBigNumber(formatClock(left ? v.waitMs : v.elapsedMs, left).c_str(), "", cx, baseline, w, left ? C.accent : col, true);
    } else if (!isnan(v.waterG) || (scaleOn && !done)) {
      snprintf(buf, sizeof(buf), "%.0f", fmaxf(0.0f, isnan(v.waterG) ? 0.0f : v.waterG));
      const int half = (w - 20) / 2;
      drawBigNumber(buf, "g", x + half / 2, baseline, half, col, true);
      drawBigNumber(formatClock(v.elapsedMs).c_str(), "", x + w - half / 2, baseline, half, col, true);
    } else {
      drawBigNumber(formatClock(v.elapsedMs).c_str(), "", cx, baseline, w, col, true);
    }

    // --- Fortschritt mit den Zielen als Marken --------------------------------------------
    const bool byWater = !timed && (brewing || done) && !isnan(v.waterG) && v.plan.waterG() > 0;
    const float full = byWater ? v.plan.waterG() : v.plan.totalMs;
    if (v.phase != Phase::Dose || timed) {
      if (full > 0) {
        bar(x, barTop, w, 16, (byWater ? v.waterG : v.elapsedMs) / full, -1.0f, C.accent);
        for (uint8_t i = 0; i < v.plan.count; ++i) {
          const float at = byWater ? v.plan.steps[i].untilG / full : v.plan.steps[i].startMs / full;
          if (at > 0.01f && at < 0.99f) canvas.fillRect(x + static_cast<int>(w * at) - 1, barTop - 4, 3, 24, C.text);
        }
      }
      String l, m, r;
      if (timed) {
        if (brewing) l = String(TR("Zeit ", "Time ", "Temps ", "Tiempo ", "Tempo ")) + formatClock(v.elapsedMs);
        else m = TR("Nicht auf der Waage pressen", "Do not press on the scale", "Ne pas presser sur la balance", "No presiones sobre la báscula", "Non premere sulla bilancia");
        if (v.plan.totalMs) r = String(TR("gesamt ", "total ", "total ", "total ", "totale ")) + formatClock(v.plan.totalMs);
        if (m.length()) r = "";
      } else {
        if (brewing && byWater && v.step < v.plan.count) l = String(TR("Ziel ", "Target ", "Objectif ", "Objetivo ", "Obiettivo ")) + lroundf(v.plan.steps[v.step].untilG) + " g";
        else if (brewing && v.task == Task::Drain && v.waitMs) l = String(TR("noch etwa ", "about ", "encore env. ", "aprox. ", "ancora circa ")) + formatClock(v.waitMs, true);
        r = String(TR("gesamt ", "total ", "total ", "total ", "totale ")) + lroundf(v.plan.waterG()) + " g";
      }
      text(l, x, labelY, fText, C.muted, textdatum_t::middle_left);
      text(m, cx, labelY, fText, C.muted, textdatum_t::middle_center);
      text(r, x + w, labelY, fText, C.muted, textdatum_t::middle_right);
    }
  }
  // FERTIG braucht man nur ohne Waage oder wenn der Filter nicht abgenommen wird: zurückhaltend
  const bool main = snap.filterButton != filter::Button::Finish || timed || isnan(v.waterG);
  // Mit Waage steht beim Brühen links daneben die Gießgeschwindigkeit
  const bool pace = brewing && !timed && !isnan(v.waterG);
  const int bx = pace ? x + w * 2 / 3 + 12 : x;
  if (pace) cardPour(x, 528, bx - x - 12, 68);
  button(bx, 528, x + w - bx, 68, guideButton(), main ? C.accent : C.raised, main ? C.dark : C.text, Act::GuideButton, static_cast<int>(snap.filterButton), &fTitle);

  // --- Karten ---------------------------------------------------------------------------
  int y = portrait ? 612 : kContentTop;
  if (!timed && isnan(snap.scaleWeight)) y += cardScale(rightX, y, rightW) + 16;
  y += cardPlan(rightX, y, rightW, contentBottom - y) + 16;
  cardHistory(rightX, y, rightW, contentBottom - y);
}

void drawMain() {
  // --- Status und Profil -------------------------------------------------------------
  const char* statusTxt;
  uint16_t statusCol;
  statusLine(statusTxt, statusCol);
  const int sy = kContentTop + 28;
  canvas.fillSmoothCircle(kMargin + 12, sy, 10, statusCol);
  font(fTitle);
  const String status = fit(statusTxt, leftW - 34);  // Meldungen können lang sein
  text(status, kMargin + 34, sy, fTitle, statusCol, textdatum_t::middle_left);
  const int infoBottom = drawSetupInfo(kMargin + 34 + canvas.textWidth(status) + 24, sy);
  const BarButton b[] = {{TR("KAFFEE", "COFFEE", "CAFÉ", "CAFÉ", "CAFFÈ"), C.accent, C.dark, Act::Brew},
                         {pending(Act::Reset, 0) ? TR("SICHER?", "SURE?", "SÛR ?", "¿SEGURO?", "SICURO?") : "RESET", pending(Act::Reset, 0) ? C.err : C.raised, C.text, Act::Reset},
                         {TR("MENÜ", "MENU", "MENU", "MENÚ", "MENU"), C.raised, C.text, Act::Menu}};
  if (snap.filterOn) {
    drawGuided();
    buttonBar(b, 3);
    return;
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
  const int cx = kMargin + leftW / 2;
  const bool withCurve = curveVisible();
  // Über und unter der Zahl bleibt gleich viel frei, egal wie viele Zeilen darüber stehen. Der Hinweis passt in den Platz darunter.
  constexpr int kHugeH = 248, kBigH = 166;  // Höhe der Ziffern in huge.vlw und big.vlw
  const int space = withCurve ? 10 : portrait ? 58 : std::max(44, (contentBottom - infoBottom - kHugeH) / 2);
  const int baseline = infoBottom + space + (withCurve ? kBigH : kHugeH);
  if (bigShowsWeight && snap.scaleDoseMode && snap.scaleTarePending) {
    // Waage hat die Dosier-Tara noch nicht ausgeführt: alter Wert wäre irreführend
    text(TR("tariere …", "taring …", "tarage …", "tarando …", "taratura …"), cx, baseline - 60, fTitle, C.accent, textdatum_t::middle_center);
  } else if (bigShowsWeight) {
    char num[16];
    snprintf(num, sizeof(num), "%.1f", snap.scaleWeight);
    drawBigNumber(num, "g", cx, baseline, leftW, snap.timerRunning ? C.run : C.accent, withCurve);
  } else {
    drawBigNumber(formatSeconds(snap.timerMs).c_str(), "s", cx, baseline, leftW,
                  snap.timerRunning ? C.run : C.text, withCurve);
  }
  if (weightKnown) addZone(kMargin, infoBottom + 5, leftW, baseline + 47 - infoBottom, Act::BigToggle);

  int below = baseline + space;  // Unterkante des Bereichs unter der Zahl
  if (withCurve) {
    const int h = portrait ? 360 : contentBottom - below;
    cardCurve(kMargin, below, leftW, h);
    below += h + 16;
  } else {
    constexpr int kHintY = 34;
    char buf[48];
    if (weightKnown) {
      String hint = bigShowsWeight ? TR("Antippen: Bezugszeit", "Tap: shot time", "Toucher : durée", "Tocar: tiempo", "Tocca: tempo") : TR("Antippen: Gewicht", "Tap: weight", "Toucher : poids", "Tocar: peso", "Tocca: peso");
      if (bigShowsWeight && snap.scaleDoseMode) hint = String(TR("Kaffee gemahlen", "Coffee ground", "Café moulu", "Café molido", "Caffè macinato")) + "  ·  " + hint;
      text(hint, cx, baseline + kHintY, fText, C.muted, textdatum_t::middle_center);
    } else if (!snap.scaleEnabled && snap.historyCount > 0 && !snap.timerRunning) {
      snprintf(buf, sizeof(buf), TR("Letzter Bezug %s s", "Last shot %s s", "Dernière extraction %s s", "Última extracción %s s", "Ultima erogazione %s s"), formatSeconds(snap.history[0].durationMs).c_str());
      text(buf, cx, baseline + kHintY, fTitle, C.muted, textdatum_t::middle_center);
    }
  }

  // --- Karten: quer rechts daneben, hochkant unter der Zahl -----------------------------
  int y = portrait ? below : kContentTop;
  constexpr int gap = 16;
  if (snap.machineEnabled) y += cardMachine(rightX, y, rightW) + gap;
  if (snap.scaleEnabled) y += cardScale(rightX, y, rightW) + gap;
  if (!snap.machineEnabled || contentBottom - y > 320) y += cardMeters(rightX, y, rightW) + gap;
  cardHistory(rightX, y, rightW, contentBottom - y);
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
  text(TR("Was soll gelernt werden?", "What should be learned?", "Que faut-il apprendre ?", "¿Qué se debe aprender?", "Cosa imparare?"), kMargin, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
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
  tile(tx, ty, w, h, TR("PUMPE", "PUMP", "POMPE", "BOMBA", "POMPA"), TR("Ruhe + ein Bezug", "silence + one shot", "silence + une extraction", "silencio + una extracción", "silenzio + un’erogazione"), C.accent, C.dark, Act::LearnPump, iconCup);
  pos(1, tx, ty);
  tile(tx, ty, w, h, TR("MÜHLE", "GRINDER", "MOULIN", "MOLINO", "MACININO"), TR("mahlen lassen", "let it grind", "laisser moudre", "dejar moler", "lascia macinare"), C.raised, C.text, Act::LearnGrinder, iconGrinder);
  pos(2, tx, ty);
  tile(tx, ty, w, h, TR("STÖRGERÄUSCH", "NOISE", "BRUIT", "RUIDO", "RUMORE"), TR("z. B. Milchaufschäumer", "e.g. milk frother", "p. ex. mousseur à lait", "p. ej. espumador de leche", "es. montalatte"), C.raised, C.text,
       Act::LearnNoise, [](int cx, int cy, int s, uint16_t c, uint16_t) { iconNoise(cx, cy, s, c); });
  font(fText);
  text(fit(TR("Jede Aufnahme misst zuerst 3 s Ruhe – die Reihenfolge ist egal.", "Every recording first measures 3 s of silence – the order does not matter.", "Chaque enregistrement mesure d’abord 3 s de silence – l’ordre n’a pas d’importance.", "Cada grabación mide primero 3 s de silencio; el orden da igual.", "Ogni registrazione misura prima 3 s di silenzio – l’ordine non conta."), scrW - 2 * kMargin), kMargin,
       barY - 40, fText, C.muted, textdatum_t::middle_left);
  const BarButton b[] = {{TR("ZURÜCK", "BACK", "RETOUR", "VOLVER", "INDIETRO"), C.raised, C.text, Act::Back}};
  buttonBar(b, 1);
}

void drawResetMenu() {
  text(TR("Was soll auf 0?", "What should be reset?", "Que remettre à 0 ?", "¿Qué poner a 0?", "Cosa azzerare?"), kMargin, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
  const int y = kContentTop + 70;
  constexpr int gap = 20;
  const int fullW = scrW - 2 * kMargin;
  const int h1 = 200;
  tile(kMargin, y, fullW, h1, TR("ALLES AUF 0", "RESET ALL", "TOUT À 0", "TODO A 0", "AZZERA TUTTO"), TR("Bezugszeit, Mahldauer, Gewicht und Timer der Waage", "shot time, grind time, weight and scale timer", "durée, temps de mouture, poids et minuteur de la balance", "tiempo, tiempo de molienda, peso y temporizador de la báscula", "tempo, tempo di macinatura, peso e timer della bilancia"), C.accent, C.dark,
       Act::ResetAll, nullptr);
  const int y2 = y + h1 + gap;
  const int avail = barY - 24 - y2;
  // quer nebeneinander, hochkant untereinander
  const int w = portrait ? fullW : (fullW - 2 * gap) / 3;
  const int h2 = portrait ? std::min(200, (avail - 2 * gap) / 3) : avail;
  auto px = [&](int i) { return portrait ? kMargin : kMargin + i * (w + gap); };
  auto py = [&](int i) { return portrait ? y2 + i * (h2 + gap) : y2; };
  tile(px(0), py(0), w, h2, TR("BEZUGSZEIT", "SHOT TIME", "DURÉE", "TIEMPO", "TEMPO"), TR("nur hier am Display", "only on this display", "seulement sur cet écran", "solo en esta pantalla", "solo su questo display"), C.raised, C.text, Act::ResetTimer, nullptr);
  tile(px(1), py(1), w, h2, TR("GEWICHT", "WEIGHT", "POIDS", "PESO", "PESO"), TR("Waage tarieren", "tare the scale", "tarer la balance", "tarar la báscula", "tara la bilancia"), C.raised, C.text, Act::ResetTare, nullptr);
  tile(px(2), py(2), w, h2, TR("WAAGEN-ZEIT", "SCALE TIME", "TEMPS BALANCE", "TIEMPO BÁSCULA", "TEMPO BILANCIA"), TR("Timer der Waage", "scale timer", "minuteur de la balance", "temporizador de la báscula", "timer della bilancia"), C.raised, C.text, Act::ResetScale, nullptr);
  const BarButton b[] = {{TR("ZURÜCK", "BACK", "RETOUR", "VOLVER", "INDIETRO"), C.raised, C.text, Act::Back}};
  buttonBar(b, 1);
}

// ---------------------------------------------------------------------------
// Teach
// ---------------------------------------------------------------------------
const char* teachTitle(TeachMode m) {
  switch (m) {
    case TeachMode::Pump:    return TR("Teach: Pumpe", "Teach: pump", "Apprentissage : pompe", "Aprendizaje: bomba", "Apprendimento: pompa");
    case TeachMode::Noise:   return TR("Teach: Störgeräusch", "Teach: noise", "Apprentissage : bruit", "Aprendizaje: ruido", "Apprendimento: rumore");
    case TeachMode::Grinder: return TR("Teach: Mühle", "Teach: grinder", "Apprentissage : moulin", "Aprendizaje: molino", "Apprendimento: macinino");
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
    text(TR("Fortschritt", "Progress", "Progression", "Progreso", "Avanzamento"), x, 372 + oy, fBold, C.muted, textdatum_t::middle_left);
    bar(x + 200, 360 + oy, w - 200, 24, snap.teachProgress, -1.0f, C.accent);

    // Mikrofonpegel -90..0 dBFS; Marke = Auslöseschwelle für "Pumpe läuft"
    const bool showBg = snap.teachPhase == TeachPhase::WaitPump || snap.teachPhase == TeachPhase::RecordPump;
    const float trigger = snap.teachBgDb + cfg::kTeachPumpTriggerDb;
    auto norm = [](float db) { return (db + 90.0f) / 90.0f; };
    text(TR("Pegel", "Level", "Niveau", "Nivel", "Livello"), x, 430 + oy, fBold, C.muted, textdatum_t::middle_left);
    bar(x + 200, 416 + oy, w - 200, 28, norm(snap.teachLiveDb), showBg ? norm(trigger) : -1.0f,
        showBg && snap.teachLiveDb >= trigger ? C.ok : C.accent);

    char buf[80];
    if (snap.teachPhase == TeachPhase::RecordPump) {
      snprintf(buf, sizeof(buf), TR("Aufnahme %.1f s   ·   Pegel %.1f dB", "Recording %.1f s   ·   level %.1f dB", "Enregistrement %.1f s   ·   niveau %.1f dB", "Grabación %.1f s   ·   nivel %.1f dB", "Registrazione %.1f s   ·   livello %.1f dB"), snap.teachRecordedMs / 1000.0f,
               snap.teachLiveDb);
    } else if (showBg) {
      snprintf(buf, sizeof(buf), TR("Pegel %.1f dB   ·   Hintergrund %.1f dB", "Level %.1f dB   ·   background %.1f dB", "Niveau %.1f dB   ·   fond %.1f dB", "Nivel %.1f dB   ·   fondo %.1f dB", "Livello %.1f dB   ·   fondo %.1f dB"), snap.teachLiveDb, snap.teachBgDb);
    } else {
      snprintf(buf, sizeof(buf), TR("Pegel %.1f dB", "Level %.1f dB", "Niveau %.1f dB", "Nivel %.1f dB", "Livello %.1f dB"), snap.teachLiveDb);
    }
    font(fText);
    text(fit(buf, w - 200), x + 200, 486 + oy, fText, C.muted, textdatum_t::middle_left);
  } else {
    // --- Ergebnis ---------------------------------------------------------------
    const TeachResult& r = snap.teachResult;
    const char* title;
    uint16_t col;
    switch (r.quality) {
      case TeachQuality::Ok:      title = TR("Aufnahme OK", "Recording OK", "Enregistrement OK", "Grabación correcta", "Registrazione OK");             col = C.ok;   break;
      case TeachQuality::Warning: title = TR("OK mit Einschränkungen", "OK with limitations", "OK avec réserves", "Correcta con limitaciones", "OK con limitazioni"); col = C.warn; break;
      default:                    title = TR("Nicht verwendbar", "Not usable", "Inutilisable", "No utilizable", "Non utilizzabile");        col = C.err;  break;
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
    // Messwerte (auf der Webseite unter "Messwerte")
    char det[256];
    int len = snprintf(det, sizeof(det), TR("Hörbar %.1f s  ·  Abstand %.1f dB  ·  Hintergrund ±%.1f dB  ·  Übersteuerung %.2f %%  ·  %u Klangbilder für die KI", "Audible %.1f s  ·  margin %.1f dB  ·  background ±%.1f dB  ·  clipping %.2f %%  ·  %u sound frames for the AI", "Audible %.1f s  ·  écart %.1f dB  ·  fond ±%.1f dB  ·  saturation %.2f %%  ·  %u empreintes pour l’IA", "Audible %.1f s  ·  margen %.1f dB  ·  fondo ±%.1f dB  ·  saturación %.2f %%  ·  %u muestras para la IA", "Udibile %.1f s  ·  margine %.1f dB  ·  fondo ±%.1f dB  ·  saturazione %.2f %%  ·  %u campioni per l’IA"),
                       r.activeSeconds, r.snrDb, r.bgStdDb, r.clipRatio * 100.0f, (unsigned)r.trainFrames);
    if (r.clsReady && len < (int)sizeof(det)) {
      len += snprintf(det + len, sizeof(det) - len, TR("  ·  bisher als Pumpe erkannt %.0f %%", "  ·  recognised as pump so far %.0f %%", "  ·  reconnu comme pompe jusqu’ici %.0f %%", "  ·  reconocido como bomba hasta ahora %.0f %%", "  ·  riconosciuto come pompa finora %.0f %%"), r.clsAsPump * 100.0f);
    }
    if (snap.teachMode == TeachMode::Pump && len < (int)sizeof(det)) {
      snprintf(det + len, sizeof(det) - len, TR("  ·  längste Pause %.1f s  ·  Schwankung ±%.1f dB (Grenze %.1f)  ·  Ausschaltverz. %u ms", "  ·  longest pause %.1f s  ·  fluctuation ±%.1f dB (limit %.1f)  ·  off delay %u ms", "  ·  pause la plus longue %.1f s  ·  variation ±%.1f dB (limite %.1f)  ·  délai d’arrêt %u ms", "  ·  pausa más larga %.1f s  ·  variación ±%.1f dB (límite %.1f)  ·  retardo de apagado %u ms", "  ·  pausa più lunga %.1f s  ·  oscillazione ±%.1f dB (limite %.1f)  ·  ritardo spegn. %u ms"), r.longestPauseMs / 1000.0f, r.pumpSteadiness,
               r.profile.steadyThreshold, (unsigned)r.suggestedOffDelayMs);
    }
    if (y < maxY - 28) {
      canvas.drawFastHLine(x + 32, y + 4, w - 64, C.line);
      font(fSmall);
      canvas.setTextColor(C.muted);
      drawWrapped(det, x + 32, y + 16, w - 64, 28, maxY + 8);
    }
  }

  // Buttons je nach Phase (Logik wie beim CoreS3)
  const bool usable = done && snap.teachResult.quality != TeachQuality::Error;
  const bool pumpMode = snap.teachMode == TeachMode::Pump;
  const bool grinderMode = snap.teachMode == TeachMode::Grinder;
  const bool learned = snap.profileValid && !snap.profileDefault;
  BarButton b[4];
  int n = 0;
  if (snap.teachPhase == TeachPhase::RecordPump) b[n++] = {TR("FERTIG", "DONE", "TERMINÉ", "LISTO", "FATTO"), C.ok, C.dark, Act::TeachFinish};
  if (usable && !(grinderMode && snap.grinderCount >= cfg::kMaxGrinders)) {
    const char* label = pumpMode && learned                   ? TR("ERSETZEN", "REPLACE", "REMPLACER", "SUSTITUIR", "SOSTITUISCI")
                        : grinderMode && snap.grinderCount > 0 ? TR("NEUE MÜHLE", "NEW GRINDER", "NOUVEAU MOULIN", "NUEVO MOLINO", "NUOVO MACININO")
                                                                : TR("SPEICHERN", "SAVE", "ENREGISTRER", "GUARDAR", "SALVA");
    b[n++] = {label, C.ok, C.dark, Act::TeachSave};
  }
  const bool canAdd = usable && (pumpMode ? learned : grinderMode ? snap.grinderCount > 0 : snap.noiseCount > 0);
  if (canAdd) b[n++] = {TR("ERGÄNZEN", "ADD", "AJOUTER", "AÑADIR", "AGGIUNGI"), C.accent, C.dark, Act::TeachAdd};
  if (done && !canAdd) b[n++] = {TR("WIEDERHOLEN", "REPEAT", "RECOMMENCER", "REPETIR", "RIPETI"), C.raised, C.text, Act::TeachRetry};
  b[n++] = {done ? TR("VERWERFEN", "DISCARD", "REJETER", "DESCARTAR", "SCARTA") : TR("ABBRECHEN", "CANCEL", "ANNULER", "CANCELAR", "ANNULLA"), C.err, C.text, Act::TeachCancel};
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
    const bool sel = t == parentTab(tab);
    int x, y, w, h;
    if (portrait) {
      constexpr int cols = kTabCols, gap = 8;
      w = (scrW - 2 * kMargin - (cols - 1) * gap) / cols;
      h = kTabH;
      x = kMargin + (i % cols) * (w + gap);
      y = kContentTop + (i / cols) * (h + gap);
    } else {
      constexpr int gap = 8;
      w = kSideW;
      h = std::min(64, (scrH - 16 - kBarH - 12 - kContentTop + gap) / count - gap);  // alle Reiter über dem ZURÜCK-Button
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
    const BarButton b[] = {{TR("ZURÜCK", "BACK", "RETOUR", "VOLVER", "INDIETRO"), C.accent, C.dark, Act::Back}};
    buttonBar(b, 1);
  } else {
    button(kMargin, scrH - 16 - kBarH, kSideW, kBarH, TR("ZURÜCK", "BACK", "RETOUR", "VOLVER", "INDIETRO"), C.accent, C.dark, Act::Back, 0, &fTitle);
  }
}

/// Rahmen einer Menüzeile. Quer: Bezeichnung links, Bedienelemente rechts daneben.
/// Hochkant: Bezeichnung oben über die volle Breite, Bedienelemente darunter.
struct RowFrame {
  int x, y, w;
  int ctlCy;   ///< Mitte der Bedienelemente
  int right;   ///< Bedienelemente von rechts nach links
};
/// Zeile als eigene Karte oder in einer gemeinsamen: Kopf mit großem Namen, Teile mit Trennlinie darüber.
enum class RowLook : uint8_t { Card, Head, Part };
RowLook rowLook = RowLook::Card;
uint16_t rowHeadCol = 0;  ///< Schriftfarbe des Kopfs

RowFrame rowFrame(int y, int h = rowH) {
  const int x = paneX, w = paneW;
  if (rowLook == RowLook::Card) card(x, y, w, h - 10);
  else if (rowLook == RowLook::Part) canvas.drawFastHLine(x + 24, y - 5, w - 48, C.line);
  const int ctlCy = portrait ? y + h - 10 - 44 : y + (h - 10) / 2;  // hochkant: Tasten (60 hoch) beginnen unter dem Hinweis
  return {x, y, w, ctlCy, x + w - 18};
}

/// Bezeichnung und Hinweis einer Zeile; right = linke Kante der Bedienelemente.
void rowLabels(const RowFrame& r, const char* labelLong, const char* label, const char* hint) {
  const int labelW = portrait ? r.w - 48 : r.right - r.x - 40;
  const bool head = rowLook == RowLook::Head;
  const int ly = portrait ? r.y + 28 : head && !*hint ? r.ctlCy : r.ctlCy - 15;
  const int hy = portrait ? r.y + 60 : r.ctlCy + 19;
  SmoothFont& f = head ? fTitle : rowLook == RowLook::Part ? fText : fBold;
  font(f);
  const char* l = canvas.textWidth(labelLong) <= labelW ? labelLong : label;
  text(fit(l, labelW), r.x + 24, ly, f, head ? rowHeadCol : C.text, textdatum_t::middle_left);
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
    button(right, ctlY, aw, ctlH, conf ? TR("SICHER?", "SURE?", "SÛR ?", "¿SEGURO?", "SICURO?") : actionLabel(it), bg, fg, Act::ItemAction,
           static_cast<int>(it));
    right -= 16;
  }
  // Wert: Schalter oder -/+ mit Anzeige
  const String value = itemValue(it);
  if (isToggle(it)) {
    right -= 96;
    const PendingToggle* pend = pendingToggle(it);
    toggleSwitch(right, cy - 26, pend ? pend->target : toggleState(it), pend != nullptr);
    // ganze Zeile bis zum Schalter (ohne Aktions-Button) schaltet um
    addZone(r.x, y, right + 96 + 20 - r.x, rowH - 10, Act::ItemToggle, static_cast<int>(it));
    // Zustandstext (z. B. "verbunden") links neben dem Schalter
    if (pend) {
      right -= 16;
      text(TR("schaltet …", "switching …", "commutation …", "cambiando …", "commutazione …"), right, cy, fText, C.accent, textdatum_t::middle_right);
      font(fText);
      right -= canvas.textWidth(TR("schaltet …", "switching …", "commutation …", "cambiando …", "commutazione …"));
    } else if (value != TR("an", "on", "marche", "encendido", "acceso") && value != TR("aus", "off", "arrêt", "apagado", "spento")) {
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
  button(r.right, r.ctlCy - 30, aw, 60, TR("WECHSELN", "CHANGE", "CHANGER", "CAMBIAR", "CAMBIA"), C.accent, C.dark, act);
  r.right -= 16;
  font(fBold);
  const String v = fit(value, 260);
  text(v, r.right, r.ctlCy, fBold, C.accent, textdatum_t::middle_right);
  r.right -= canvas.textWidth(v);
  rowLabels(r, label, label, hint);
}

/// Hängt formatierten Text an buf an (ohne Überlauf).
void appendf(char* buf, size_t size, const char* fmt, ...) {
  const size_t len = strlen(buf);
  if (len + 1 >= size) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf + len, size - len, fmt, ap);
  va_end(ap);
}

/// Button-Arten in Tab5-eigenen Zeilen.
enum class Style : uint8_t { Accent, Plain, Danger };
struct RowBtn {
  const char* label;
  Act act;
  int arg;
  Style style;
};

/**
 * Zeile mit eigenen Buttons rechts (im Array von links nach rechts) und einem
 * optionalen Wert davor. Danger-Buttons fragen nach (confirmTap) und zeigen dann TR("SICHER?", "SURE?", "SÛR ?", "¿SEGURO?", "SICURO?").
 */
void drawButtonRow(int y, const char* label, const char* hint, const String& value, const RowBtn* b, int n,
                   uint16_t valueCol, int h = rowH) {
  RowFrame r = rowFrame(y, h);
  constexpr int bh = 60, gap = 12;
  for (int i = n - 1; i >= 0; --i) {
    const bool danger = b[i].style == Style::Danger;
    const bool conf = danger && pending(b[i].act, b[i].arg);
    font(fBold);
    int w = std::max(130, (int)canvas.textWidth(b[i].label) + 40);
    if (danger) w = std::max(w, (int)canvas.textWidth(TR("SICHER?", "SURE?", "SÛR ?", "¿SEGURO?", "SICURO?")) + 40);  // Breite bleibt beim Nachfragen
    r.right -= w;
    uint16_t bg = C.raised, fg = C.text;
    if (b[i].style == Style::Accent) {
      bg = C.accent;
      fg = C.dark;
    } else if (danger) {
      bg = conf ? C.err : C.raised;
      fg = conf ? C.text : C.err;
    }
    button(r.right, r.ctlCy - bh / 2, w, bh, conf ? TR("SICHER?", "SURE?", "SÛR ?", "¿SEGURO?", "SICURO?") : b[i].label, bg, fg, b[i].act, b[i].arg);
    r.right -= gap;
  }
  if (value.length() && portrait) {  // neben der Bezeichnung, unten brauchen die Tasten den Platz
    font(fBold);
    const int room = r.w - 48;
    const String l = fit(label, room * 2 / 3);
    text(fit(value, room - canvas.textWidth(l) - 20), r.x + r.w - 24, r.y + 28, fBold, valueCol, textdatum_t::middle_right);
    return rowLabels(r, l.c_str(), l.c_str(), hint);
  }
  if (value.length()) {
    font(fBold);
    const int maxW = std::max(100, r.right - r.x - 260);
    const String v = fit(value, maxW);
    text(v, r.right - 4, r.ctlCy, fBold, valueCol, textdatum_t::middle_right);
    font(fBold);
    r.right -= canvas.textWidth(v) + 4;
  }
  rowLabels(r, label, label, hint);
}

/// Zeile nur mit Text und Wert (Information).
void drawInfoRow(int& y, const char* label, const char* hint, const String& value, uint16_t valueCol) {
  drawButtonRow(y, label, hint, value, nullptr, 0, valueCol, plainRowH);
  y += plainRowH;
}

/// Einträge des Menümodells einer Gruppe; skipLists: Mühlen/Störgeräusche (Tab5 zeigt sie einzeln).
void drawModelItems(int& y, SetGroup g, bool skipLists = false) {
  SetItem items[kMaxSetItems];
  const int n = buildItems(items, g);
  for (int i = 0; i < n; ++i) {
    if (skipLists && (items[i] == SetItem::Grinder || items[i] == SetItem::Noise)) continue;
    drawItemRow(items[i], y);
    y += rowH;
  }
}

/// Profil-Plätze aus dem letzten Bild (für Umbenennen: bisheriger Name).
SlotSummary slotList[cfg::kProfileSlots];

/// Ziel des Brühprofils: "18,0 g → 36,0 g  ·  28 s" (was bekannt ist).
String recipeTarget(float dose, float yield, float timeS) {
  char buf[64] = "";
  if (!isnan(dose)) appendf(buf, sizeof(buf), "%s g", decimal(dose).c_str());
  if (!isnan(yield)) appendf(buf, sizeof(buf), "%s%s g", buf[0] ? " → " : "", decimal(yield).c_str());
  if (!isnan(timeS)) appendf(buf, sizeof(buf), "%s%.0f s", buf[0] ? "  ·  " : "", timeS);
  return buf;
}

/// Überschrift innerhalb einer Liste.
void drawSection(int& y, const char* label) {
  text(label, paneX + 8, y + 24, fBold, C.muted, textdatum_t::middle_left);
  y += 52;
}

/// Hauptschalter für brewdb: ausgeschaltet sendet und holt das Gerät dort nichts, der Schlüssel bleibt gespeichert.
void drawBrewdbSwitch(int& y) {
  const brewdb::Config c = brewdb::config();
  RowFrame r = rowFrame(y);
  if (c.key[0]) {
    r.right -= 96;
    toggleSwitch(r.right, r.ctlCy - 26, c.enabled);
    addZone(r.right - 8, y, 96 + 26, rowH - 10, Act::BdToggle);
    r.right -= 16;
  }
  constexpr int aw = 170;
  r.right -= aw;
  button(r.right, r.ctlCy - 30, aw, 60, TR("SCHLÜSSEL", "KEY", "CLÉ", "CLAVE", "CHIAVE"), c.key[0] ? C.raised : C.accent, c.key[0] ? C.text : C.dark, Act::BdKey);
  r.right -= 16;
  const String hint = !c.key[0] ? String(TR("Schlüssel auf opencoffeelab.com erzeugen: Geräte", "create a key on opencoffeelab.com: Devices", "crée une clé sur opencoffeelab.com : Devices", "crea una clave en opencoffeelab.com: Devices", "crea una chiave su opencoffeelab.com: Devices"))
                      : c.enabled ? brewdb::stateText()
                                  : String(TR("ausgeschaltet, neue Bezüge werden nicht gesendet", "switched off, new shots are not sent", "désactivé, les extractions ne sont pas envoyées", "desactivado, las extracciones no se envían", "disattivato, le erogazioni non vengono inviate"));
  rowLabels(r, TR("Verbindung zu Open Coffee Lab", "Connection to Open Coffee Lab", "Connexion à Open Coffee Lab", "Conexión con Open Coffee Lab", "Connessione a Open Coffee Lab"), "Open Coffee Lab", hint.c_str());
  y += rowH;
}

/// Verbindung zu brewdb: Schlüssel, Ein/Aus, Nachladen von der SD-Karte.
void drawBrewdbLink(int& y) {
  const brewdb::Config c = brewdb::config();
  drawSection(y, "opencoffeelab.com");
  drawBrewdbSwitch(y);
  if (c.enabled && c.key[0] && shotlog::available()) {
    const brewdb::Import im = brewdb::importStatus();
    char v[24] = "";
    if (im.total) snprintf(v, sizeof(v), "%u / %u", (unsigned)im.done, (unsigned)im.total);
    const RowBtn ib[] = {{im.running ? TR("ANHALTEN", "STOP", "ARRÊTER", "DETENER", "FERMA") : TR("HOCHLADEN", "UPLOAD", "ENVOYER", "SUBIR", "CARICA"), Act::BdImport, im.running ? 1 : 0, im.running ? Style::Plain : Style::Danger}};
    drawButtonRow(y, TR("Vergangene Bezüge", "Past shots", "Extractions passées", "Extracciones anteriores", "Erogazioni passate"), TR("von der SD-Karte, mit dem Kaffee von damals", "from the SD card, with the coffee of that time", "de la carte SD, avec le café d’alors", "de la tarjeta SD, con el café de entonces", "dalla scheda SD, con il caffè di allora"), v, ib, 1, C.accent);
    y += rowH;
  }
}

/// Rezeptwerte, die sich ohne Brühprofil am Gerät einstellen lassen.
enum class Filt : uint8_t { Dose, Water, Bloom, BloomTime, Pours, Rate, Total, Press, Count };

void adjustRecipe(Filt f, int dir) {
  filter::Recipe r = snap.filterRecipe;
  const auto step = [dir](uint16_t& v, int by) { v = std::max(0, v + dir * by); };
  switch (f) {
    case Filt::Dose: r.doseG += dir * 0.5f; break;
    case Filt::Water: r.waterG += dir * 5.0f; break;
    case Filt::Bloom:
      r.bloomG += dir * 5.0f;
      if (r.bloomG > 0 && !r.bloomS) r.bloomS = 40;
      break;
    case Filt::BloomTime: r.bloomS = std::max(5, r.bloomS + dir * 5); break;
    case Filt::Pours: r.pours = std::max(1, r.pours + dir); break;
    case Filt::Rate: r.pourGs = r.pourGs <= 0 ? (dir > 0 ? 6.0f : 0.0f) : r.pourGs + dir * 0.5f; break;
    case Filt::Total: step(r.totalS, 5); break;
    case Filt::Press: r.pressS = std::max(5, r.pressS + dir * 5); break;
    default: return;
  }
  app().cmdFilterRecipe(snap.activeSlot, r);
}

/// Art der Zubereitung und, wenn geführt wird, Töne und Rezept.
void drawKind(int& y, const brewdb::Setup& s, bool on) {
  if (on && s.kindKnown && s.setupId == snap.setupId) {
    drawInfoRow(y, TR("Zubereitung", "Brew method", "Préparation", "Preparación", "Preparazione"), TR("vom Setup auf Open Coffee Lab", "from the setup on Open Coffee Lab", "selon le setup sur Open Coffee Lab", "del setup en Open Coffee Lab", "dal setup su Open Coffee Lab"), kindName(snap.kind), C.accent);
  } else {
    drawCycleRow(y, TR("Zubereitung", "Brew method", "Préparation", "Preparación", "Preparazione"),
                 snap.kind == filter::Kind::Filter ? TR("geführt mit der Waage, ohne Erkennung", "guided with the scale, no detection", "guidé avec la balance, sans détection", "guiado con la báscula, sin detección", "guidato con la bilancia, senza rilevamento")
                 : snap.kind == filter::Kind::Timed ? TR("geführt nur nach Zeit, ohne Waage", "guided by time only, no scale", "guidé au temps seul, sans balance", "guiado solo por tiempo, sin báscula", "guidato solo a tempo, senza bilancia")
                                                    : TR("Bezug wird erkannt", "shots are detected", "extraction détectée", "se detecta la extracción", "erogazione rilevata"),
                 kindName(snap.kind), Act::KindCycle);
    y += rowH;
  }
  if (!snap.filterOn) return;
  drawCycleRow(y, TR("Signaltöne", "Sounds", "Signaux sonores", "Sonidos", "Suoni"), TR("Ziel erreicht, Zeit um, fertig", "target reached, time up, done", "objectif atteint, temps écoulé, terminé", "objetivo, tiempo, listo", "obiettivo, tempo scaduto, fatto"), soundName(snap.filterSound), Act::SoundCycle);
  y += rowH;
}

void drawRecipeRows(int& y, bool fromProfile) {
  if (!snap.filterOn) return;
  const filter::Recipe& r = snap.filterRecipe;
  const bool timed = snap.kind == filter::Kind::Timed;
  drawSection(y, TR("Rezept", "Recipe", "Recette", "Receta", "Ricetta"));
  const auto row = [&](Filt f, const char* label, const char* hint, const String& value) {
    const RowBtn b[] = {{"–", Act::FiltMinus, static_cast<int>(f), Style::Plain}, {"+", Act::FiltPlus, static_cast<int>(f), Style::Plain}};
    if (fromProfile) return drawInfoRow(y, label, hint, value, C.accent);
    drawButtonRow(y, label, hint, value, b, 2, C.accent);
    y += rowH;
  };
  const String g = " g";
  row(Filt::Dose, TR("Kaffee", "Coffee", "Café", "Café", "Caffè"), "", decimal(r.doseG) + g);
  char ratio[24];
  snprintf(ratio, sizeof(ratio), "1:%s", decimal(r.waterG / r.doseG).c_str());
  row(Filt::Water, TR("Wasser", "Water", "Eau", "Agua", "Acqua"), ratio, String(lroundf(r.waterG)) + g);
  if (r.planned) {
    drawInfoRow(y, TR("Güsse", "Pours", "Versements", "Vertidos", "Versate"), TR("Zeiten und Mengen aus dem Ablauf im Brühprofil", "times and amounts from the steps in the profile", "temps et quantités selon les étapes du profil", "tiempos y cantidades de los pasos del perfil", "tempi e quantità dalle fasi del profilo"), String(r.planned), C.accent);
  } else {
    row(Filt::Bloom, "Blooming", TR("erstes Wasser zum Quellen, 0 = ohne", "first water to wet the grounds, 0 = none", "première eau pour mouiller, 0 = sans", "primera agua para humedecer, 0 = sin", "prima acqua per bagnare, 0 = senza"), String(lroundf(r.bloomG)) + g);
    if (r.bloomG > 0) row(Filt::BloomTime, TR("Blooming-Zeit", "Bloom time", "Durée de préinfusion", "Tiempo de preinfusión", "Tempo di preinfusione"), "", formatClock(r.bloomS * 1000UL));
    row(Filt::Pours, TR("Güsse", "Pours", "Versements", "Vertidos", "Versate"), TR("ohne Blooming", "without the bloom", "sans la préinfusion", "sin la preinfusión", "senza la preinfusione"), String(r.pours));
  }
  if (!timed) row(Filt::Rate, TR("Gießgeschwindigkeit", "Pour rate", "Vitesse de versement", "Velocidad de vertido", "Velocità di versata"), TR("Zielbereich beim Gießen", "target range while pouring", "plage visée en versant", "rango objetivo al verter", "intervallo obiettivo durante la versata"), r.pourGs > 0 ? decimal(r.pourGs) + " g/s" : String("–"));
  row(Filt::Total, TR("Gesamtzeit", "Total time", "Temps total", "Tiempo total", "Tempo totale"), "", r.totalS ? formatClock(r.totalS * 1000UL) : String("–"));
  if (timed) row(Filt::Press, TR("Pressen", "Press", "Presser", "Presionar", "Premere"), TR("am Ende, in der Gesamtzeit enthalten", "at the end, part of the total time", "à la fin, compris dans le temps total", "al final, incluido en el total", "alla fine, incluso nel totale"), formatClock(r.pressS * 1000UL));
}

/// Reiter "Kaffee": was gerade zubereitet wird. Setup, Kaffee und Brühprofil, darunter die Werte des Profils.
void drawBrew(int& y) {
  const brewdb::Config c = brewdb::config();
  const bool on = c.enabled && c.key[0];
  const RowBtn setupBtn[] = {{TR("WECHSELN", "CHANGE", "CHANGER", "CAMBIAR", "CAMBIA"), Act::Tab, static_cast<int>(Tab::Setups), Style::Accent}};
  if (!on) {
    drawButtonRow(y, "Setup", "", snap.profileName, setupBtn, 1, C.accent);
    y += rowH;
    drawKind(y, brewdb::Setup{}, false);
    drawRecipeRows(y, false);
    drawInfoRow(y, TR("Setup, Kaffee und Brühprofil", "Setup, coffee and brew profile", "Setup, café et profil", "Setup, café y perfil", "Setup, caffè e profilo"),
                c.key[0] ? TR("kommen von opencoffeelab.com, die Verbindung ist ausgeschaltet", "come from opencoffeelab.com, the connection is switched off", "viennent d’opencoffeelab.com, la connexion est désactivée", "vienen de opencoffeelab.com, la conexión está desactivada", "arrivano da opencoffeelab.com, la connessione è disattivata")
                         : TR("kommen von opencoffeelab.com, dafür unten Schlüssel eintragen", "come from opencoffeelab.com, enter the key below", "viennent d’opencoffeelab.com, saisis la clé ci-dessous", "vienen de opencoffeelab.com, introduce la clave abajo", "arrivano da opencoffeelab.com, inserisci la chiave qui sotto"), "", C.muted);
  } else {
    brewdb::refresh();
    brewdb::keepWarm();
    const brewdb::Setup s = brewdb::setup();
    const char* loading = TR("lädt …", "loading …", "chargement …", "cargando …", "caricamento …");
    const char* none = TR("nicht gewählt", "not selected", "non choisi", "sin elegir", "non scelto");
    drawSection(y, TR("Ausrüstung", "Equipment", "Équipement", "Equipo", "Attrezzatura"));
    // Ohne Antwort von brewdb zählt, was am Gerät gewählt ist
    drawButtonRow(y, "Setup", s.setupSub.c_str(), s.setupId ? s.setupName : snap.setupId ? String(snap.profileName) : String(s.known ? none : loading), setupBtn, 1,
                  s.setupId || snap.setupId ? C.accent : C.muted);
    y += rowH;
    drawKind(y, s, true);
    drawSection(y, TR("Kaffee", "Coffee", "Café", "Café", "Caffè"));
    const RowBtn coffeeBtn[] = {{TR("WECHSELN", "CHANGE", "CHANGER", "CAMBIAR", "CAMBIA"), Act::BdCoffees, 0, Style::Accent}};
    drawButtonRow(y, TR("Kaffee", "Coffee", "Café", "Café", "Caffè"), s.roaster.c_str(),
                  s.coffee.length() ? s.coffee : String(s.known ? TR("nicht gewählt", "not selected", "non choisi", "sin elegir", "non scelto") : loading), coffeeBtn, 1, s.coffee.length() ? C.accent : C.muted);
    y += rowH;
    const RowBtn recipeBtn[] = {{TR("WÄHLEN", "SELECT", "CHOISIR", "ELEGIR", "SCEGLI"), Act::BdRecipes, 0, Style::Accent}};
    drawButtonRow(y, TR("Brühprofil", "Brew profile", "Profil d’infusion", "Perfil de extracción", "Profilo di estrazione"), (s.portafilter.length() ? s.portafilter : s.recipeBasket).c_str(),
                  s.recipe.length() ? s.recipe : String(s.known ? TR("keins", "none", "aucun", "ninguno", "nessuno") : loading),
                  recipeBtn, 1, s.recipeElsewhere ? C.warn : s.recipe.length() ? C.accent : C.muted);
    y += rowH;
    if (s.recipeElsewhere) {
      const RowBtn copyBtn[] = {{TR("KOPIEREN", "COPY", "COPIER", "COPIAR", "COPIA"), Act::BdCopyCurrent, 0, Style::Accent}};
      drawButtonRow(y, TR("gehört zu einem anderen Setup", "belongs to another setup", "appartient à un autre setup", "pertenece a otro setup", "appartiene a un altro setup"),
                    TR("KOPIEREN legt eins für dieses Setup an", "COPY creates one for this setup", "COPIER en crée un pour ce setup", "COPIAR crea uno para este setup", "COPIA ne crea uno per questo setup"), "", copyBtn, 1, C.warn);
      y += rowH;
    }
    // Das Brühprofil bringt Mahlgrad, Mahldauer und Ziel mit
    drawSection(y, TR("Werte zum Brühen", "Brew values", "Valeurs d’infusion", "Valores de extracción", "Valori di estrazione"));
    const bool compare = s.recipe.length() && !s.recipeElsewhere;  // Mahlgrade gelten nur für ihre Mühle
    const bool differs = compare && s.recipeGrind.length() && s.grind != s.recipeGrind;
    const bool canSave = compare && s.recipeMine && s.grind.length() && s.grind != s.recipeGrind;
    String grindHint = s.grinder;
    if (differs) grindHint = String(TR("im Brühprofil: ", "in the profile: ", "dans le profil : ", "en el perfil: ", "nel profilo: ")) + s.recipeGrind;
    else if (compare && s.grind.length() && s.grind == s.recipeGrind) grindHint = String(TR("wie im Brühprofil", "as in the profile", "comme dans le profil", "como en el perfil", "come nel profilo")) + (s.grinder.length() ? "  ·  " + s.grinder : String());
    RowBtn grindBtn[2];
    int n = 0;
    if (canSave) grindBtn[n++] = {TR("INS PROFIL", "TO PROFILE", "AU PROFIL", "AL PERFIL", "NEL PROFILO"), Act::BdGrindSave, 0, Style::Plain};
    grindBtn[n++] = {TR("ÄNDERN", "CHANGE", "MODIFIER", "CAMBIAR", "MODIFICA"), Act::BdGrind, 0, Style::Accent};
    drawButtonRow(y, TR("Mahlgrad", "Grind setting", "Mouture", "Molienda", "Macinatura"), grindHint.c_str(),
                  s.grind.length() ? s.grind : String(s.known ? "–" : loading), grindBtn, n, s.grind.length() ? (differs ? C.warn : C.accent) : C.muted);
    y += rowH;
    // Mahldauer: Einstellung der Mühle, daneben was das Mikrofon zuletzt gemessen hat
    const auto same = [](float a, float b) { return (isnan(a) && isnan(b)) || fabsf(a - b) < 0.005f; };
    const bool set = !isnan(s.grindTimeS), inRecipe = compare && !isnan(s.recipeGrindTimeS);
    const bool timeDiffers = inRecipe && !same(s.grindTimeS, s.recipeGrindTimeS);
    const float measured = snap.lastGrindMs ? roundf(snap.lastGrindMs / 100.0f) / 10.0f : NAN;
    String timeHint;
    if (timeDiffers) timeHint = String(TR("im Brühprofil: ", "in the profile: ", "dans le profil : ", "en el perfil: ", "nel profilo: ")) + grindSeconds(s.recipeGrindTimeS) + " s";
    else if (set && inRecipe) timeHint = TR("wie im Brühprofil", "as in the profile", "comme dans le profil", "como en el perfil", "come nel profilo");
    if (!isnan(measured)) timeHint += String(timeHint.length() ? "  ·  " : "") + TR("zuletzt gemessen: ", "last measured: ", "dernière mesure : ", "última medición: ", "ultima misura: ") + decimal(measured) + " s";
    RowBtn timeBtn[3];
    n = 0;
    if (compare && s.recipeMine && set && !same(s.grindTimeS, s.recipeGrindTimeS)) timeBtn[n++] = {TR("INS PROFIL", "TO PROFILE", "AU PROFIL", "AL PERFIL", "NEL PROFILO"), Act::BdGrindSave, 0, Style::Plain};
    if (!isnan(measured) && !(fabsf(measured - s.grindTimeS) < 0.08f)) timeBtn[n++] = {TR("MESSWERT", "MEASURED", "MESURE", "MEDIDA", "MISURA"), Act::BdGrindMeasured, 0, Style::Plain};
    timeBtn[n++] = {TR("ÄNDERN", "CHANGE", "MODIFIER", "CAMBIAR", "MODIFICA"), Act::BdGrindTime, 0, Style::Accent};
    drawButtonRow(y, TR("Mahldauer", "Grind time", "Durée de mouture", "Tiempo de molienda", "Tempo di macinatura"), timeHint.c_str(),
                  set ? grindSeconds(s.grindTimeS) + " s" : String(s.known ? "–" : loading), timeBtn, n, set ? (timeDiffers ? C.warn : C.accent) : C.muted);
    y += rowH;
    const String target = recipeTarget(s.doseG, s.yieldG, s.timeS);
    if (snap.filterOn) {
      drawRecipeRows(y, s.guided);
    } else if (target.length()) {
      drawInfoRow(y, TR("Ziel", "Target", "Objectif", "Objetivo", "Obiettivo"), "", target, C.accent);
    }
  }
  drawBrewdbLink(y);
}

/// Nummern der Setups aus dem letzten Bild (für die Buttons).
std::vector<uint32_t> setupIds;
/// Alle Plätze belegt: Für dieses Setup wird gerade ein Platz gesucht (0 = nein).
uint32_t replaceFor = 0;

/// Ist das Eingelernte eines Platzes auf brewdb gesichert? "" = unbekannt oder nichts eingelernt
const char* soundText(uint8_t slot) {
  switch (brewdb::soundState(slot)) {
    case soundsync::State::Saved:    return TR("auf Open Coffee Lab gesichert", "saved on Open Coffee Lab", "sauvegardé sur Open Coffee Lab", "guardado en Open Coffee Lab", "salvato su Open Coffee Lab");
    case soundsync::State::Upload:   return TR("noch nicht auf Open Coffee Lab gesichert", "not saved on Open Coffee Lab yet", "pas encore sauvegardé sur Open Coffee Lab", "aún no guardado en Open Coffee Lab", "non ancora salvato su Open Coffee Lab");
    case soundsync::State::Newer:    return TR("auf Open Coffee Lab liegen neuere Aufnahmen", "newer recordings on Open Coffee Lab", "enregistrements plus récents sur Open Coffee Lab", "hay grabaciones más nuevas en Open Coffee Lab", "registrazioni più recenti su Open Coffee Lab");
    case soundsync::State::Conflict: return TR("auf Open Coffee Lab liegen andere: Welche sollen gelten?", "Open Coffee Lab has different ones: which should apply?", "Open Coffee Lab en a d’autres : lesquels garder ?", "Open Coffee Lab tiene otras: ¿cuáles valen?", "su Open Coffee Lab ce ne sono altre: quali valgono?");
    default: return "";
  }
}
/// Höhe der Zeile dazu, 0 = keine.
int soundRowH(uint8_t slot) {
  const soundsync::State s = brewdb::soundState(slot);
  return !soundText(slot)[0] ? 0 : s == soundsync::State::Newer || s == soundsync::State::Conflict ? rowH : plainRowH;
}

/// Was ein Platz gelernt hat: "Pumpe: 2 Aufnahmen, Qualität 83 · 1 Mühle".
void learnedHint(char* hint, size_t size, const SlotSummary& sl) {
  if (sl.isDefault) appendf(hint, size, TR("Pumpe noch nicht eingelernt", "pump not learned yet", "pompe pas encore apprise", "bomba aún no aprendida", "pompa non ancora appresa"));
  else appendf(hint, size, TR("Pumpe: %u Aufnahme(n), Qualität %.0f", "Pump: %u recording(s), quality %.0f", "Pompe : %u enregistrement(s), qualité %.0f", "Bomba: %u grabación(es), calidad %.0f", "Pompa: %u registrazione/i, qualità %.0f"), sl.recordings, sl.quality);
  if (sl.grinderCount) appendf(hint, size, TR("  ·  %u Mühle(n)", "  ·  %u grinder(s)", "  ·  %u moulin(s)", "  ·  %u molino(s)", "  ·  %u macinino/i"), sl.grinderCount);
  if (sl.noiseCount) appendf(hint, size, TR("  ·  %u Störgeräusch(e)", "  ·  %u noise(s)", "  ·  %u bruit(s)", "  ·  %u ruido(s)", "  ·  %u rumore/i"), sl.noiseCount);
}

/// Zeile für einen Platz. Mit Setup kommt der Name von brewdb, sonst ist er frei wählbar.
/// Beim Setup stehen Maschine und Mühle darunter in eigenen Zeilen (drawGearRow).
void drawSlotRow(int& y, uint8_t i, bool active, const char* name, bool named, bool twice = false) {
  const SlotSummary& sl = slotList[i];
  const bool parts = !named && (sl.gear.machineId || sl.gear.grinderId);
  char label[96], hint[160] = "";
  snprintf(label, sizeof(label), "%s%s", name, active ? TR("  – aktiv", "  – active", "  – actif", "  – activo", "  – attivo") : "");
  if (twice) appendf(hint, sizeof(hint), "%s", TR("doppelt, bitte eins löschen  ·  ", "duplicate, please delete one  ·  ", "en double, supprime-en un  ·  ", "duplicado, borra uno  ·  ", "doppio, eliminane uno  ·  "));
  const bool guided = sl.kind != filter::Kind::Espresso;  // nichts einzulernen
  if (guided) appendf(hint, sizeof(hint), "%s", kindName(sl.kind));
  else if (!parts) learnedHint(hint, sizeof(hint), sl);
  else if (sl.noiseCount) appendf(hint, sizeof(hint), TR("%u Störgeräusch(e) gelernt", "%u noise(s) learned", "%u bruit(s) appris", "%u ruido(s) aprendido(s)", "%u rumore/i appreso/i"), sl.noiseCount);
  RowBtn b[4];
  int n = 0;
  const bool empty = sl.isDefault && !sl.grinderCount && !sl.noiseCount;
  if (!active) b[n++] = {TR("WÄHLEN", "SELECT", "CHOISIR", "ELEGIR", "SCEGLI"), Act::SlotSelect, i, Style::Accent};
  else if (!parts && !guided) b[n++] = {TR("EINLERNEN", "TEACH", "APPRENDRE", "APRENDER", "IMPARA"), Act::Teach, 0, sl.isDefault ? Style::Accent : Style::Plain};
  if (named) b[n++] = {TR("NAME", "NAME", "NOM", "NOMBRE", "NOME"), Act::SlotRename, i, Style::Plain};
  b[n++] = {TR("TEXT", "TEXT", "TEXTE", "TEXTO", "TESTO"), Act::SlotText, i, Style::Plain};
  // Beim aktiven Setup löscht man Maschine und Mühle einzeln
  if (sl.stored && !(active && (parts || (empty && sl.setupId)))) b[n++] = {TR("LÖSCHEN", "DELETE", "SUPPRIMER", "BORRAR", "ELIMINA"), Act::SlotDelete, i, Style::Danger};
  drawButtonRow(y, label, hint, "", b, n, C.accent);
  y += rowH;
}

bool gearLearned(uint8_t i, bool grinder) { return grinder ? slotList[i].gear.grinderLinked : !slotList[i].isDefault; }
/// Tasten gibt es nur am aktiven Setup oder zum Löschen einer Aufnahme.
int gearRowH(uint8_t i, bool active, bool grinder) { return slotList[i].kind == filter::Kind::Espresso && (active || gearLearned(i, grinder)) ? rowH : plainRowH; }

/// Maschine oder Mühle eines Setups mit ihren Aufnahmen. Sie gelten in jedem Setup mit diesem Gerät.
void drawGearRow(int& y, uint8_t i, bool active, bool grinder) {
  const SlotSummary& sl = slotList[i];
  const uint32_t id = grinder ? sl.gear.grinderId : sl.gear.machineId;
  if (!id) return;
  if (sl.kind != filter::Kind::Espresso) {
    drawInfoRow(y, grinder ? sl.gear.grinder : sl.gear.machine, grinder ? TR("Mühle", "grinder", "moulin", "molino", "macinino") : TR("Filterhalter", "brewer", "cafetière", "cafetera", "caffettiera"), "", C.accent);
    return;
  }
  const bool learned = gearLearned(i, grinder);
  char hint[160];
  snprintf(hint, sizeof(hint), "%s  ·  ", grinder ? TR("Mühle", "grinder", "moulin", "molino", "macinino") : TR("Maschine", "machine", "machine", "máquina", "macchina"));
  if (!learned) appendf(hint, sizeof(hint), "%s", grinder && sl.grinderCount ? TR("welche gelernte Mühle ist das? ZUORDNEN", "which learned grinder is it? ASSIGN", "quel moulin appris est-ce ? ASSOCIER", "¿qué molino aprendido es? ASIGNAR", "quale macinino appreso è? ASSEGNA")
                                                                     : TR("noch nicht eingelernt", "not learned yet", "pas encore appris", "aún no aprendido", "non ancora appreso"));
  else if (grinder) appendf(hint, sizeof(hint), "%s", TR("eingelernt", "learned", "appris", "aprendido", "appreso"));
  else appendf(hint, sizeof(hint), TR("%u Aufnahme(n), Qualität %.0f", "%u recording(s), quality %.0f", "%u enregistrement(s), qualité %.0f", "%u grabación(es), calidad %.0f", "%u registrazione/i, qualità %.0f"), sl.recordings, sl.quality);
  for (uint8_t k = 0; k < cfg::kProfileSlots; ++k) {
    const settings::GearLink& o = slotList[k].gear;
    if (k != i && o.setupId != sl.setupId && (grinder ? o.grinderId : o.machineId) == id) appendf(hint, sizeof(hint), "  ·  %s %s", TR("auch in", "also in", "aussi dans", "también en", "anche in"), slotList[k].name);
  }
  RowBtn b[3];
  int n = 0;
  if (active && grinder && !learned && sl.grinderCount) b[n++] = {TR("ZUORDNEN", "ASSIGN", "ASSOCIER", "ASIGNAR", "ASSEGNA"), Act::Tab, static_cast<int>(Tab::Learned), Style::Accent};
  if (active) b[n++] = {TR("EINLERNEN", "TEACH", "APPRENDRE", "APRENDER", "IMPARA"), grinder ? Act::LearnGrinder : Act::LearnPump, 0, learned || n ? Style::Plain : Style::Accent};
  if (learned) b[n++] = {TR("LÖSCHEN", "DELETE", "SUPPRIMER", "BORRAR", "ELIMINA"), Act::GearForget, i * 2 + grinder, Style::Danger};
  drawButtonRow(y, grinder ? sl.gear.grinder : sl.gear.machine, hint, "", b, n, C.accent);
  y += gearRowH(i, active, grinder);
}

/// Gemeinsame Karte für ein Setup mit so vielen Zeilen; das aktive ist umrandet.
void drawSetupCard(int y, int h, bool active) {
  h -= 10;
  if (active) {
    card(paneX, y, paneW, h, C.accent);
    canvas.fillSmoothRoundRect(paneX + 3, y + 3, paneW - 6, h - 6, kRadius - 3, C.card);
  } else {
    card(paneX, y, paneW, h);
  }
  rowLook = RowLook::Head;
  rowHeadCol = active ? C.accent : C.text;
}

/// Ganzes Setup auf einem Platz als eine Karte: Kopfzeile, Maschine, Mühle.
void drawSetupRows(int& y, uint8_t i, bool active, const char* name, bool twice) {
  const settings::GearLink& g = slotList[i].gear;
  drawSetupCard(y, rowH + (g.machineId ? gearRowH(i, active, false) : 0) + (g.grinderId ? gearRowH(i, active, true) : 0) + soundRowH(i), active);
  drawSlotRow(y, i, active, name, false, twice);
  rowLook = RowLook::Part;
  drawGearRow(y, i, active, false);
  drawGearRow(y, i, active, true);
  if (const int h = soundRowH(i)) {
    const char* label = TR("Aufnahmen", "Recordings", "Enregistrements", "Grabaciones", "Registrazioni");
    const bool conflict = brewdb::soundState(i) == soundsync::State::Conflict;
    // Bei verschiedenen Aufnahmen geht eine Seite verloren: nachfragen
    const RowBtn b[] = {{TR("LADEN", "LOAD", "CHARGER", "CARGAR", "CARICA"), Act::SoundLoad, i, conflict ? Style::Danger : Style::Accent},
                        {TR("SICHERN", "SAVE", "SAUVER", "GUARDAR", "SALVA"), Act::SoundSave, i, Style::Danger}};
    drawButtonRow(y, label, soundText(i), "", b, conflict ? 2 : brewdb::soundState(i) == soundsync::State::Newer ? 1 : 0, C.accent, h);
    y += h;
  }
  rowLook = RowLook::Card;
  y += 14;
}

/// Alle Plätze sind belegt: Welcher wird für das gewählte Setup frei?
void drawReplace(int& y, const String& name) {
  const RowBtn cancel[] = {{TR("ABBRECHEN", "CANCEL", "ANNULER", "CANCELAR", "ANNULLA"), Act::BdReplaceCancel, 0, Style::Plain}};
  drawButtonRow(y, name.c_str(), TR("Welches Setup soll vom Gerät? Auf Open Coffee Lab bleibt es.", "Which setup should leave the device? It stays on Open Coffee Lab.", "Quel setup retirer de l’appareil ? Il reste sur Open Coffee Lab.", "¿Qué setup sale del dispositivo? En Open Coffee Lab se queda.", "Quale setup togliere dal dispositivo? Su Open Coffee Lab resta."), "", cancel, 1, C.accent);
  y += rowH + 14;
  for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) {
    char hint[160] = "";
    learnedHint(hint, sizeof(hint), slotList[i]);
    const soundsync::State st = brewdb::soundState(i);
    const bool learned = !slotList[i].isDefault || slotList[i].grinderCount || slotList[i].noiseCount;
    if (learned) appendf(hint, sizeof(hint), "  ·  %s", soundText(i)[0] ? soundText(i) : TR("nicht auf Open Coffee Lab gesichert", "not saved on Open Coffee Lab", "pas sauvegardé sur Open Coffee Lab", "no guardado en Open Coffee Lab", "non salvato su Open Coffee Lab"));
    const RowBtn b[] = {{TR("ERSETZEN", "REPLACE", "REMPLACER", "REEMPLAZAR", "SOSTITUISCI"), Act::BdReplace, i, Style::Danger}};
    drawButtonRow(y, slotList[i].name, hint, learned && st != soundsync::State::Saved && st != soundsync::State::Newer ? TR("ungesichert", "unsaved", "non sauvé", "sin guardar", "non salvato") : "", b, 1, C.warn);
    y += rowH;
  }
}

/// Reiter "Setups": jede Maschine bzw. jeder Ort mit dem, was die Erkennung dafür gelernt hat.
void drawSetups(int& y) {
  uint8_t active = 0;
  app().slots(slotList, active);
  const brewdb::Config c = brewdb::config();
  const bool on = c.enabled && c.key[0];
  if (on) {
    brewdb::refresh();
    brewdb::keepWarm();
  }
  brewdb::Setup bd = brewdb::setup();
  if (replaceFor) {
    const auto g = std::find_if(bd.setups.begin(), bd.setups.end(), [](const brewdb::Gear& x) { return x.id == replaceFor; });
    if (on && g != bd.setups.end()) return drawReplace(y, g->name);
    replaceFor = 0;
  }
  // Das aktive Setup steht immer oben, sonst bleibt die Reihenfolge
  const uint32_t activeId = slotList[active].setupId;
  std::stable_partition(bd.setups.begin(), bd.setups.end(), [&](const brewdb::Gear& g) { return activeId && g.id == activeId; });
  uint8_t order[cfg::kProfileSlots] = {active};
  for (uint8_t i = 0, n = 1; i < cfg::kProfileSlots; ++i) {
    if (i != active) order[n++] = i;
  }
  // Ohne Verbindung zeigt das Gerät die Setups, zu denen es Aufnahmen hat
  bool linked = on && !bd.setups.empty();
  for (const SlotSummary& sl : slotList) linked |= on && sl.setupId;
  setupIds.clear();
  bool shown[cfg::kProfileSlots] = {};
  if (linked) {
    if (bd.setups.empty() || !activeId || bd.setups.front().id != activeId) {  // aktiver Platz, dessen Setup brewdb nicht (mehr) kennt
      shown[active] = true;
      if (activeId) drawSetupRows(y, active, true, slotList[active].name, false);
      else drawSlotRow(y, active, true, slotList[active].name, true);
    }
    for (const brewdb::Gear& g : bd.setups) {
      setupIds.push_back(g.id);
      int count = 0;
      const auto here = [&](uint8_t i) { return slotList[i].setupId == g.id; };
      for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) count += here(i);
      for (uint8_t i : order) {
        if (!here(i)) continue;
        shown[i] = true;
        String name = g.name;
        if (count > 1) name += " (" + String(std::count_if(slotList, slotList + i + 1, [&](const SlotSummary& sl) { return sl.setupId == g.id; })) + ")";  // dasselbe Setup auf mehreren Plätzen
        drawSetupRows(y, i, i == active, name.c_str(), count > 1);
      }
      if (!count) {
        const RowBtn b[] = {{TR("WÄHLEN", "SELECT", "CHOISIR", "ELEGIR", "SCEGLI"), Act::BdSetup, static_cast<int>(setupIds.size()) - 1, Style::Accent}};
        // Maschine oder Mühle können aus einem anderen Setup schon bekannt sein
        bool machine = false, grinder = false;
        for (const SlotSummary& sl : slotList) {
          machine |= g.machineId && sl.gear.machineId == g.machineId && !sl.isDefault;
          grinder |= g.grinderId && sl.gear.grinderId == g.grinderId && sl.gear.grinderLinked;
        }
        const bool online = (g.machineRev && !machine) || (g.grinderRev && !grinder) || g.setupRev;
        const String hint = String(g.kind != filter::Kind::Espresso ? kindName(g.kind) : online ? TR("eingelernt auf Open Coffee Lab, WÄHLEN lädt es", "learned on Open Coffee Lab, SELECT loads it", "appris sur Open Coffee Lab, CHOISIR le charge", "aprendido en Open Coffee Lab, ELEGIR lo carga", "appreso su Open Coffee Lab, SCEGLI lo carica")
                                   : machine && grinder ? TR("Maschine und Mühle schon eingelernt", "machine and grinder already learned", "machine et moulin déjà appris", "máquina y molino ya aprendidos", "macchina e macinino già appresi")
                                   : machine ? TR("Maschine schon eingelernt", "machine already learned", "machine déjà apprise", "máquina ya aprendida", "macchina già appresa")
                                   : grinder ? TR("Mühle schon eingelernt", "grinder already learned", "moulin déjà appris", "molino ya aprendido", "macinino già appreso")
                                             : TR("noch nicht eingelernt", "not learned yet", "pas encore appris", "aún no aprendido", "non ancora appreso")) + (g.sub.length() ? "  ·  " + g.sub : String());
        drawSetupCard(y, rowH, false);
        drawButtonRow(y, g.name.c_str(), hint.c_str(), "", b, 1, C.accent);
        rowLook = RowLook::Card;
        y += rowH + 14;
      }
    }
    for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) {
      if (shown[i] || !slotList[i].setupId) continue;
      shown[i] = true;
      drawSetupRows(y, i, i == active, slotList[i].name, false);
    }
    bool rest = false;
    for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) rest |= !shown[i] && slotList[i].stored;
    if (rest) drawSection(y, TR("Ohne Setup auf Open Coffee Lab", "Without a setup on Open Coffee Lab", "Sans setup sur Open Coffee Lab", "Sin setup en Open Coffee Lab", "Senza setup su Open Coffee Lab"));
  }
  for (uint8_t i : order) {
    if (shown[i] || (linked && !slotList[i].stored)) continue;
    char name[48];
    if (linked) snprintf(name, sizeof(name), "%s", slotList[i].name);
    else snprintf(name, sizeof(name), "%u. %s", i + 1, slotList[i].name);
    drawSlotRow(y, i, i == active, name, true);
  }
  if (on) {
    const int used = std::count_if(slotList, slotList + cfg::kProfileSlots, [](const SlotSummary& sl) { return sl.stored || sl.setupId; });
    drawInfoRow(y, TR("Plätze am Gerät", "Places on the device", "Emplacements", "Espacios", "Posti sul dispositivo"), TR("WÄHLEN holt ein Setup samt Aufnahmen von Open Coffee Lab", "SELECT gets a setup with its recordings from Open Coffee Lab", "CHOISIR charge setup et enregistrements depuis Open Coffee Lab", "ELEGIR trae un setup con sus grabaciones de Open Coffee Lab", "SCEGLI prende un setup con le registrazioni da Open Coffee Lab"),
                String(used) + " / " + String(cfg::kProfileSlots), C.muted);
    drawInfoRow(y, TR("Neues Setup", "New setup", "Nouveau setup", "Setup nuevo", "Nuovo setup"), TR("Maschine und Mühle auf opencoffeelab.com unter Geräte anlegen", "create machine and grinder on opencoffeelab.com under Devices", "crée machine et moulin sur opencoffeelab.com sous Devices", "crea máquina y molino en opencoffeelab.com en Devices", "crea macchina e macinino su opencoffeelab.com in Devices"), "Open Coffee Lab", C.muted);
  }
  drawInfoRow(y, TR("Sichern und übertragen", "Back up and transfer", "Sauvegarder et transférer", "Copia y transferencia", "Backup e trasferimento"), TR("mit Open Coffee Lab von selbst, als Datei über die Webseite", "automatically with Open Coffee Lab, as a file via the web page", "automatique avec Open Coffee Lab, en fichier via la page web", "automático con Open Coffee Lab, como archivo desde la web", "automatico con Open Coffee Lab, come file dalla pagina web"),
              TR("Webseite", "Web page", "Page web", "Página web", "Pagina web"), C.muted);
}

/// Reiter "Teach-in": Aufnahme, Parameter, Mühlen und Störgeräusche einzeln, KI, Pumpe zurücksetzen.
void drawLearned(int& y) {
  if (snap.filterOn) {
    drawInfoRow(y, kindName(snap.kind), TR("Hier wird nichts erkannt, es gibt nichts einzulernen", "Nothing is detected here, so there is nothing to teach", "Rien n’est détecté ici, rien à apprendre", "Aquí no se detecta nada, no hay nada que aprender", "Qui non si rileva nulla, niente da imparare"), "", C.muted);
    return;
  }
  uint8_t active = 0;
  app().slots(slotList, active);
  const settings::GearLink& gear = slotList[active].gear;
  const RowBtn learn[] = {{TR("EINLERNEN", "TEACH", "APPRENDRE", "APRENDER", "IMPARA"), Act::Teach, 0, Style::Accent}};
  drawButtonRow(y, TR("Neue Aufnahme", "New recording", "Nouvel enregistrement", "Grabación nueva", "Nuova registrazione"),
                TR("Pumpe, Mühle oder Störgeräusch", "pump, grinder or noise", "pompe, moulin ou bruit", "bomba, molino o ruido", "pompa, macinino o rumore"), "", learn, 1, C.accent);
  y += rowH;
  const RowBtn params[] = {{TR("ÄNDERN", "EDIT", "MODIFIER", "CAMBIAR", "MODIFICA"), Act::Tab, static_cast<int>(Tab::Detection), Style::Plain}};
  drawButtonRow(y, tabLabel(Tab::Detection),
                TR("Empfindlichkeit, Verzögerung, Mikrofon", "sensitivity, delay, microphone", "sensibilité, délai, micro", "sensibilidad, retardo, micrófono", "sensibilità, ritardo, microfono"), "", params, 1, C.accent);
  y += rowH;
  const String assign = String(TR("Ist das die ", "Is this the ", "Est-ce le ", "¿Es el ", "È il ")) + gear.grinder + "?";
  for (uint8_t i = 0; i < snap.grinderCount; ++i, y += rowH) {
    if (i == 0 && gear.grinderLinked) {  // heißt wie auf brewdb und gilt in jedem Setup mit dieser Mühle
      const RowBtn b[] = {{TR("LÖSCHEN", "DELETE", "SUPPRIMER", "BORRAR", "ELIMINA"), Act::GrinderDelete, i, Style::Danger}};
      drawButtonRow(y, gear.grinder, TR("Mühle dieses Setups – löst die Mühlen-Tara aus", "grinder of this setup – triggers the grinder tare", "moulin de ce setup – déclenche la tare du moulin", "molino de este setup – activa la tara del molino", "macinino di questo setup – attiva la tara macinino"), "", b, 1, C.accent);
      continue;
    }
    if (gear.grinderId && !gear.grinderLinked) {
      const RowBtn b[] = {{TR("ZUORDNEN", "ASSIGN", "ASSOCIER", "ASIGNAR", "ASSEGNA"), Act::GrinderLink, i, Style::Accent},
                          {TR("NAME", "NAME", "NOM", "NOMBRE", "NOME"), Act::GrinderRename, i, Style::Plain},
                          {TR("LÖSCHEN", "DELETE", "SUPPRIMER", "BORRAR", "ELIMINA"), Act::GrinderDelete, i, Style::Danger}};
      drawButtonRow(y, snap.grinderNames[i], assign.c_str(), "", b, 3, C.accent);
      continue;
    }
    const RowBtn b[] = {{TR("NAME", "NAME", "NOM", "NOMBRE", "NOME"), Act::GrinderRename, i, Style::Plain},
                        {TR("LÖSCHEN", "DELETE", "SUPPRIMER", "BORRAR", "ELIMINA"), Act::GrinderDelete, i, Style::Danger}};
    drawButtonRow(y, snap.grinderNames[i], TR("Mühle – löst die Mühlen-Tara aus", "grinder – triggers the grinder tare", "moulin – déclenche la tare du moulin", "molino – activa la tara del molino", "macinino – attiva la tara macinino"), "", b, 2, C.accent);
  }
  for (uint8_t i = 0; i < snap.noiseCount; ++i, y += rowH) {
    char label[32];
    snprintf(label, sizeof(label), TR("Störgeräusch %u", "Noise %u", "Bruit %u", "Ruido %u", "Rumore %u"), i + 1);
    const RowBtn b[] = {{TR("LÖSCHEN", "DELETE", "SUPPRIMER", "BORRAR", "ELIMINA"), Act::NoiseDelete, i, Style::Danger}};
    drawButtonRow(y, label, TR("wird ignoriert", "is ignored", "est ignoré", "se ignora", "viene ignorato"), "", b, 1, C.accent);
  }
  if (snap.noiseCount > 1) {
    const RowBtn b[] = {{TR("ALLE LÖSCHEN", "DELETE ALL", "TOUT SUPPRIMER", "BORRAR TODO", "ELIMINA TUTTI"), Act::NoiseClear, 0, Style::Danger}};
    drawButtonRow(y, TR("Alle Störgeräusche", "All noises", "Tous les bruits", "Todos los ruidos", "Tutti i rumori"), TR("löscht auch ihre KI-Trainingsdaten", "also deletes their AI training data", "supprime aussi leurs données d’entraînement IA", "también borra sus datos de entrenamiento de IA", "elimina anche i dati di addestramento IA"), "", b, 1, C.accent);
    y += rowH;
  }
  if (!snap.grinderCount && !snap.noiseCount) {
    drawInfoRow(y, TR("Keine Mühlen oder Störgeräusche", "No grinders or noises", "Aucun moulin ni bruit", "Sin molinos ni ruidos", "Nessun macinino o rumore"), TR("oben mit EINLERNEN aufnehmen", "record them with TEACH above", "à enregistrer avec APPRENDRE ci-dessus", "grábalos arriba con APRENDER", "registrali sopra con IMPARA"),
                "", C.muted);
  }
  char hint[112], value[40];
  if (snap.clsReady) {
    if (snap.clsAccuracy < 0.0f) snprintf(value, sizeof(value), "%s", TR("trainiert", "trained", "entraînée", "entrenada", "addestrata"));
    else snprintf(value, sizeof(value), TR("%.0f %% richtig", "%.0f %% correct", "%.0f %% correct", "%.0f %% acierto", "%.0f %% corretto"), snap.clsAccuracy * 100.0f);
    snprintf(hint, sizeof(hint), TR("%u Klassen, %lu Klangbilder%s", "%u classes, %lu sound frames%s", "%u classes, %lu empreintes%s", "%u clases, %lu muestras%s", "%u classi, %lu campioni%s"), snap.clsClasses, (unsigned long)snap.clsFrames,
             snap.clsPumpKnown ? "" : TR(" – Pumpe noch nicht eingelernt", " – pump not learned yet", " – pompe pas encore apprise", " – bomba aún no aprendida", " – pompa non ancora appresa"));
  } else {
    snprintf(value, sizeof(value), TR("nicht trainiert", "not trained", "non entraînée", "sin entrenar", "non addestrata"));
    snprintf(hint, sizeof(hint), TR("jede Teach-Aufnahme trainiert die KI", "every teach recording trains the AI", "chaque apprentissage entraîne l’IA", "cada grabación entrena la IA", "ogni registrazione addestra l’IA"));
  }
  drawInfoRow(y, TR("KI-Erkennung", "AI detection", "Détection IA", "Detección IA", "Rilevamento IA"), hint, value, snap.clsReady ? C.ok : C.warn);
  drawModelItems(y, SetGroup::Learned, true);
}

/// Reiter "Waage": Einstellungen und Angaben zur verbundenen Waage.
void drawScaleTab(int& y) {
  drawModelItems(y, SetGroup::Scale);
  if (snap.scaleConnected) {
    char hint[96] = "";
    appendf(hint, sizeof(hint), "%s", scale::model());
    if (snap.scaleBattery >= 0) appendf(hint, sizeof(hint), TR("  ·  Akku %d %%", "  ·  battery %d %%", "  ·  batterie %d %%", "  ·  batería %d %%", "  ·  batteria %d %%"), snap.scaleBattery);
    appendf(hint, sizeof(hint), "  ·  %s", scale::deviceAddress().c_str());
    drawInfoRow(y, scale::deviceName().c_str(), hint, TR("verbunden", "connected", "connecté", "conectado", "collegato"), C.ok);
  }
}

/// Reiter "Maschine": Einstellungen, Zustand und La-Marzocco-Konto.
void drawMachineTab(int& y) {
  drawModelItems(y, SetGroup::Machine);
  const machine::Status& m = snap.machine;
  if (snap.machineConnected) {
    char hint[128] = "";
    appendf(hint, sizeof(hint), TR("Wasser %s", "Water %s", "Eau %s", "Agua %s", "Acqua %s"), m.waterOk < 0 ? "–" : m.waterOk ? TR("ok", "ok", "ok", "ok", "ok") : TR("LEER", "EMPTY", "VIDE", "VACÍO", "VUOTO"));
    if (!isnan(m.lastShotS)) appendf(hint, sizeof(hint), TR("  ·  letzter Bezug %.1f s", "  ·  last shot %.1f s", "  ·  dernière extraction %.1f s", "  ·  última extracción %.1f s", "  ·  ultima erogazione %.1f s"), m.lastShotS);
    const String result = machine::lastResult();
    if (result.length()) appendf(hint, sizeof(hint), TR("  ·  zuletzt: %s", "  ·  last: %s", "  ·  dernier : %s", "  ·  último: %s", "  ·  ultimo: %s"), result.c_str());
    const char* now = m.brewing ? (m.backflush ? TR("Rückspülen", "Backflush", "Rétrolavage", "Retrolavado", "Controlavaggio") : TR("Bezug", "Shot", "Extraction", "Extracción", "Erogazione")) : machine::modeText(m.mode);
    drawInfoRow(y, m.name[0] ? m.name : TR("Maschine", "Machine", "Machine", "Máquina", "Macchina"), hint, now, m.waterOk == 0 ? C.err : C.accent);
  }
  const machine::Config c = machine::config();
  const char* hint = machine::cloudLoginRejected() ? TR("abgelehnt – nur E-Mail + Passwort, keine Google-/Apple-Anmeldung", "rejected – email + password only, no Google/Apple sign-in", "refusé – e-mail + mot de passe uniquement, pas de connexion Google/Apple", "rechazado – solo correo + contraseña, sin inicio con Google/Apple", "rifiutato – solo e-mail + password, niente accesso Google/Apple")
                     : machine::fetchingCloudToken() ? TR("Token wird aus der Cloud geholt …", "fetching token from the cloud …", "récupération du jeton dans le cloud …", "obteniendo el token de la nube …", "recupero del token dal cloud …")
                     : c.cloudUser[0] && c.cloudPass[0]
                         ? TR("holt den Bluetooth-Token aus der Cloud, auch automatisch (WLAN nötig)", "fetches the Bluetooth token from the cloud, also automatically (Wi-Fi needed)", "récupère le jeton Bluetooth dans le cloud, aussi automatiquement (Wi-Fi requis)", "obtiene el token Bluetooth de la nube, también automáticamente (requiere Wi-Fi)", "recupera il token Bluetooth dal cloud, anche in automatico (serve il Wi-Fi)")
                         : TR("E-Mail + Passwort der App (nicht Google/Apple) – für den Bluetooth-Token", "app email + password (not Google/Apple) – for the Bluetooth token", "e-mail + mot de passe de l’app (pas Google/Apple) – pour le jeton Bluetooth", "correo + contraseña de la app (no Google/Apple) – para el token Bluetooth", "e-mail + password dell’app (non Google/Apple) – per il token Bluetooth");
  const RowBtn b[] = {{TR("ÄNDERN", "EDIT", "MODIFIER", "CAMBIAR", "MODIFICA"), Act::AccountEdit, 0, Style::Accent}};
  drawButtonRow(y, TR("La-Marzocco-Konto", "La Marzocco account", "Compte La Marzocco", "Cuenta La Marzocco", "Account La Marzocco"), hint, c.cloudUser[0] ? String(c.cloudUser) : String(TR("nicht hinterlegt", "not set", "non renseigné", "no configurada", "non impostato")), b,
                1, machine::cloudLoginRejected() ? C.err : C.accent);
  y += rowH;
}

/// Reiter "Gerät": Display, Historie, Firmware, WLAN, Diagnose, Ausrichtung, Farben.
void drawDeviceTab(int& y) {
  drawModelItems(y, SetGroup::Device);
  {
    const String name = net::networkName();
    String hint = net::connected() ? TR("verbunden, IP ", "connected, IP ", "connecté, IP ", "conectado, IP ", "collegato, IP ") + net::ip()
                  : net::apActive() ? TR("eigenes WLAN (Access-Point), IP ", "own Wi-Fi (access point), IP ", "Wi-Fi propre (point d’accès), IP ", "Wi-Fi propio (punto de acceso), IP ", "Wi-Fi proprio (access point), IP ") + net::ip()
                                    : String(TR("verbinde …", "connecting …", "connexion …", "conectando …", "connessione …"));
    const RowBtn b[] = {{TR("ÄNDERN", "EDIT", "MODIFIER", "CAMBIAR", "MODIFICA"), Act::WifiOpen, 0, Style::Accent}};
    drawButtonRow(y, TR("WLAN", "Wi-Fi", "Wi-Fi", "Wi-Fi", "Wi-Fi"), hint.c_str(), name.length() ? name : String("–"), b, 1,
                  net::connected() ? C.ok : C.warn);
    y += rowH;
  }
  drawBrewdbSwitch(y);
  {
    const RowBtn b[] = {{TR("ANZEIGEN", "SHOW", "AFFICHER", "MOSTRAR", "MOSTRA"), Act::DiagOpen, 0, Style::Plain}};
    drawButtonRow(y, TR("Diagnosebericht", "Diagnostic report", "Rapport de diagnostic", "Informe de diagnóstico", "Rapporto diagnostico"), TR("Erkennung, Schwellen und Messwerte der letzten 10 Erkennungen", "detection, thresholds and readings of the last 10 detections", "détection, seuils et mesures des 10 dernières détections", "detección, umbrales y medidas de las 10 últimas detecciones", "rilevamento, soglie e misure degli ultimi 10 rilevamenti"), "", b, 1,
                  C.accent);
    y += rowH;
  }
  {
    char value[40], hint[112];
    if (shotlog::available()) {
      snprintf(value, sizeof(value), TR("%lu gespeichert", "%lu saved", "%lu enregistrées", "%lu guardadas", "%lu salvate"), (unsigned long)shotlog::savedCount());
      snprintf(hint, sizeof(hint), TR("jeder Bezug mit Brühkurve in /coffeetimer  ·  %lu von %lu MB belegt", "every shot with brew curve in /coffeetimer  ·  %lu of %lu MB used", "chaque extraction avec courbe dans /coffeetimer  ·  %lu sur %lu Mo utilisés", "cada extracción con curva en /coffeetimer  ·  %lu de %lu MB usados", "ogni erogazione con curva in /coffeetimer  ·  %lu di %lu MB usati"),
               (unsigned long)shotlog::usedMb(), (unsigned long)shotlog::totalMb());
    } else {
      snprintf(value, sizeof(value), TR("keine Karte", "no card", "pas de carte", "sin tarjeta", "nessuna scheda"));
      snprintf(hint, sizeof(hint), TR("microSD (FAT32) einstecken: jeder Bezug wird mit Brühkurve gespeichert", "insert a microSD (FAT32): every shot is saved with its brew curve", "insérer une microSD (FAT32) : chaque extraction est enregistrée avec sa courbe", "inserta una microSD (FAT32): cada extracción se guarda con su curva", "inserisci una microSD (FAT32): ogni erogazione viene salvata con la curva"));
    }
    const RowBtn b[] = {{TR("BEZÜGE", "SHOTS", "EXTRACTIONS", "EXTRACCIONES", "EROGAZIONI"), Act::SdShots, 0, Style::Accent},
                        {TR("PRÜFEN", "CHECK", "VÉRIFIER", "COMPROBAR", "VERIFICA"), Act::SdCheck, 0, Style::Plain}};
    drawButtonRow(y, TR("SD-Karte", "SD card", "Carte SD", "Tarjeta SD", "Scheda SD"), hint, value, b, shotlog::available() ? 2 : 1,
                  shotlog::available() ? C.ok : C.muted);
    y += rowH;
  }
  drawCycleRow(y, TR("Ausrichtung", "Orientation", "Orientation", "Orientación", "Orientamento"), TR("Quer oder hochkant, jeweils auch um 180° gedreht", "landscape or portrait, each also rotated by 180°", "paysage ou portrait, chacun aussi retourné de 180°", "horizontal o vertical, también girado 180°", "orizzontale o verticale, anche ruotato di 180°"), rotationLabel(rotation),
               Act::Rotate);
  y += rowH;
  drawCycleRow(y, TR("Farbschema", "Colour scheme", "Thème de couleurs", "Esquema de colores", "Schema colori"), TR("Farben der Anzeige", "display colours", "couleurs de l’affichage", "colores de la pantalla", "colori del display"), themeName(theme), Act::Theme);
  y += rowH;
}

/// Übersicht: Netzwerk, Profil, KI, Firmware (nur Anzeige).
int drawOverview(int y) {
  char buf[96];
  const int x = paneX, w = paneW;
  struct Line { const char* label; String value; uint16_t col; };
  Line lines[16];
  int n = 0;
  lines[n++] = {TR("WLAN", "Wi-Fi", "Wi-Fi", "Wi-Fi", "Wi-Fi"),
                net::apActive() ? TR("Access-Point ", "Access point ", "Point d’accès ", "Punto de acceso ", "Access point ") + net::networkName()
                                : (net::connected() ? net::networkName() : String(TR("verbinde …", "connecting …", "connexion …", "conectando …", "connessione …"))),
                net::connected() ? C.ok : C.warn};
  lines[n++] = {TR("Webseite", "Web page", "Page web", "Página web", "Pagina web"), "http://" + net::ip() + "   ·   http://coffeetimer.local", C.text};
  char nr[8] = "";
  if (!snap.setupId) snprintf(nr, sizeof(nr), "%u: ", snap.activeSlot + 1);
  snprintf(buf, sizeof(buf), "%s%s%s", nr, snap.profileName,
           snap.profileDefault ? TR(" (Standard)", " (default)", " (par défaut)", " (estándar)", " (standard)") : "");
  lines[n++] = {"Setup", buf, snap.profileDefault ? C.warn : C.ok};
  if (snap.profileDefault) {
    lines[n++] = {TR("Pumpe", "Pump", "Pompe", "Bomba", "Pompa"), TR("Standard (ohne Teach)", "default (no teach)", "par défaut (sans apprentissage)", "estándar (sin aprendizaje)", "standard (senza apprendimento)"), C.warn};
  } else {
    snprintf(buf, sizeof(buf), TR("%u Aufnahme(n), Qualität %.0f", "%u recording(s), quality %.0f", "%u enregistrement(s), qualité %.0f", "%u grabación(es), calidad %.0f", "%u registrazione/i, qualità %.0f"), snap.profileRecordings, snap.profileQuality);
    lines[n++] = {TR("Pumpe", "Pump", "Pompe", "Bomba", "Pompa"), buf, C.text};
  }
  if (snap.clsReady) {
    if (snap.clsAccuracy < 0.0f) snprintf(buf, sizeof(buf), TR("%u Klassen", "%u classes", "%u classes", "%u clases", "%u classi"), snap.clsClasses);
    else snprintf(buf, sizeof(buf), TR("%u Klassen, %.0f %% richtig erkannt", "%u classes, %.0f %% recognised correctly", "%u classes, %.0f %% bien reconnus", "%u clases, %.0f %% reconocido correctamente", "%u classi, %.0f %% riconosciuti correttamente"), snap.clsClasses, snap.clsAccuracy * 100.0f);
    lines[n++] = {TR("KI", "AI", "IA", "IA", "IA"), buf, C.ok};
  } else {
    lines[n++] = {TR("KI", "AI", "IA", "IA", "IA"), TR("noch nicht trainiert", "not trained yet", "pas encore entraînée", "aún sin entrenar", "non ancora addestrata"), C.warn};
  }
  snprintf(buf, sizeof(buf), TR("%u Mühle(n), %u Störgeräusch(e)", "%u grinder(s), %u noise(s)", "%u moulin(s), %u bruit(s)", "%u molino(s), %u ruido(s)", "%u macinino/i, %u rumore/i"), snap.grinderCount, snap.noiseCount);
  lines[n++] = {TR("Teach-in", "Teach-in", "Appris", "Aprendido", "Appreso"), buf, C.text};
  snprintf(buf, sizeof(buf), TR("Verstärkung %ux%s", "Gain %ux%s", "Gain %ux%s", "Ganancia %ux%s", "Guadagno %ux%s"), snap.micGain, snap.clipRatio > 0.001f ? TR("  –  ÜBERSTEUERT!", "  –  CLIPPING!", "  –  SATURÉ !", "  –  ¡SATURADO!", "  –  SATURATO!") : "");
  lines[n++] = {TR("Mikrofon", "Microphone", "Micro", "Micrófono", "Microfono"), buf, snap.clipRatio > 0.001f ? C.err : C.text};
  snprintf(buf, sizeof(buf), TR("Pegel-Schwelle %.0f %%   ·   Ein %u ms   ·   Aus %u ms", "Level threshold %.0f %%   ·   on %u ms   ·   off %u ms", "Seuil %.0f %%   ·   marche %u ms   ·   arrêt %u ms", "Umbral %.0f %%   ·   enc. %u ms   ·   apag. %u ms", "Soglia %.0f %%   ·   acc. %u ms   ·   spegn. %u ms"),
           snap.settings.levelThreshold * 100.0f, snap.settings.onDelayMs, snap.settings.offDelayMs);
  lines[n++] = {TR("Erkennung", "Detection", "Détection", "Detección", "Rilevamento"), buf, C.text};
  lines[n++] = {TR("Vibration", "Vibration", "Vibration", "Vibración", "Vibrazione"), snap.vibAvailable ? TR("Sensor bereit", "sensor ready", "capteur prêt", "sensor listo", "sensore pronto") : TR("kein Sensor", "no sensor", "pas de capteur", "sin sensor", "nessun sensore"), C.text};
  if (snap.scaleEnabled) {
    if (snap.scaleConnected) {
      snprintf(buf, sizeof(buf), "%s (%s)", scale::deviceName().c_str(), scale::model());
      if (snap.scaleBattery >= 0) appendf(buf, sizeof(buf), TR("  ·  Akku %d %%", "  ·  battery %d %%", "  ·  batterie %d %%", "  ·  batería %d %%", "  ·  batteria %d %%"), snap.scaleBattery);
    } else {
      snprintf(buf, sizeof(buf), "%s", snap.scaleState);
    }
    lines[n++] = {TR("Waage", "Scale", "Balance", "Báscula", "Bilancia"), buf, snap.scaleConnected ? C.ok : C.muted};
  }
  if (snap.machineEnabled) {
    const machine::Status& m = snap.machine;
    if (snap.machineConnected) {
      snprintf(buf, sizeof(buf), "%s  ·  %s", m.model[0] ? m.model : m.name, machine::modeText(m.mode));
      if (m.waterOk == 0) appendf(buf, sizeof(buf), TR("  ·  WASSER LEER", "  ·  WATER EMPTY", "  ·  EAU VIDE", "  ·  SIN AGUA", "  ·  ACQUA VUOTA"));
      if (!isnan(m.lastShotS)) appendf(buf, sizeof(buf), TR("  ·  letzter Bezug %.1f s", "  ·  last shot %.1f s", "  ·  dernière extraction %.1f s", "  ·  última extracción %.1f s", "  ·  ultima erogazione %.1f s"), m.lastShotS);
    } else {
      snprintf(buf, sizeof(buf), "%s", machine::stateText());
    }
    lines[n++] = {TR("Maschine", "Machine", "Machine", "Máquina", "Macchina"), buf, snap.machineConnected ? (m.waterOk == 0 ? C.err : C.ok) : C.muted};
  }
  if (shotlog::available()) {
    snprintf(buf, sizeof(buf), TR("bereit  ·  %lu Bezüge gespeichert", "ready  ·  %lu shots saved", "prête  ·  %lu extractions enregistrées", "lista  ·  %lu extracciones guardadas", "pronta  ·  %lu erogazioni salvate"), (unsigned long)shotlog::savedCount());
    lines[n++] = {TR("SD-Karte", "SD card", "Carte SD", "Tarjeta SD", "Scheda SD"), buf, C.ok};
  } else {
    lines[n++] = {TR("SD-Karte", "SD card", "Carte SD", "Tarjeta SD", "Scheda SD"), TR("keine Karte – Bezüge werden nicht gespeichert", "no card – shots are not saved", "pas de carte – extractions non enregistrées", "sin tarjeta – no se guardan extracciones", "nessuna scheda – erogazioni non salvate"), C.muted};
  }
  lines[n++] = {TR("Firmware", "Firmware", "Firmware", "Firmware", "Firmware"), cfg::kFirmwareVersion, C.muted};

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
  // Diese Einstellungen und Aufnahmen gelten nur für das aktive Setup
  const bool perSetup = tab == Tab::Detection || tab == Tab::Learned;
  if (!portrait) {
    const String title = String(tabLabel(tab)) + (perSetup ? String("  ·  ") + snap.profileName : String());
    text(title, paneX, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
  }

  // Liste mit Verschiebung, auf den Bereich unter der Überschrift begrenzt
  const int viewH = paneBottom - paneTop;
  menuScroll = constrain(menuScroll, 0, std::max(0, menuContentH - viewH));
  canvas.setClipRect(paneX, paneTop, paneW, viewH);
  clipTop = paneTop;
  clipBottom = paneBottom;
  int y = paneTop - menuScroll;
  if (portrait && tab != parentTab(tab)) drawSection(y, tabLabel(tab));
  if (portrait && perSetup) drawSection(y, (String("Setup: ") + snap.profileName).c_str());
  switch (tab) {
    case Tab::Overview: {
      y += drawOverview(y) + 14;
      const RowBtn b[] = {{TR("AUSSCHALTEN", "TURN OFF", "ÉTEINDRE", "APAGAR", "SPEGNI"), Act::PowerOff, 0, Style::Danger}};
      drawButtonRow(y, TR("Gerät ausschalten", "Turn the device off", "Éteindre l’appareil", "Apagar el dispositivo", "Spegni il dispositivo"),
                    TR("einschalten mit der Taste am Gehäuse", "turn it on with the button on the case", "rallumer avec le bouton du boîtier", "encender con el botón de la carcasa", "riaccendere con il tasto sul dispositivo"), "", b, 1, C.accent);
      y += rowH;
      break;
    }
    case Tab::Brew:     drawBrew(y); break;
    case Tab::Setups:   drawSetups(y); break;
    case Tab::Scale:    drawScaleTab(y); break;
    case Tab::Machine:  drawMachineTab(y); break;
    case Tab::Learned:  drawLearned(y); break;
    case Tab::Device:   drawDeviceTab(y); break;
    default:            drawModelItems(y, tabGroup(tab)); break;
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
// Bildschirmtastatur (Namen, WLAN, La-Marzocco-Konto)
// ---------------------------------------------------------------------------
enum class KbPurpose : uint8_t { SlotName, GrinderName, CloudUser, CloudPass, WifiSsid, WifiPass, BrewdbKey, CoffeeSearch, Grind, GrindTime, RecipeField };

struct KeyboardState {
  KbPurpose purpose = KbPurpose::SlotName;
  int arg = 0;
  String title, hint, text;
  size_t maxLen = 0;      ///< in Bytes (UTF-8, wie gespeichert)
  bool secret = false;    ///< Passwort: verdeckt anzeigen
  bool reveal = false;    ///< Passwort doch zeigen
  uint8_t shift = 0;      ///< 0 = klein, 1 = einmal groß, 2 = feststellen
  bool symbols = false;   ///< Sonderzeichen statt Buchstaben
  Screen back = Screen::Menu;  ///< Ziel bei Abbrechen/Fertig
};
KeyboardState kb;
String kbPendingSsid;  ///< WLAN-Name zwischen den beiden Eingaben
String kbPendingUser;  ///< Konto-E-Mail zwischen den beiden Eingaben

/// Taste: Text klein/groß und Breite in halben Einheiten (eine Reihe = 22).
/// Sondertasten beginnen mit einem Steuerzeichen.
struct KeyDef {
  const char* lo;
  const char* up;
  uint8_t w2;
};
constexpr const char* kKeyShift = "\x01";
constexpr const char* kKeyBack = "\x02";
constexpr const char* kKeySym = "\x03";
constexpr int kKbRows = 5, kKbCols = 12;

const KeyDef kLetters[kKbRows][kKbCols] = {
    {{"1", "1", 2}, {"2", "2", 2}, {"3", "3", 2}, {"4", "4", 2}, {"5", "5", 2}, {"6", "6", 2},
     {"7", "7", 2}, {"8", "8", 2}, {"9", "9", 2}, {"0", "0", 2}, {"ß", "ß", 2}},
    {{"q", "Q", 2}, {"w", "W", 2}, {"e", "E", 2}, {"r", "R", 2}, {"t", "T", 2}, {"z", "Z", 2},
     {"u", "U", 2}, {"i", "I", 2}, {"o", "O", 2}, {"p", "P", 2}, {"ü", "Ü", 2}},
    {{"a", "A", 2}, {"s", "S", 2}, {"d", "D", 2}, {"f", "F", 2}, {"g", "G", 2}, {"h", "H", 2},
     {"j", "J", 2}, {"k", "K", 2}, {"l", "L", 2}, {"ö", "Ö", 2}, {"ä", "Ä", 2}},
    {{kKeyShift, kKeyShift, 3}, {"y", "Y", 2}, {"x", "X", 2}, {"c", "C", 2}, {"v", "V", 2}, {"b", "B", 2},
     {"n", "N", 2}, {"m", "M", 2}, {"-", "-", 2}, {kKeyBack, kKeyBack, 3}},
    {{kKeySym, kKeySym, 3}, {"@", "@", 2}, {",", ",", 2}, {" ", " ", 11}, {".", ".", 2}, {"_", "_", 2}},
};
const KeyDef kSymbols[kKbRows][kKbCols] = {
    {{"1", "1", 2}, {"2", "2", 2}, {"3", "3", 2}, {"4", "4", 2}, {"5", "5", 2}, {"6", "6", 2},
     {"7", "7", 2}, {"8", "8", 2}, {"9", "9", 2}, {"0", "0", 2}, {"^", "^", 2}},
    {{"!", "!", 2}, {"\"", "\"", 2}, {"#", "#", 2}, {"$", "$", 2}, {"%", "%", 2}, {"&", "&", 2},
     {"/", "/", 2}, {"(", "(", 2}, {")", ")", 2}, {"=", "=", 2}, {"?", "?", 2}},
    {{"+", "+", 2}, {"*", "*", 2}, {"~", "~", 2}, {"<", "<", 2}, {">", ">", 2}, {"|", "|", 2},
     {";", ";", 2}, {":", ":", 2}, {"{", "{", 2}, {"}", "}", 2}, {"'", "'", 2}},
    {{kKeySym, kKeySym, 3}, {"[", "[", 2}, {"]", "]", 2}, {"\\", "\\", 2}, {"`", "`", 2}, {"€", "€", 2},
     {"°", "°", 2}, {",", ",", 2}, {"-", "-", 2}, {kKeyBack, kKeyBack, 3}},
    {{kKeySym, kKeySym, 3}, {"@", "@", 2}, {",", ",", 2}, {" ", " ", 11}, {".", ".", 2}, {"_", "_", 2}},
};

/// Anzahl der UTF-8-Zeichen.
size_t utf8Len(const String& s) {
  size_t n = 0;
  for (size_t i = 0; i < s.length(); ++i) {
    if ((static_cast<uint8_t>(s[i]) & 0xC0) != 0x80) ++n;
  }
  return n;
}

/// Kürzt Text von vorne mit "…", so dass das Ende sichtbar bleibt (Eingabefeld).
String fitTail(String s, int maxW) {
  if (canvas.textWidth(s) <= maxW) return s;
  while (s.length() > 1 && canvas.textWidth("…" + s) > maxW) {
    size_t cut = 1;
    while (cut < s.length() && (static_cast<uint8_t>(s[cut]) & 0xC0) == 0x80) ++cut;
    s.remove(0, cut);
  }
  return "…" + s;
}

void openKeyboard(KbPurpose p, int arg, const String& title, const String& hint, const String& text,
                  size_t maxLen, bool secret) {
  if (screen != Screen::Keyboard) kb.back = screen;  // bei zwei Eingaben nacheinander das ursprüngliche Ziel
  kb.purpose = p;
  kb.arg = arg;
  kb.title = title;
  kb.hint = hint;
  kb.text = text;
  kb.maxLen = maxLen;
  kb.secret = secret;
  kb.reveal = false;
  kb.symbols = false;
  kb.shift = (text.isEmpty() && (p == KbPurpose::SlotName || p == KbPurpose::GrinderName)) ? 1 : 0;
  screen = Screen::Keyboard;
}

/// Taste aus der Tabelle (arg = Reihe * 16 + Spalte).
const KeyDef& keyAt(int arg) {
  const int row = constrain(arg / 16, 0, kKbRows - 1), col = constrain(arg % 16, 0, kKbCols - 1);
  return kb.symbols ? kSymbols[row][col] : kLetters[row][col];
}

void kbType(int arg) {
  const KeyDef& k = keyAt(arg);
  if (!k.lo) return;
  const char* s = kb.shift ? k.up : k.lo;
  if (kb.text.length() + strlen(s) > kb.maxLen) {
    toast(TR("Maximale Länge erreicht", "Maximum length reached", "Longueur maximale atteinte", "Longitud máxima alcanzada", "Lunghezza massima raggiunta"));
    return;
  }
  kb.text += s;
  if (kb.shift == 1) kb.shift = 0;
}

void kbBackspace() {
  if (kb.text.isEmpty()) return;
  int cut = kb.text.length() - 1;
  while (cut > 0 && (static_cast<uint8_t>(kb.text[cut]) & 0xC0) == 0x80) --cut;  // ganzes UTF-8-Zeichen
  kb.text.remove(cut);
}

/// Ganz ausschalten. Nicht während eines Bezugs, beim Einlernen oder beim Update, damit nichts verloren geht.
void powerOff() {
  const char* why = nullptr;
  if (snap.timerRunning || snap.pumpRunning || snap.grinderOn || snap.machine.brewing || recorder::busy()) {
    why = TR("Erst den Bezug beenden", "Finish the shot first", "Termine d’abord l’extraction", "Termina primero la extracción", "Prima termina l’erogazione");
  } else if (snap.teachPhase != TeachPhase::Idle) {
    why = TR("Erst das Einlernen beenden", "Finish teaching first", "Termine d’abord l’apprentissage", "Termina primero el aprendizaje", "Prima termina l’apprendimento");
  } else if (fwupdate::busy()) {
    why = TR("Das Gerät ist gerade beschäftigt", "The device is busy", "L’appareil est occupé", "El dispositivo está ocupado", "Il dispositivo è occupato");
  }
  if (why) return toast(why);
  app().flushSettings();
  beginFrame();
  text(TR("Schaltet aus …", "Turning off …", "Extinction …", "Apagando …", "Spegnimento …"), scrW / 2, scrH / 2, fTitle, C.accent, textdatum_t::middle_center);
  pushFrame();
  Serial.println("[ui] Gerät wird ausgeschaltet");
  delay(800);
  M5.Power.powerOff();
}

void restartForWifi(const String& ssid);
/// Merkt sich das WLAN zusätzlich zu den bisherigen; leerer Name: vergisst alle.
void saveWifiAndRestart(const String& ssid, const String& password) {
  WifiSettings w;
  w.ssid = ssid;
  w.ssid.trim();
  w.password = password;
  if (w.ssid.isEmpty()) settings::forgetNetwork("");
  else settings::saveNetwork(w);
  restartForWifi(w.ssid);
}

/// Neustart nach dem Speichern der WLAN-Daten (wie über die Webseite).
void restartForWifi(const String& ssid) {
  app().flushSettings();
  beginFrame();
  text(ssid.isEmpty() ? TR("WLAN gelöscht", "Wi-Fi deleted", "Wi-Fi supprimé", "Wi-Fi borrado", "Wi-Fi eliminato") : TR("WLAN gespeichert", "Wi-Fi saved", "Wi-Fi enregistré", "Wi-Fi guardado", "Wi-Fi salvato"), scrW / 2, scrH / 2 - 30, fTitle, C.accent,
       textdatum_t::middle_center);
  text(ssid.isEmpty() ? TR("Neustart im Access-Point-Modus …", "Restarting in access point mode …", "Redémarrage en mode point d’accès …", "Reiniciando en modo punto de acceso …", "Riavvio in modalità access point …") : TR("Neustart …", "Restarting …", "Redémarrage …", "Reiniciando …", "Riavvio …"), scrW / 2, scrH / 2 + 30, fText,
       C.muted, textdatum_t::middle_center);
  pushFrame();
  Serial.printf("[ui] WLAN '%s' gespeichert, Neustart\n", ssid.c_str());
  delay(1500);
  ESP.restart();
}

// Auswahlliste von brewdb (Brühprofile, Kaffees), gezeichnet in drawPick()
brewdb::ChoiceList pickList;
String pickSearch;                      ///< Suchwort der Kaffeeliste
brewdb::Setup pickSetup;                ///< Einstellung beim Öffnen der Liste
bool pickAll = false;                   ///< Brühprofile aller Kaffees statt nur des eingestellten
bool pickForDraft = false;              ///< Kaffee für das neue Brühprofil statt für die Einstellung
int pickScroll = 0, pickContentH = 0;
int pickTop = 0, pickBottom = 0;        ///< verschiebbarer Bereich (für das Wischen)

/// Neues Brühprofil (Screen::Recipe)
enum class Field : uint8_t { Title, Coffee, Dose, Yield, Time, Grind, GrindTime, Bloom, BloomTime, Pours, Press, Count };
brewdb::Draft draft;
bool draftFromMenu = false;  ///< KOPIEREN im Menü: zurück dorthin statt zur Liste
bool draftSaving = false;  ///< wartet auf die Antwort von brewdb

float* draftNumber(Field f) {
  switch (f) {
    case Field::Dose:  return &draft.doseG;
    case Field::Yield: return &draft.yieldG;
    case Field::Time:  return &draft.timeS;
    case Field::GrindTime: return &draft.grindTimeS;
    case Field::Bloom: return &draft.pour.bloomG;
    case Field::BloomTime: return &draft.pour.bloomS;
    case Field::Pours: return &draft.pour.pours;
    case Field::Press: return &draft.pour.pressS;
    default:           return nullptr;
  }
}

/// Zeilen im Formular, je nach Zubereitung.
std::vector<Field> draftFields() {
  if (draft.kind == filter::Kind::Espresso) return {Field::Title, Field::Coffee, Field::Dose, Field::Yield, Field::Time, Field::Grind, Field::GrindTime};
  std::vector<Field> f = {Field::Title, Field::Coffee, Field::Dose, Field::Yield, Field::Bloom, Field::BloomTime, Field::Pours, Field::Time};
  if (draft.kind == filter::Kind::Timed) f.push_back(Field::Press);
  f.push_back(Field::Grind);
  f.push_back(Field::GrindTime);
  return f;
}
bool isSeconds(Field f) { return f == Field::Time || f == Field::GrindTime || f == Field::BloomTime || f == Field::Press; }
float draftMax(Field f) {
  const bool guided = draft.kind != filter::Kind::Espresso;
  return f == Field::Dose ? 200.0f : f == Field::Pours ? 9.0f : guided && f == Field::Time ? 1140.0f : guided && f == Field::Yield ? 2000.0f : f == Field::BloomTime || f == Field::Press ? 300.0f : 600.0f;
}

/// Zahl mit Punkt oder Komma, leer = keine (NAN). @return false mit Hinweis, wenn sie nicht passt
bool readNumber(String t, float hi, float& out) {
  t.trim();
  if (t.isEmpty()) {
    out = NAN;
    return true;
  }
  t.replace(",", ".");
  char* end;
  const float n = strtof(t.c_str(), &end);
  if (*end || !(n >= 0.1f && n <= hi)) {
    toast(TR("Bitte eine Zahl eingeben, z. B. 18,5", "Please enter a number, e.g. 18.5", "Saisis un nombre, p. ex. 18,5", "Introduce un número, p. ej. 18,5", "Inserisci un numero, es. 18,5"));
    return false;
  }
  out = n;
  return true;
}

/// Eingabe von der Tastatur übernehmen. @return false, wenn sie nicht passt
bool setDraftField(Field f, String t) {
  t.trim();
  if (float* v = draftNumber(f)) return readNumber(t, draftMax(f), *v);
  if (f == Field::Title) {
    draft.title = t;
  } else {
    draft.grind = brewdb::commaGrind(t);
  }
  return true;
}

/// Neues Brühprofil: aus einer Vorlage oder leer mit dem eingestellten Kaffee.
void openRecipe(const brewdb::Choice* from) {
  draft = brewdb::Draft{};
  draft.kind = snap.kind;
  const brewdb::Setup s = brewdb::setup();
  if (from) {
    draft.copyOf = from->id;
    // Die Kopie ist für den Kaffee, der gerade eingestellt ist, auch wenn die Vorlage zu einem anderen gehört
    const bool other = s.coffeeId && s.coffeeId != from->coffeeId;
    draft.coffeeId = other ? s.coffeeId : from->coffeeId;
    draft.coffee = other ? s.coffee : from->coffee;
    // Mahlgrad und Mahldauer gelten nur für die Mühle, für die sie eingestellt wurden
    const bool here = from->mine && !(from->setupId && s.setupId && from->setupId != s.setupId);
    draft.title = other || (from->mine && !here) ? from->title : from->title + TR(" (Kopie)", " (copy)", " (copie)", " (copia)", " (copia)");
    draft.doseG = from->doseG;
    draft.yieldG = from->yieldG;
    draft.timeS = from->timeS;
    draft.pour = from->pour;
    draft.grindTimeS = here && !other ? from->grindTimeS : s.grindTimeS;
    draft.grind = here && !other ? from->grind : s.grind;
  } else {
    draft.coffeeId = s.coffeeId;
    draft.coffee = s.coffee;
    draft.grind = s.grind;
    draft.grindTimeS = s.grindTimeS;
    if (snap.filterOn) {  // mit dem Rezept vom Gerät anfangen
      const filter::Recipe& g = snap.filterRecipe;
      draft.doseG = g.doseG;
      draft.yieldG = g.waterG;
      draft.timeS = g.totalS ? g.totalS : NAN;
      if (g.bloomG > 0) {
        draft.pour.bloomG = g.bloomG;
        draft.pour.bloomS = g.bloomS;
      }
      draft.pour.pours = g.pours;
      if (g.pourGs > 0) draft.pour.rateGs = g.pourGs;
      if (snap.kind == filter::Kind::Timed) draft.pour.pressS = g.pressS;
    }
  }
  draftSaving = false;
  draftFromMenu = false;
  screen = Screen::Recipe;
}

void openPick() {
  pickScroll = 0;
  pickSetup = brewdb::setup();
  if (!pickSetup.coffeeId) pickAll = true;  // ohne Kaffee gibt es nichts einzugrenzen
  pickList = brewdb::choices();
  screen = Screen::Pick;
}

/// Auftrag an brewdb ging nicht: warum?
void brewdbBusy() {
  toast(net::connected() ? TR("Open Coffee Lab arbeitet noch, bitte kurz warten", "Open Coffee Lab is still busy, please wait", "Open Coffee Lab est encore occupé, patiente", "Open Coffee Lab aún está ocupado, espera", "Open Coffee Lab è ancora occupato, attendi")
                         : TR("Dafür wird WLAN gebraucht", "Wi-Fi is needed for this", "Le Wi-Fi est nécessaire", "Se necesita Wi-Fi", "Serve il Wi-Fi"));
}

/// OK auf der Tastatur: je nach Zweck speichern bzw. zur nächsten Eingabe.
void kbSubmit() {
  String t = kb.text;
  switch (kb.purpose) {
    case KbPurpose::SlotName:
    case KbPurpose::GrinderName: {
      t.trim();
      if (t.isEmpty()) {
        toast(TR("Bitte einen Namen eingeben", "Please enter a name", "Veuillez saisir un nom", "Introduce un nombre", "Inserisci un nome"));
        return;
      }
      const bool ok = kb.purpose == KbPurpose::SlotName ? app().cmdRenameSlot(kb.arg, t)
                                                         : app().cmdRenameGrinder(kb.arg, t);
      toast(ok ? TR("Umbenannt", "Renamed", "Renommé", "Renombrado", "Rinominato") : TR("Umbenennen fehlgeschlagen", "Renaming failed", "Échec du renommage", "Error al renombrar", "Rinomina non riuscita"));
      screen = kb.back;
      return;
    }
    case KbPurpose::CloudUser: {
      t.trim();
      const machine::Config c = machine::config();
      if (t.isEmpty()) {  // wie auf der Webseite: E-Mail leer = Konto entfernen
        machine::Config n = c;
        n.cloudUser[0] = '\0';
        n.cloudPass[0] = '\0';
        machine::setConfig(n);
        toast(TR("Konto entfernt", "Account removed", "Compte supprimé", "Cuenta eliminada", "Account rimosso"));
        screen = kb.back;
        return;
      }
      kbPendingUser = t;
      const bool known = t == c.cloudUser && c.cloudPass[0];
      openKeyboard(KbPurpose::CloudPass, 0, TR("Passwort des La-Marzocco-Kontos", "La Marzocco account password", "Mot de passe du compte La Marzocco", "Contraseña de la cuenta La Marzocco", "Password account La Marzocco"),
                   known ? TR("leer lassen = bisheriges Passwort behalten", "leave empty = keep current password", "laisser vide = garder le mot de passe actuel", "dejar vacío = mantener la contraseña actual", "lascia vuoto = mantieni la password attuale")
                         : TR("App-Passwort – Google-/Apple-Anmeldung geht nicht", "app password – Google/Apple sign-in does not work", "mot de passe de l’app – connexion Google/Apple impossible", "contraseña de la app – Google/Apple no funciona", "password dell’app – l’accesso Google/Apple non funziona"), "",
                   machine::kCloudLen - 1, true);
      return;
    }
    case KbPurpose::CloudPass: {
      machine::Config c = machine::config();
      const bool sameUser = kbPendingUser == c.cloudUser;
      if (t.isEmpty() && !(sameUser && c.cloudPass[0])) {
        toast(TR("Bitte das Passwort eingeben", "Please enter the password", "Veuillez saisir le mot de passe", "Introduce la contraseña", "Inserisci la password"));
        return;
      }
      strlcpy(c.cloudUser, kbPendingUser.c_str(), sizeof(c.cloudUser));
      if (!t.isEmpty()) strlcpy(c.cloudPass, t.c_str(), sizeof(c.cloudPass));
      c.enabled = true;  // wie TR("Token aus der Cloud holen", "Fetch token from the cloud", "Récupérer le jeton dans le cloud", "Obtener el token de la nube", "Ottieni il token dal cloud") auf der Webseite
      machine::setConfig(c);
      machine::fetchCloudToken();
      toast(net::connected() ? TR("Gespeichert – Token wird aus der Cloud geholt …", "Saved – fetching token from the cloud …", "Enregistré – récupération du jeton …", "Guardado – obteniendo el token de la nube …", "Salvato – recupero del token dal cloud …")
                             : TR("Gespeichert – für den Token wird WLAN gebraucht", "Saved – Wi-Fi is needed for the token", "Enregistré – le Wi-Fi est requis pour le jeton", "Guardado – se necesita Wi-Fi para el token", "Salvato – per il token serve il Wi-Fi"));
      screen = kb.back;
      return;
    }
    case KbPurpose::WifiSsid:
      t.trim();
      if (t.isEmpty()) {
        toast(TR("Bitte den WLAN-Namen eingeben", "Please enter the Wi-Fi name", "Veuillez saisir le nom du Wi-Fi", "Introduce el nombre de la Wi-Fi", "Inserisci il nome del Wi-Fi"));
        return;
      }
      kbPendingSsid = t;
      openKeyboard(KbPurpose::WifiPass, 0, TR("Passwort für „", "Password for “", "Mot de passe pour « ", "Contraseña para “", "Password per “") + t + "“", TR("leer lassen bei offenem WLAN", "leave empty for an open Wi-Fi", "laisser vide pour un Wi-Fi ouvert", "dejar vacío si la Wi-Fi es abierta", "lascia vuoto per Wi-Fi aperto"), "", 63,
                   true);
      return;
    case KbPurpose::BrewdbKey: {
      t.trim();
      if (!brewdb::validKey(t.c_str())) {
        toast(TR("Das ist kein vollständiger Schlüssel (er beginnt mit bdb_)", "This is not a complete key (it starts with bdb_)", "Clé incomplète (elle commence par bdb_)", "Clave incompleta (empieza por bdb_)", "Chiave incompleta (inizia con bdb_)"));
        return;
      }
      brewdb::Config c;
      c.enabled = true;
      strlcpy(c.key, t.c_str(), sizeof(c.key));
      brewdb::setConfig(c);
      brewdb::test();
      toast(TR("Gespeichert – Verbindung wird geprüft …", "Saved – checking the connection …", "Enregistré – vérification de la connexion …", "Guardado – comprobando la conexión …", "Salvato – verifica della connessione …"));
      screen = kb.back;
      return;
    }
    case KbPurpose::CoffeeSearch:
      t.trim();
      if (!brewdb::searchCoffees(t)) {
        brewdbBusy();
        return;
      }
      pickSearch = t;
      openPick();
      return;
    case KbPurpose::RecipeField:
      if (setDraftField(static_cast<Field>(kb.arg), t)) screen = kb.back;
      return;
    case KbPurpose::Grind:
      t.trim();
      if (!brewdb::setGrind(t)) {
        brewdbBusy();
        return;
      }
      screen = kb.back;
      return;
    case KbPurpose::GrindTime: {
      float v;
      if (!readNumber(t, 600.0f, v)) return;
      if (!brewdb::setGrindTime(v)) {
        brewdbBusy();
        return;
      }
      screen = kb.back;
      return;
    }
    case KbPurpose::WifiPass:
      saveWifiAndRestart(kbPendingSsid, t);
      return;
  }
}

/// Pfeil nach oben (Umschalttaste).
void iconShift(int cx, int cy, int s, uint16_t col, bool filled, uint16_t bg) {
  canvas.fillTriangle(cx, cy - s / 2, cx - s / 2, cy, cx + s / 2, cy, col);
  canvas.fillRect(cx - s / 4, cy, s / 2, s / 2, col);
  if (!filled) {
    canvas.fillTriangle(cx, cy - s / 2 + 5, cx - s / 2 + 8, cy - 2, cx + s / 2 - 8, cy - 2, bg);
    canvas.fillRect(cx - s / 4 + 3, cy - 2, s / 2 - 6, s / 2 - 1, bg);
  }
}

/// Rücktaste: Pfeil nach links.
void iconBackspace(int cx, int cy, int s, uint16_t col) {
  canvas.fillTriangle(cx - s / 2, cy, cx - s / 8, cy - s / 3, cx - s / 8, cy + s / 3, col);
  canvas.fillRect(cx - s / 8, cy - s / 8, s * 5 / 8, s / 4, col);
}

void drawKeyboard() {
  const int x = kMargin, w = scrW - 2 * kMargin;
  // ABBRECHEN / OK oben rechts – unten brauchen die Tasten den Platz
  const bool next = kb.purpose == KbPurpose::CloudUser || kb.purpose == KbPurpose::WifiSsid;
  constexpr int bw = 200, bh = 60;
  button(x + w - bw, kContentTop - 4, bw, bh, next ? TR("WEITER", "NEXT", "SUIVANT", "SIGUIENTE", "AVANTI") : "OK", C.accent, C.dark, Act::KbOk, 0, &fTitle);
  button(x + w - 2 * bw - 16, kContentTop - 4, bw, bh, TR("ABBRECHEN", "CANCEL", "ANNULER", "CANCELAR", "ANNULLA"), C.raised, C.text, Act::KbCancel);
  font(fTitle);
  text(fit(kb.title, w - 2 * bw - 40), x, kContentTop + 26, fTitle, C.accent, textdatum_t::middle_left);

  // Eingabefeld
  const int fy = kContentTop + 68, fh = 72;
  card(x, fy, w, fh, C.raised);
  int fieldRight = x + w - 20;
  if (kb.secret) {
    constexpr int bw = 190;
    button(x + w - bw - 10, fy + 8, bw, fh - 16, kb.reveal ? TR("VERBERGEN", "HIDE", "MASQUER", "OCULTAR", "NASCONDI") : TR("ZEIGEN", "SHOW", "AFFICHER", "MOSTRAR", "MOSTRA"), C.card, C.text, Act::KbShowPw);
    fieldRight = x + w - bw - 30;
  }
  String shown = kb.text;
  if (kb.secret && !kb.reveal) {
    shown = "";
    for (size_t i = utf8Len(kb.text); i > 0; --i) shown += '*';
  }
  font(fTitle);
  shown = fitTail(shown, fieldRight - x - 40);
  text(shown, x + 24, fy + fh / 2, fTitle, C.text, textdatum_t::middle_left);
  font(fTitle);
  if ((millis() / 500) % 2 == 0) {  // Cursor blinkt
    const int cxp = x + 26 + canvas.textWidth(shown);
    canvas.fillRect(cxp, fy + 18, 3, fh - 36, C.accent);
  }
  // Hinweis und Länge
  char cnt[16];
  snprintf(cnt, sizeof(cnt), "%u/%u", (unsigned)kb.text.length(), (unsigned)kb.maxLen);
  font(fSmall);
  const int cntW = canvas.textWidth(cnt);
  text(cnt, x + w, fy + fh + 22, fSmall, C.faint, textdatum_t::middle_right);
  font(fSmall);
  text(fit(kb.hint, w - cntW - 24), x, fy + fh + 22, fSmall, C.muted, textdatum_t::middle_left);

  // Tasten: bis zum unteren Rand, Höhe begrenzt (hochkant ist viel Platz)
  constexpr int gap = 10;
  const int bottom = scrH - 16;
  const int areaTop = fy + fh + 44;
  const int keyH = std::min(110, (bottom - areaTop - (kKbRows - 1) * gap) / kKbRows);
  const int top = bottom - kKbRows * keyH - (kKbRows - 1) * gap;
  const float pitch = float(w + gap) / 11.0f;  // eine Einheit inkl. Abstand
  const KeyDef (&rows)[kKbRows][kKbCols] = kb.symbols ? kSymbols : kLetters;
  for (int r = 0; r < kKbRows; ++r) {
    int pos2 = 0;  // Position in halben Einheiten
    const int ky = top + r * (keyH + gap);
    for (int c = 0; c < kKbCols && rows[r][c].lo; ++c) {
      const KeyDef& k = rows[r][c];
      const int kx = x + static_cast<int>(pos2 * pitch / 2);
      const int kw = static_cast<int>((pos2 + k.w2) * pitch / 2) - static_cast<int>(pos2 * pitch / 2) - gap;
      pos2 += k.w2;
      const bool special = static_cast<uint8_t>(k.lo[0]) < 0x08;
      Act act = Act::Key;
      uint16_t bg = special ? C.raised : C.card;
      if (k.lo == kKeyShift) {
        act = Act::KbShift;
        if (kb.shift) bg = C.accent;
      } else if (k.lo == kKeyBack) {
        act = Act::KbBackspace;
      } else if (k.lo == kKeySym) {
        act = Act::KbSymbols;
      }
      canvas.fillSmoothRoundRect(kx, ky, kw, keyH, 12, bg);
      const int cx = kx + kw / 2, cy = ky + keyH / 2;
      const int is = std::min(40, keyH / 2);
      if (k.lo == kKeyShift) {
        const uint16_t fg = kb.shift ? C.dark : C.text;
        iconShift(cx, cy, is, fg, kb.shift > 0, bg);
        if (kb.shift == 2) canvas.fillRect(cx - is / 4, cy + is / 2 + 4, is / 2, 4, fg);  // feststellen
      } else if (k.lo == kKeyBack) {
        iconBackspace(cx, cy, is, C.text);
      } else if (k.lo == kKeySym) {
        text(kb.symbols ? "ABC" : "?123", cx, cy, fBold, C.text, textdatum_t::middle_center);
      } else if (k.lo[0] == ' ') {
        text(TR("Leerzeichen", "Space", "Espace", "Espacio", "Spazio"), cx, cy, fSmall, C.muted, textdatum_t::middle_center);
      } else {
        text(kb.shift ? k.up : k.lo, cx, cy, fTitle, C.text, textdatum_t::middle_center);
      }
      addZone(kx, ky, kw, keyH, act, r * 16 + c);
    }
  }
}

// ---------------------------------------------------------------------------
// WLAN einrichten
// ---------------------------------------------------------------------------
std::vector<net::ScanResult> wifiList;  ///< wie im letzten Bild angezeigt (für das Antippen)

std::vector<String> wifiKnown;          ///< gemerkte WLANs
constexpr int kWifiAbsent = -1000;      ///< gemerkt, aber gerade nicht zu sehen

void drawWifi() {
  const int x = kMargin, w = scrW - 2 * kMargin;
  text(TR("WLAN einrichten", "Set up Wi-Fi", "Configurer le Wi-Fi", "Configurar Wi-Fi", "Configura Wi-Fi"), x, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
  const String cur = net::connected() ? TR("Verbunden mit ", "Connected to ", "Connecté à ", "Conectado a ", "Collegato a ") + net::networkName() + "  ·  IP " + net::ip()
                     : net::apActive() ? TR("Eigenes WLAN ", "Own Wi-Fi ", "Wi-Fi propre ", "Wi-Fi propio ", "Wi-Fi proprio ") + net::networkName() + "  ·  IP " + net::ip()
                                       : String(TR("Verbinde …", "Connecting …", "Connexion …", "Conectando …", "Connessione …"));
  font(fText);
  text(fit(cur, w), x, kContentTop + 70, fText, net::connected() ? C.ok : C.warn, textdatum_t::middle_left);

  const bool busy = net::scanning();
  wifiList = net::scanResults();
  // Gemerkte zuerst, auch wenn sie gerade nicht zu sehen sind
  wifiKnown = net::knownNetworks();
  const auto isKnown = [&](const net::ScanResult& r) { return std::find(wifiKnown.begin(), wifiKnown.end(), r.ssid) != wifiKnown.end(); };
  for (const String& ssid : wifiKnown) {
    if (std::any_of(wifiList.begin(), wifiList.end(), [&](const net::ScanResult& r) { return r.ssid == ssid; })) continue;
    net::ScanResult r;
    r.ssid = ssid;
    r.rssi = kWifiAbsent;
    wifiList.push_back(r);
  }
  std::stable_partition(wifiList.begin(), wifiList.end(), isKnown);
  constexpr int rh = 76, gap = 10;
  int y = kContentTop + 110;
  const int bottom = barY - 16;
  const int rowsFit = (bottom - y + gap) / (rh + gap);
  const int nets = std::min<int>(wifiList.size(), std::max(0, rowsFit - 2));  // Platz für die zwei Zeilen unten
  if (wifiList.empty()) {
    card(x, y, w, rh);
    text(busy ? TR("Suche läuft …", "Searching …", "Recherche …", "Buscando …", "Ricerca …") : TR("Keine WLANs gefunden – NEU SUCHEN oder Namen eingeben", "No Wi-Fi found – SEARCH AGAIN or enter a name", "Aucun Wi-Fi trouvé – RECHERCHER ou saisir un nom", "No se encontró Wi-Fi – BUSCAR DE NUEVO o introducir nombre", "Nessun Wi-Fi trovato – CERCA ANCORA o inserisci il nome"), x + 24, y + rh / 2,
         fText, C.muted, textdatum_t::middle_left);
    y += rh + gap;
  }
  const String connected = net::connected() ? net::networkName() : String();
  for (int i = 0; i < nets; ++i, y += rh + gap) {
    const net::ScanResult& r = wifiList[i];
    card(x, y, w, rh);
    const int level = wifiLevel(r.rssi);
    const bool saved = isKnown(r), absent = r.rssi == kWifiAbsent;
    iconWifi(x + 24, y + rh / 2 + 14, level, absent ? C.line : C.text);
    const bool isCur = r.ssid == connected;
    const bool ask = pending(Act::WifiPick, i);
    int rx = x + w - 24;
    addZone(x, y, w, rh, Act::WifiPick, i);
    if (saved) {  // später angelegte Flächen gewinnen
      const bool sure = pending(Act::WifiForget, i);
      constexpr int fw = 190;
      rx -= fw;
      button(rx, y + (rh - 56) / 2, fw, 56, sure ? TR("SICHER?", "SURE?", "SÛR ?", "¿SEGURO?", "SICURO?") : TR("VERGESSEN", "FORGET", "OUBLIER", "OLVIDAR", "DIMENTICA"), sure ? C.err : C.raised, sure ? C.text : C.err, Act::WifiForget, i);
      rx -= 20;
    }
    const char* right = ask ? TR("Verbinden? Startet neu", "Connect? Restarts", "Connecter ? Redémarre", "¿Conectar? Reinicia", "Collegare? Riavvia") : isCur ? TR("verbunden", "connected", "connecté", "conectado", "collegato") : absent ? TR("nicht in Reichweite", "out of range", "hors de portée", "fuera de alcance", "fuori portata") : saved ? TR("gemerkt", "saved", "enregistré", "guardada", "salvato") : r.open ? TR("offen", "open", "ouvert", "abierta", "aperta") : TR("mit Passwort", "with password", "avec mot de passe", "con contraseña", "con password");
    font(fText);
    const int rightW = canvas.textWidth(right);
    text(right, rx, y + rh / 2, fText, ask ? C.accent : isCur ? C.ok : C.muted, textdatum_t::middle_right);
    font(fTitle);
    text(fit(r.ssid, rx - x - 80 - rightW - 20), x + 80, y + rh / 2, fTitle, C.text, textdatum_t::middle_left);
  }
  // Name selbst eingeben (verstecktes WLAN) und Access-Point-Modus
  card(x, y, w, rh);
  text(TR("Anderes WLAN – Namen eingeben", "Other Wi-Fi – enter name", "Autre Wi-Fi – saisir le nom", "Otra Wi-Fi – introducir nombre", "Altro Wi-Fi – inserisci il nome"), x + 24, y + rh / 2, fBold, C.accent, textdatum_t::middle_left);
  addZone(x, y, w, rh, Act::WifiOther);
  y += rh + gap;
  const bool conf = pending(Act::WifiAp, 0);
  card(x, y, w, rh, conf ? C.err : C.card);
  font(fBold);
  text(fit(conf ? TR("SICHER? Alle WLANs vergessen und neu starten", "SURE? Forget all Wi-Fi and restart", "SÛR ? Oublier tous les Wi-Fi et redémarrer", "¿SEGURO? Olvidar todas y reiniciar", "SICURO? Dimentica tutti e riavvia") : TR("Kein WLAN – eigenes WLAN (Access-Point) öffnen", "No Wi-Fi – open own Wi-Fi (access point)", "Pas de Wi-Fi – ouvrir un Wi-Fi propre (point d’accès)", "Sin Wi-Fi – abrir Wi-Fi propio (punto de acceso)", "Nessun Wi-Fi – apri Wi-Fi proprio (access point)"),
           w - 48),
       x + 24, y + rh / 2, fBold, conf ? C.text : C.muted, textdatum_t::middle_left);
  addZone(x, y, w, rh, Act::WifiAp);

  const BarButton b[] = {{TR("ZURÜCK", "BACK", "RETOUR", "VOLVER", "INDIETRO"), C.raised, C.text, Act::Back},
                         {busy ? TR("SUCHT …", "SEARCHING …", "RECHERCHE …", "BUSCANDO …", "RICERCA …") : TR("NEU SUCHEN", "SEARCH AGAIN", "RECHERCHER", "BUSCAR DE NUEVO", "CERCA ANCORA"), C.accent, C.dark, Act::WifiScan}};
  buttonBar(b, 2);
}

// ---------------------------------------------------------------------------
// Textansicht (Diagnosebericht, Profil-Klartext)
// ---------------------------------------------------------------------------
enum class TextSrc : uint8_t { Diag, Slot };
TextSrc tvSrc = TextSrc::Diag;
int tvArg = 0;
String tvTitle, tvRaw;
std::vector<String> tvLines;   ///< umgebrochene Zeilen
int tvWrapW = 0;               ///< Breite, für die tvLines umgebrochen wurden (0 = neu umbrechen)
int tvScroll = 0;
int tvTop = 0, tvBottom = 0;   ///< verschiebbarer Bereich (für das Wischen)
constexpr int kTvLineH = 30;

void loadText() {
  tvRaw = "";
  if (tvSrc == TextSrc::Diag) {
    tvTitle = TR("Diagnosebericht", "Diagnostic report", "Rapport de diagnostic", "Informe de diagnóstico", "Rapporto diagnostico");
    app().diagnosticsText(tvRaw);
  } else {
    tvTitle = String("Setup ") + String(tvArg + 1) + TR(" – Klartext", " – plain text", " – texte", " – texto", " – testo");
    if (!app().slotText(tvArg, tvRaw)) tvRaw = TR("Dieses Setup gibt es nicht", "This setup does not exist", "Ce setup n’existe pas", "Este setup no existe", "Questo setup non esiste");
  }
  tvWrapW = 0;
}

void openText(TextSrc src, int arg) {
  tvSrc = src;
  tvArg = arg;
  tvScroll = 0;
  loadText();
  screen = Screen::TextView;
}

/// Bricht einen Absatz an Leerzeichen um (zu lange Wörter hart). Schrift: fSmall.
void wrapParagraph(const String& para, int w) {
  if (canvas.textWidth(para) <= w) {
    tvLines.push_back(para);
    return;
  }
  size_t start = 0;
  while (start < para.length()) {
    int width = 0;
    size_t i = start, lastSpace = 0;
    while (i < para.length()) {
      size_t next = i + 1;
      while (next < para.length() && (static_cast<uint8_t>(para[next]) & 0xC0) == 0x80) ++next;
      const int cw = canvas.textWidth(para.substring(i, next));
      if (width + cw > w && i > start) break;
      if (para[i] == ' ') lastSpace = i;
      width += cw;
      i = next;
    }
    if (i >= para.length()) {
      tvLines.push_back(para.substring(start));
      return;
    }
    const size_t end = lastSpace > start ? lastSpace : i;
    tvLines.push_back(para.substring(start, end));
    start = end;
    while (start < para.length() && para[start] == ' ') ++start;
  }
}

void wrapText(int w) {
  tvLines.clear();
  font(fSmall);
  int start = 0;
  const int len = tvRaw.length();
  while (start <= len) {
    int end = tvRaw.indexOf('\n', start);
    if (end < 0) end = len;
    String para = tvRaw.substring(start, end);
    para.replace("\r", "");
    para.replace("\t", "    ");
    wrapParagraph(para, w);
    if ((tvLines.size() & 31) == 0) pollTouch();
    start = end + 1;
  }
  tvWrapW = w;
}

void drawTextView() {
  const int x = kMargin, w = scrW - 2 * kMargin;
  font(fTitle);
  text(fit(tvTitle, w), x, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
  tvTop = kContentTop + 60;
  tvBottom = barY - 16;
  card(x, tvTop, w, tvBottom - tvTop);
  const int innerW = w - 64;
  if (tvWrapW != innerW) wrapText(innerW);
  const int viewTop = tvTop + 16, viewH = tvBottom - tvTop - 32;
  const int contentH = tvLines.size() * kTvLineH;
  tvScroll = constrain(tvScroll, 0, std::max(0, contentH - viewH));
  canvas.setClipRect(x, viewTop, w, viewH);
  font(fSmall);
  canvas.setTextColor(C.text);
  canvas.setTextDatum(textdatum_t::top_left);
  for (size_t i = tvScroll / kTvLineH; i < tvLines.size(); ++i) {
    const int yy = viewTop + static_cast<int>(i) * kTvLineH - tvScroll;
    if (yy > viewTop + viewH) break;
    canvas.drawString(tvLines[i], x + 32, yy);
    if ((i & 15) == 0) pollTouch();
  }
  canvas.clearClipRect();
  if (contentH > viewH) {
    const int trackH = viewH - 20;
    const int thumbH = std::max(40, trackH * viewH / contentH);
    const int thumbY = viewTop + 10 + (trackH - thumbH) * tvScroll / std::max(1, contentH - viewH);
    canvas.fillSmoothRoundRect(x + w - 16, thumbY, 6, thumbH, 3, C.faint);
  }
  const BarButton b[] = {{TR("ZURÜCK", "BACK", "RETOUR", "VOLVER", "INDIETRO"), C.raised, C.text, Act::Back},
                         {TR("NEU LADEN", "RELOAD", "RECHARGER", "RECARGAR", "RICARICA"), C.accent, C.dark, Act::TextReload}};
  buttonBar(b, 2);
}

// ---------------------------------------------------------------------------
// Bezüge auf der SD-Karte: Liste und Einzelansicht mit Brühkurve
// ---------------------------------------------------------------------------
constexpr size_t kSdPage = 30;          ///< so viele Einträge auf einmal lesen
constexpr int kSdRowH = 84;
std::vector<shotlog::Entry> sdList;     ///< gelesene Einträge, der neueste zuerst
size_t sdTotal = 0;
int sdScroll = 0, sdContentH = 0;
int sdTop = 0, sdBottom = 0;            ///< verschiebbarer Bereich (für das Wischen)
int sdSel = -1;                         ///< geöffneter Eintrag
Screen sdFrom = Screen::Main;           ///< dahin führt ZURÜCK aus der Liste
CurvePoint sdCurve[recorder::kMaxPoints];
size_t sdCurveN = 0;

void sdLoadMore() {
  if (sdList.size() >= sdTotal) return;
  const size_t first = sdList.size();
  sdList.resize(first + kSdPage);
  const size_t n = shotlog::list(first, sdList.data() + first, kSdPage);
  sdList.resize(first + n);
  if (n == 0) sdTotal = first;  // nicht lesbar: nicht endlos versuchen
}

void sdReload() {
  sdList.clear();
  sdTotal = shotlog::check() ? shotlog::count() : 0;
  sdLoadMore();
}

void openShotList(Screen from) {
  sdFrom = from;
  sdScroll = 0;
  sdReload();
  screen = Screen::ShotList;
}

void openShot(int i) {
  if (i < 0 || i >= static_cast<int>(sdList.size())) return;
  sdSel = i;
  sdCurveN = shotlog::readCurve(sdList[i].curve, sdCurve, recorder::kMaxPoints);
  screen = Screen::ShotDetail;
}

/// "JJJJ-MM-TT hh:mm:ss" -> "TT.MM.JJJJ  hh:mm"
String sdDate(const char* stamp) {
  int Y, M, D, h, m;
  if (sscanf(stamp, "%d-%d-%d %d:%d", &Y, &M, &D, &h, &m) != 5) {
    return TR("ohne Uhrzeit", "no time", "sans heure", "sin hora", "senza orario");
  }
  char buf[24];
  snprintf(buf, sizeof(buf), "%02d.%02d.%04d  %02d:%02d", D, M, Y, h, m);
  return buf;
}

/// "18.0 g → 36.2 g  ·  1:2.01" (was bekannt ist)
String sdDoseYield(const shotlog::Entry& e) {
  char buf[48] = "";
  if (!isnan(e.doseG) && !isnan(e.yieldG) && e.doseG > 0.1f) {
    snprintf(buf, sizeof(buf), e.kind == filter::Kind::Espresso ? "%.1f g → %.1f g  ·  1:%.2f" : "%.1f g → %.0f g  ·  1:%.1f", e.doseG, e.yieldG, e.yieldG / e.doseG);
  } else if (!isnan(e.yieldG)) {
    snprintf(buf, sizeof(buf), "%.1f g", e.yieldG);
  } else if (!isnan(e.doseG)) {
    snprintf(buf, sizeof(buf), TR("Dosis %.1f g", "Dose %.1f g", "Dose %.1f g", "Dosis %.1f g", "Dose %.1f g"), e.doseG);
  }
  return buf;
}

void drawShotList() {
  const int x = kMargin, w = scrW - 2 * kMargin;
  char title[64];
  snprintf(title, sizeof(title), TR("Bezüge auf der SD-Karte  ·  %u", "Shots on the SD card  ·  %u", "Extractions sur la carte SD  ·  %u", "Extracciones en la tarjeta SD  ·  %u", "Erogazioni sulla scheda SD  ·  %u"), (unsigned)sdTotal);
  text(title, x, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
  sdTop = kContentTop + 60;
  sdBottom = barY - 16;
  card(x, sdTop, w, sdBottom - sdTop);
  const int viewTop = sdTop + 8, viewH = sdBottom - sdTop - 16;
  if (!shotlog::available()) {
    text(TR("Keine SD-Karte", "No SD card", "Pas de carte SD", "Sin tarjeta SD", "Nessuna scheda SD"), x + 32, viewTop + 40, fText, C.faint, textdatum_t::middle_left);
  } else if (sdList.empty()) {
    text(TR("Noch keine Bezüge gespeichert", "No shots saved yet", "Aucune extraction enregistrée", "Aún no hay extracciones guardadas", "Ancora nessuna erogazione salvata"), x + 32, viewTop + 40, fText, C.faint, textdatum_t::middle_left);
  }
  // Beim Verschieben nach unten weitere Einträge nachladen
  sdContentH = static_cast<int>(sdList.size()) * kSdRowH;
  if (sdList.size() < sdTotal && sdScroll + viewH > sdContentH - 2 * kSdRowH) {
    sdLoadMore();
    sdContentH = static_cast<int>(sdList.size()) * kSdRowH;
  }
  sdScroll = constrain(sdScroll, 0, std::max(0, sdContentH - viewH));
  canvas.setClipRect(x, viewTop, w, viewH);
  clipTop = viewTop;
  clipBottom = viewTop + viewH;
  for (size_t i = sdScroll / kSdRowH; i < sdList.size(); ++i) {
    const int ry = viewTop + static_cast<int>(i) * kSdRowH - sdScroll;
    if (ry > viewTop + viewH) break;
    const shotlog::Entry& e = sdList[i];
    if (i) canvas.drawFastHLine(x + 24, ry, w - 48, C.line);
    const int cy = ry + kSdRowH / 2;
    text(sdDate(e.stamp), x + 32, cy - 14, fBold, C.text, textdatum_t::middle_left);
    font(fSmall);
    text(fit(e.profile, 360), x + 32, cy + 18, fSmall, C.muted, textdatum_t::middle_left);
    String values = sdDoseYield(e);
    if (!portrait && !isnan(e.grindS)) {  // hochkant ist kein Platz, dort steht sie beim Bezug
      char g[40];
      snprintf(g, sizeof(g), TR("%.1f s gemahlen", "ground %.1f s", "moulu %.1f s", "molido %.1f s", "macinato %.1f s"), e.grindS);
      values = String(g) + (values.length() ? "  ·  " : "") + values;
    }
    text(values, x + w - 260, cy, fText, C.muted, textdatum_t::middle_right);
    text(shotTime(e), x + w - 32, cy, fTitle, C.text, textdatum_t::middle_right);
    addZone(x, ry, w, kSdRowH, Act::SdShotOpen, static_cast<int>(i));
    if ((i & 7) == 0) pollTouch();
  }
  canvas.clearClipRect();
  clipTop = 0;
  clipBottom = scrH;
  if (sdContentH > viewH) {
    const int trackH = viewH - 20;
    const int thumbH = std::max(40, trackH * viewH / sdContentH);
    const int thumbY = viewTop + 10 + (trackH - thumbH) * sdScroll / std::max(1, sdContentH - viewH);
    canvas.fillSmoothRoundRect(x + w - 16, thumbY, 6, thumbH, 3, C.faint);
  }
  const BarButton b[] = {{TR("ZURÜCK", "BACK", "RETOUR", "VOLVER", "INDIETRO"), C.raised, C.text, Act::Back},
                         {TR("NEU LADEN", "RELOAD", "RECHARGER", "RECARGAR", "RICARICA"), C.accent, C.dark, Act::SdReload}};
  buttonBar(b, 2);
}

/// Auswahl eines Brühprofils oder Kaffees von brewdb.
void drawPick() {
  brewdb::ListKind kind;
  bool loading;
  uint32_t seq;
  brewdb::choicesState(kind, loading, seq);
  if (seq != pickList.seq || loading != pickList.loading) pickList = brewdb::choices();
  const bool coffees = pickList.kind == brewdb::ListKind::Coffees, recipes = pickList.kind == brewdb::ListKind::Recipes;
  const int x = kMargin, w = scrW - 2 * kMargin;
  String title = coffees ? (pickSearch.length() ? String(TR("Kaffees: ", "Coffees: ", "Cafés : ", "Cafés: ", "Caffè: ")) + pickSearch
                                                : String(TR("Zuletzt verwendete Kaffees", "Recently used coffees", "Cafés récents", "Cafés recientes", "Caffè recenti")))
                         : pickAll ? String(TR("Alle Brühprofile", "All brew profiles", "Tous les profils", "Todos los perfiles", "Tutti i profili"))
                                   : String(TR("Brühprofile für ", "Brew profiles for ", "Profils pour ", "Perfiles para ", "Profili per ")) + pickSetup.coffee;
  // Nur Brühprofile des eingestellten Kaffees, außer nach ALLE
  std::vector<int> shown;
  for (size_t i = 0; i < pickList.items.size(); ++i) {
    if (!recipes || pickAll || pickList.items[i].coffeeId == pickSetup.coffeeId) shown.push_back(static_cast<int>(i));
  }
  // Das eingestellte steht oben
  const uint32_t current = recipes ? pickSetup.recipeId : pickSetup.coffeeId;
  std::stable_partition(shown.begin(), shown.end(), [&](int i) { return current && pickList.items[i].id == current; });
  font(fTitle);
  text(fit(title, w), x, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
  pickTop = kContentTop + 60;
  pickBottom = barY - 16;
  card(x, pickTop, w, pickBottom - pickTop);
  const int viewTop = pickTop + 8, viewH = pickBottom - pickTop - 16;
  if (pickList.loading || shown.empty()) {
    const char* msg = pickList.loading ? TR("lädt …", "loading …", "chargement …", "cargando …", "caricamento …")
                      : coffees ? (pickSearch.length() ? TR("Nichts gefunden", "Nothing found", "Aucun résultat", "Sin resultados", "Nessun risultato")
                                                       : TR("Noch keine. Tippe auf SUCHEN.", "None yet. Tap SEARCH.", "Aucun pour l’instant. Touche CHERCHER.", "Aún ninguno. Toca BUSCAR.", "Ancora nessuno. Tocca CERCA."))
                      : !pickAll ? TR("Zu diesem Kaffee gibt es noch kein Brühprofil. NEU legt eines an, ALLE zeigt die der anderen Kaffees zum Kopieren.", "No brew profile for this coffee yet. NEW creates one, ALL shows those of other coffees to copy.", "Pas encore de profil pour ce café. NOUVEAU en crée un, TOUS montre ceux des autres cafés à copier.", "Aún no hay perfil para este café. NUEVO crea uno, TODOS muestra los de otros cafés para copiar.", "Ancora nessun profilo per questo caffè. NUOVO ne crea uno, TUTTI mostra quelli di altri caffè da copiare.")
                                : TR("Noch keine Brühprofile. Tippe auf NEU oder merke dir eines auf opencoffeelab.com.", "No brew profiles yet. Tap NEW or save one on opencoffeelab.com.", "Aucun profil. Touche NOUVEAU ou ajoute un favori sur opencoffeelab.com.", "Aún no hay perfiles. Toca NUEVO o guarda uno en opencoffeelab.com.", "Ancora nessun profilo. Tocca NUOVO o salvane uno su opencoffeelab.com.");
    font(fText);
    canvas.setTextColor(C.muted);
    drawWrapped(msg, x + 32, viewTop + 24, w - 64, 40, viewTop + viewH);
  }
  pickContentH = static_cast<int>(shown.size()) * kSdRowH;
  pickScroll = constrain(pickScroll, 0, std::max(0, pickContentH - viewH));
  canvas.setClipRect(x, viewTop, w, viewH);
  clipTop = viewTop;
  clipBottom = viewTop + viewH;
  for (size_t k = pickScroll / kSdRowH; k < shown.size(); ++k) {
    const int ry = viewTop + static_cast<int>(k) * kSdRowH - pickScroll;
    if (ry > viewTop + viewH) break;
    const int i = shown[k];
    const brewdb::Choice& c = pickList.items[i];
    if (k) canvas.drawFastHLine(x + 24, ry, w - 48, C.line);
    const int cy = ry + kSdRowH / 2;
    const String target = recipeTarget(c.doseG, c.yieldG, c.timeS);
    constexpr int copyW = 180;
    const int right = x + w - 32 - (recipes ? copyW + 20 : 0);
    font(fText);
    const int targetW = (target.length() ? canvas.textWidth(target) + 24 : 0) + (recipes ? copyW + 20 : 0);
    if (target.length()) text(target, right, cy, fText, C.muted, textdatum_t::middle_right);
    font(fBold);
    // Bei allen Brühprofilen steht der Kaffee vorn, sonst nennt ihn schon die Überschrift
    const bool byCoffee = recipes && pickAll && c.coffee.length();
    const bool isCurrent = current && c.id == current;
    text(fit(byCoffee ? c.coffee : c.title, w - 64 - targetW), x + 32, cy - 14, fBold, isCurrent ? C.accent : C.text, textdatum_t::middle_left);
    font(fSmall);
    String sub = byCoffee ? c.title + "  ·  " + c.sub : c.sub;
    if (c.basket.length()) sub += "  ·  " + c.basket;
    if (isCurrent) sub = String(TR("eingestellt", "selected", "sélectionné", "seleccionado", "selezionato")) + "  ·  " + sub;
    for (const brewdb::Gear& g : pickSetup.setups) {
      if (c.setupId && c.setupId != pickSetup.setupId && g.id == c.setupId) sub += String("  ·  ") + TR("anderes Setup: ", "other setup: ", "autre setup : ", "otro setup: ", "altro setup: ") + g.name;
    }
    text(fit(sub, w - 64 - targetW), x + 32, cy + 18, fSmall, C.muted, textdatum_t::middle_left);
    addZone(x, ry, w, kSdRowH, Act::BdPick, i);
    if (recipes) {  // nach der Zeile, damit der Button Vorrang hat
      button(x + w - 32 - copyW, cy - 30, copyW, 60, TR("KOPIEREN", "COPY", "COPIER", "COPIAR", "COPIA"), C.raised, C.text, Act::BdCopy, i);
    }
  }
  canvas.clearClipRect();
  clipTop = 0;
  clipBottom = scrH;
  if (pickContentH > viewH) {
    const int trackH = viewH - 20;
    const int thumbH = std::max(40, trackH * viewH / pickContentH);
    const int thumbY = viewTop + 10 + (trackH - thumbH) * pickScroll / std::max(1, pickContentH - viewH);
    canvas.fillSmoothRoundRect(x + w - 16, thumbY, 6, thumbH, 3, C.faint);
  }
  const BarButton b[] = {{TR("ZURÜCK", "BACK", "RETOUR", "VOLVER", "INDIETRO"), C.raised, C.text, Act::Back},
                         coffees ? BarButton{TR("SUCHEN", "SEARCH", "CHERCHER", "BUSCAR", "CERCA"), C.accent, C.dark, Act::BdSearch}
                                 : BarButton{TR("NEU", "NEW", "NOUVEAU", "NUEVO", "NUOVO"), C.accent, C.dark, Act::BdNew},
                         {pickAll ? TR("NUR DIESER", "THIS ONE", "CE CAFÉ", "SOLO ESTE", "SOLO QUESTO") : TR("ALLE", "ALL", "TOUS", "TODOS", "TUTTI"), C.raised, C.text, Act::BdAll}};
  buttonBar(b, coffees || !pickSetup.coffeeId ? 2 : 3);
}

const char* fieldLabel(Field f) {
  switch (f) {
    case Field::Title:  return TR("Name", "Name", "Nom", "Nombre", "Nome");
    case Field::Coffee: return TR("Kaffee", "Coffee", "Café", "Café", "Caffè");
    case Field::Dose:   return TR("Dosis", "Dose", "Dose", "Dosis", "Dose");
    case Field::Bloom:  return "Blooming";
    case Field::BloomTime: return TR("Blooming-Zeit", "Bloom time", "Durée de préinfusion", "Tiempo de preinfusión", "Tempo di preinfusione");
    case Field::Pours:  return TR("Güsse", "Pours", "Versements", "Vertidos", "Versate");
    case Field::Press:  return TR("Pressen", "Press", "Presser", "Presionar", "Premere");
    case Field::Yield:  return draft.kind != filter::Kind::Espresso ? TR("Wasser", "Water", "Eau", "Agua", "Acqua") : TR("In der Tasse", "In the cup", "Dans la tasse", "En la taza", "In tazza");
    case Field::Time:   return draft.kind != filter::Kind::Espresso ? TR("Gesamtzeit", "Total time", "Temps total", "Tiempo total", "Tempo totale") : TR("Bezugszeit", "Shot time", "Durée d’extraction", "Tiempo de extracción", "Tempo di erogazione");
    case Field::GrindTime: return TR("Mahldauer", "Grind time", "Durée de mouture", "Tiempo de molienda", "Tempo di macinatura");
    default:            return TR("Mahlgrad", "Grind setting", "Mouture", "Molienda", "Macinatura");
  }
}

/// Neues Brühprofil: Zeile antippen zum Ändern, Zahlen auch mit − / +.
void drawRecipe() {
  if (draftSaving && !brewdb::working()) {  // Antwort ist da; bei einem Fehler bleiben die Eingaben stehen
    draftSaving = false;
    if (brewdb::lastOk()) {
      screen = Screen::Menu;
      menuScroll = 0;
    }
  }
  const int x = kMargin, w = scrW - 2 * kMargin;
  text(draft.copyOf ? TR("Brühprofil kopieren", "Copy brew profile", "Copier le profil", "Copiar perfil", "Copia profilo") : TR("Neues Brühprofil", "New brew profile", "Nouveau profil", "Perfil nuevo", "Nuovo profilo"),
       x, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
  const std::vector<Field> fields = draftFields();
  // Viele Zeilen stehen quer in zwei Spalten
  const int cols = !portrait && fields.size() > 7 ? 2 : 1, gap = 12;
  const int n = (static_cast<int>(fields.size()) + cols - 1) / cols, w0 = w;
  const int top = kContentTop + 56, rh = std::min(100, (barY - 12 - top) / n);
  for (size_t k = 0; k < fields.size(); ++k) {
    const Field f = fields[k];
    const int i = static_cast<int>(f);
    const int w = (w0 - gap * (cols - 1)) / cols, x = kMargin + static_cast<int>(k) / n * (w + gap);
    const int y = top + static_cast<int>(k) % n * rh, h = rh - 8, cy = y + h / 2;
    card(x, y, w, h);
    addZone(x, y, w, h, Act::RcEdit, i);
    text(fieldLabel(f), x + 24, cy, fBold, C.muted, textdatum_t::middle_left);
    int right = x + w - 24;
    String value = f == Field::Title ? draft.title : f == Field::Coffee ? draft.coffee : draft.grind;
    if (const float* v = draftNumber(f)) {
      const int bh = std::min(60, h - 8);
      right -= 72;
      button(right, cy - bh / 2, 72, bh, "+", C.raised, C.text, Act::RcPlus, i, &fTitle);
      right -= 84;
      button(right, cy - bh / 2, 72, bh, "–", C.raised, C.text, Act::RcMinus, i, &fTitle);
      right -= 24;
      value = isnan(*v) ? String() : f == Field::GrindTime ? grindSeconds(*v) + " s" : f == Field::Pours ? String(lroundf(*v)) : decimal(*v) + (isSeconds(f) ? " s" : " g");
    }
    font(fBold);
    text(value.length() ? fit(value, right - x - 24 - (portrait || cols > 1 ? 230 : 300)) : String("–"), right, cy, fBold, value.length() ? C.accent : C.muted, textdatum_t::middle_right);
  }
  const BarButton b[] = {{TR("ZURÜCK", "BACK", "RETOUR", "VOLVER", "INDIETRO"), C.raised, C.text, Act::Back},
                         {draftSaving ? TR("SPEICHERT …", "SAVING …", "ENREGISTRE …", "GUARDANDO …", "SALVA …") : TR("ANLEGEN", "CREATE", "CRÉER", "CREAR", "CREA"), C.accent, C.dark, Act::RcSave}};
  buttonBar(b, 2);
}

void drawShotDetail() {
  if (sdSel < 0 || sdSel >= static_cast<int>(sdList.size())) {
    screen = Screen::ShotList;
    return;
  }
  const shotlog::Entry& e = sdList[sdSel];
  const int x = kMargin, w = scrW - 2 * kMargin;
  text(sdDate(e.stamp), x, kContentTop + 24, fTitle, C.accent, textdatum_t::middle_left);
  char buf[64];
  snprintf(buf, sizeof(buf), "%u / %u", (unsigned)(sdSel + 1), (unsigned)sdTotal);
  const int delW = portrait ? 160 : 190;
  const bool sure = pending(Act::SdDelete, sdSel);
  button(x + w - delW, kContentTop - 4, delW, 56, sure ? TR("SICHER?", "SURE?", "SÛR ?", "¿SEGURO?", "SICURO?") : TR("LÖSCHEN", "DELETE", "SUPPRIMER", "BORRAR", "ELIMINA"),
         sure ? C.err : C.raised, sure ? C.dark : C.text, Act::SdDelete, sdSel);
  int left = x + w - delW - 24;  // linke Kante der Bedienelemente
  const brewdb::Config bc = brewdb::config();
  if (bc.enabled && bc.key[0] && (sdCurveN >= 2 || e.kind != filter::Kind::Espresso) && e.stamp[0]) {  // Kurve und Werte ins Brühprofil auf brewdb
    brewdb::keepWarm();
    const int saveW = portrait ? 190 : 220;
    const bool ask = pending(Act::SdSave, sdSel);
    left += 8 - saveW;
    button(left, kContentTop - 4, saveW, 56, ask ? TR("SICHER?", "SURE?", "SÛR ?", "¿SEGURO?", "SICURO?") : TR("INS PROFIL", "TO PROFILE", "AU PROFIL", "AL PERFIL", "NEL PROFILO"),
           ask ? C.accent : C.raised, ask ? C.dark : C.text, Act::SdSave, sdSel);
    left -= 24;
  }
  font(fTitle);
  const int dateRight = x + canvas.textWidth(sdDate(e.stamp)) + 16;
  font(fText);
  if (left - canvas.textWidth(buf) > dateRight) text(buf, left, kContentTop + 24, fText, C.muted, textdatum_t::middle_right);  // hochkant fehlt der Platz

  // Angaben als Kacheln: Wert groß, Bezeichnung klein
  struct Fact { const char* label; String value; };
  std::vector<Fact> facts;
  auto num = [](float v, const char* fmt) {
    char b[24];
    snprintf(b, sizeof(b), fmt, v);
    return String(b);
  };
  facts.push_back({TR("Bezugszeit", "Shot time", "Durée", "Tiempo", "Tempo"), shotTime(e)});
  if (!isnan(e.doseG)) facts.push_back({TR("Dosis", "Dose", "Dose", "Dosis", "Dose"), num(e.doseG, "%.1f g")});
  if (!isnan(e.yieldG)) facts.push_back(e.kind == filter::Kind::Espresso ? Fact{TR("Ertrag", "Yield", "Rendement", "Rendimiento", "Resa"), num(e.yieldG, "%.1f g")} : Fact{TR("Wasser", "Water", "Eau", "Agua", "Acqua"), num(e.yieldG, "%.0f g")});
  if (!isnan(e.doseG) && !isnan(e.yieldG) && e.doseG > 0.1f) facts.push_back({TR("Verhältnis", "Ratio", "Ratio", "Proporción", "Rapporto"), num(e.yieldG / e.doseG, "1:%.2f")});
  if (!isnan(e.grindS)) facts.push_back({TR("Mahldauer", "Grind time", "Durée de mouture", "Tiempo de molienda", "Tempo di macinatura"), num(e.grindS, "%.1f s")});
  if (!isnan(e.coffeeTemp)) facts.push_back({TR("Kaffeekessel", "Coffee boiler", "Chaudière café", "Caldera café", "Caldaia caffè"), num(e.coffeeTemp, "%.1f °C")});
  constexpr int fh = 96, gap = 16;
  const int count = static_cast<int>(facts.size()), perRow = portrait ? std::min(3, count) : count;
  const int fw = (w - gap * (perRow - 1)) / perRow;
  int fy = kContentTop + 60;
  for (int i = 0; i < count; ++i) {
    if (i && i % perRow == 0) fy += fh + gap;
    const int fx = x + i % perRow * (fw + gap);
    card(fx, fy, fw, fh);
    text(facts[i].label, fx + 20, fy + 26, fSmall, C.muted, textdatum_t::middle_left);
    font(fTitle);
    text(fit(facts[i].value, fw - 40), fx + 20, fy + 64, fTitle, C.text, textdatum_t::middle_left);
  }
  // Profil, Maschine, Zeitquelle
  String line = String("Setup: ") + e.profile;
  if (e.machine[0]) line += TR("   ·   Maschine: ", "   ·   Machine: ", "   ·   Machine : ", "   ·   Máquina: ", "   ·   Macchina: ") + String(e.machine);
  if (e.kind != filter::Kind::Espresso) line += String("   ·   ") + kindName(e.kind);
  else line += e.fromMachine ? TR("   ·   Zeit von der Maschine", "   ·   time from the machine", "   ·   temps de la machine", "   ·   tiempo de la máquina", "   ·   tempo dalla macchina")
                        : TR("   ·   Zeit von der Erkennung", "   ·   time from detection", "   ·   temps de la détection", "   ·   tiempo de la detección", "   ·   tempo dal rilevamento");
  font(fText);
  text(fit(line, w), x, fy + fh + 30, fText, C.muted, textdatum_t::middle_left);

  const int cy = fy + fh + 60;
  if (sdCurveN >= 2) {
    drawCurve(x, cy, w, barY - 16 - cy, sdCurve, sdCurveN);
  } else {
    card(x, cy, w, barY - 16 - cy);
    text(TR("Keine Brühkurve (ohne Waage)", "No brew curve (no scale)", "Pas de courbe (sans balance)", "Sin curva (sin báscula)", "Nessuna curva (senza bilancia)"), x + w / 2, cy + (barY - 16 - cy) / 2, fText, C.faint, textdatum_t::middle_center);
  }
  // Neuer = weiter oben in der Liste (kleinerer Index), älter = weiter unten
  const bool newer = sdSel > 0;
  const bool older = sdSel + 1 < static_cast<int>(sdList.size()) || sdList.size() < sdTotal;
  const BarButton b[] = {{TR("ZURÜCK", "BACK", "RETOUR", "VOLVER", "INDIETRO"), C.raised, C.text, Act::Back},
                         {TR("« NEUER", "« NEWER", "« PLUS RÉCENT", "« MÁS RECIENTE", "« PIÙ RECENTE"), newer ? C.raised : C.card, newer ? C.text : C.faint, newer ? Act::SdNewer : Act::None},
                         {TR("ÄLTER »", "OLDER »", "PLUS ANCIEN »", "MÁS ANTIGUO »", "PIÙ VECCHIO »"), older ? C.raised : C.card, older ? C.text : C.faint, older ? Act::SdOlder : Act::None}};
  buttonBar(b, 3);
}

/// Kurze Meldung über der Button-Leiste (auf der Hauptseite steht sie in der Statuszeile).
void drawToast() {
  if (toastText.isEmpty() || millis() >= toastUntil || screen == Screen::Main) return;
  font(fBold);
  const String t = fit(toastText, scrW - 2 * kMargin - 48);
  const int w = canvas.textWidth(t) + 48, h = 60;
  const int x = (scrW - w) / 2;
  const int y = screen == Screen::Keyboard ? kContentTop + 150 : barY - h - 20;
  canvas.fillSmoothRoundRect(x, y, w, h, h / 2, C.text);
  text(t, scrW / 2, y + h / 2, fBold, C.bg, textdatum_t::middle_center);
}

// ---------------------------------------------------------------------------
// Touch
// ---------------------------------------------------------------------------
void handleAct(const Zone& z) {
  const SetItem it = static_cast<SetItem>(z.arg);
  switch (z.act) {
    case Act::Teach: screen = Screen::TeachSelect; break;
    case Act::Reset:
      if (snap.filterOn) {  // nur während des Brühens nachfragen
        if (snap.timerRunning && !confirmTap(z.act, 0)) break;
        app().cmdResetTimer();
        recorder::clear();
        break;
      }
      // Mit Waage: Auswahl, was auf 0 gesetzt wird; ohne Waage sofort den Timer
      if (snap.scaleConnected) {
        screen = Screen::ResetMenu;
      } else {
        app().cmdResetTimer();
        recorder::clear();
      }
      break;
    case Act::Brew:
      screen = Screen::Menu;
      tab = Tab::Brew;
      replaceFor = 0;
      menuScroll = 0;
      break;
    case Act::Menu:
      screen = Screen::Menu;
      tab = parentTab(tab);
      menuScroll = 0;
      break;
    case Act::Back:
      if (screen == Screen::Menu) app().flushSettings();  // Änderungen beim Verlassen sofort sichern
      // WLAN, Textansicht und Einlernen werden aus dem Menü geöffnet
      if (screen == Screen::ShotDetail) screen = Screen::ShotList;
      else if (screen == Screen::ShotList) screen = sdFrom;
      else if (screen == Screen::Recipe) {  // zurück zur Liste, die Kaffeesuche hat sie evtl. ersetzt
        draftSaving = false;
        if (pickList.kind == brewdb::ListKind::Recipes && !draftFromMenu) screen = Screen::Pick;
        else screen = Screen::Menu;
      } else if (screen == Screen::Pick && pickForDraft) {
        pickForDraft = false;
        screen = Screen::Recipe;
      }
      else if (screen == Screen::Menu && tab != parentTab(tab)) {
        tab = parentTab(tab);
        menuScroll = 0;
      }
      else screen = (screen == Screen::Wifi || screen == Screen::TextView || screen == Screen::Pick || screen == Screen::TeachSelect) ? Screen::Menu : Screen::Main;
      pendingAct = Act::None;
      break;
    case Act::PortafilterTare: {
      float g = NAN;
      bool waiting = false;
      if (!app().cmdTarePortafilter(&g, &waiting)) break;
      if (waiting) {
        toast(TR("Tariere, sobald die Waage ruhig liegt …", "Taring once the scale is steady …", "Tare dès que la balance est stable …", "Tarando cuando la báscula esté quieta …", "Taro appena la bilancia è ferma …"));
      } else if (isnan(g)) {
        toast(TR("Tariert – jetzt mahlen", "Tared – grind now", "Taré – moudre maintenant", "Tarado – ahora a moler", "Tarato – ora macina"));
      } else {
        char buf[64];
        snprintf(buf, sizeof(buf), TR("Siebträger %.1f g gespeichert – jetzt mahlen", "Portafilter %.1f g saved – grind now", "Porte-filtre %.1f g enregistré – moudre", "Portafiltro %.1f g guardado – a moler", "Portafiltro %.1f g salvato – macina"), g);
        toast(buf);
      }
      break;
    }
    case Act::TakeDose: app().cmdTakeDose(); break;  // die Meldung kommt als scale::notice()
    case Act::GuideButton: {
      const filter::Button b = static_cast<filter::Button>(z.arg);
      if (app().cmdFilterButton(b) && b == filter::Button::Restart) recorder::clear();
      break;
    }
    case Act::KindCycle: {
      const filter::Kind next = static_cast<filter::Kind>((static_cast<int>(snap.kind) + 1) % 3);
      if (!app().cmdSetKind(snap.activeSlot, next)) toast(TR("Erst fertig brühen", "Finish brewing first", "Termine d’abord", "Termina primero", "Prima finisci"));
      else recorder::clear();
      break;
    }
    case Act::SoundCycle: app().cmdSetSound((snap.filterSound + 1) % 3); break;
    case Act::FiltMinus: adjustRecipe(static_cast<Filt>(z.arg), -1); break;
    case Act::FiltPlus: adjustRecipe(static_cast<Filt>(z.arg), +1); break;
    case Act::BigToggle: bigView = bigShowsWeight ? BigView::Timer : BigView::Weight; break;
    case Act::LearnPump:    app().cmdStartTeach(TeachMode::Pump);    screen = Screen::Teach; break;
    case Act::LearnGrinder: app().cmdStartTeach(TeachMode::Grinder); screen = Screen::Teach; break;
    case Act::LearnNoise:   app().cmdStartTeach(TeachMode::Noise);   screen = Screen::Teach; break;
    case Act::ResetAll:   app().cmdResetTimer();      recorder::clear(); screen = Screen::Main; break;
    case Act::ResetTimer: app().cmdResetTimer(false); recorder::clear(); screen = Screen::Main; break;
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
      replaceFor = 0;
      menuScroll = 0;
      clearConfirm();
      pendingAct = Act::None;
      break;
    case Act::ItemMinus:  adjustItem(it, -1); break;
    case Act::ItemPlus:   adjustItem(it, +1); break;
    case Act::ItemToggle: {
      if (pendingToggle(it)) break;  // wartet noch auf die Rückmeldung
      const bool target = toggleState(it) <= 0;
      adjustItem(it, target ? +1 : -1);
      setPendingToggle(it, target);
      break;
    }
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

    // --- Profile ---
    case Act::SlotSelect:
      app().cmdSelectSlot(z.arg);
      menuScroll = 0;  // das gewählte steht jetzt oben
      toast(TR("Setup gewechselt", "Setup changed", "Setup changé", "Setup cambiado", "Setup cambiato"));
      break;
    case Act::SlotRename: {
      const String title = String("Setup ") + String(z.arg + 1) + TR(" umbenennen", " – rename", " – renommer", " – renombrar", " – rinomina");
      openKeyboard(KbPurpose::SlotName, z.arg, title, TR("Name des Setups, z. B. Maschine oder Ort", "setup name, e.g. machine or place", "nom du setup, p. ex. machine ou lieu", "nombre del setup, p. ej. máquina o lugar", "nome del setup, es. macchina o luogo"),
                   z.arg < (int)cfg::kProfileSlots ? String(slotList[z.arg].name) : String(),
                   ProfileSlot::kNameLen - 1, false);
      break;
    }
    case Act::SlotText: openText(TextSrc::Slot, z.arg); break;
    case Act::SlotDelete:
      if (confirmTap(z.act, z.arg)) {
        toast(app().cmdDeleteSlot(z.arg) ? TR("Aufnahmen gelöscht", "Recordings deleted", "Enregistrements supprimés", "Grabaciones borradas", "Registrazioni eliminate") : TR("Löschen fehlgeschlagen", "Deleting failed", "Échec de la suppression", "Error al borrar", "Eliminazione non riuscita"));
      }
      break;

    case Act::GearForget: {
      const settings::GearLink& g = slotList[(z.arg / 2) % cfg::kProfileSlots].gear;
      const bool grinder = z.arg % 2;
      if (confirmTap(z.act, z.arg)) {
        toast(app().cmdForgetGear(grinder ? g.grinderId : g.machineId, grinder) ? TR("Aufnahmen gelöscht", "Recordings deleted", "Enregistrements supprimés", "Grabaciones borradas", "Registrazioni eliminate") : TR("Löschen fehlgeschlagen", "Deleting failed", "Échec de la suppression", "Error al borrar", "Eliminazione non riuscita"));
      }
      break;
    }
    case Act::GrinderLink:
      toast(app().cmdLinkGrinder(z.arg) ? TR("Mühle zugeordnet", "Grinder assigned", "Moulin associé", "Molino asignado", "Macinino assegnato") : TR("Speichern fehlgeschlagen", "Saving failed", "Échec de l’enregistrement", "Error al guardar", "Salvataggio non riuscito"));
      break;

    // --- brewdb ---
    case Act::BdKey:
      openKeyboard(KbPurpose::BrewdbKey, 0, TR("Schlüssel von opencoffeelab.com", "Key from opencoffeelab.com", "Clé d’opencoffeelab.com", "Clave de opencoffeelab.com", "Chiave di opencoffeelab.com"),
                   TR("Groß- und Kleinschreibung beachten", "case-sensitive", "respecter majuscules et minuscules", "distingue mayúsculas y minúsculas", "rispetta maiuscole e minuscole"), "bdb_", sizeof(brewdb::Config::key) - 1, false);
      break;
    case Act::BdToggle: {
      brewdb::Config c = brewdb::config();
      c.enabled = !c.enabled;
      brewdb::setConfig(c);
      break;
    }
    case Act::BdRecipes:
      pickForDraft = false;
      pickAll = false;
      if (brewdb::loadRecipes()) openPick();
      else brewdbBusy();
      break;
    case Act::BdCoffees:
      pickForDraft = false;
      pickSearch = "";
      if (brewdb::searchCoffees("")) openPick();
      else brewdbBusy();
      break;
    case Act::BdSearch:
      openKeyboard(KbPurpose::CoffeeSearch, 0, TR("Kaffee suchen", "Search coffee", "Chercher un café", "Buscar café", "Cerca caffè"), TR("Name oder Rösterei", "name or roaster", "nom ou torréfacteur", "nombre o tostador", "nome o torrefazione"), pickSearch, 60, false);
      kb.back = Screen::Pick;
      break;
    case Act::BdGrind:
      openKeyboard(KbPurpose::Grind, 0, TR("Mahlgrad", "Grind setting", "Mouture", "Molienda", "Macinatura"), TR("gilt für alle neuen Bezüge", "applies to all new shots", "pour toutes les nouvelles extractions", "para todas las extracciones nuevas", "per tutte le nuove erogazioni"), brewdb::setup().grind, 40, false);
      break;
    case Act::BdGrindTime: {
      // Noch nichts eingestellt: mit der gemessenen Zeit anfangen
      const float t = brewdb::setup().grindTimeS;
      openKeyboard(KbPurpose::GrindTime, 0, TR("Mahldauer", "Grind time", "Durée de mouture", "Tiempo de molienda", "Tempo di macinatura"), TR("in Sekunden, wie an der Mühle eingestellt", "in seconds, as set on the grinder", "en secondes, comme réglé sur le moulin", "en segundos, como en el molino", "in secondi, come impostato sul macinino"),
                   !isnan(t) ? grindSeconds(t) : snap.lastGrindMs ? decimal(snap.lastGrindMs / 1000.0f) : String(), 6, false);
      break;
    }
    case Act::BdGrindMeasured:
      if (snap.lastGrindMs && !brewdb::setGrindTime(snap.lastGrindMs / 1000.0f)) brewdbBusy();
      break;
    case Act::BdPick:
      if (z.arg < static_cast<int>(pickList.items.size())) {
        const uint32_t id = pickList.items[z.arg].id;
        if (pickForDraft) {
          if (id != draft.coffeeId) {  // der alte Mahlgrad passt selten zum neuen Kaffee
            draft.grind = "";
            draft.grindTimeS = NAN;
          }
          draft.coffeeId = id;
          draft.coffee = pickList.items[z.arg].title;
          pickForDraft = false;
          screen = Screen::Recipe;
          break;
        }
        if (pickList.kind == brewdb::ListKind::Recipes ? brewdb::chooseRecipe(id) : brewdb::chooseCoffee(id)) screen = Screen::Menu;
        else brewdbBusy();
      }
      break;
    case Act::BdCopy:
      if (pickList.kind == brewdb::ListKind::Recipes && z.arg < static_cast<int>(pickList.items.size())) openRecipe(&pickList.items[z.arg]);
      break;
    case Act::BdNew: openRecipe(nullptr); break;
    case Act::BdCopyCurrent: {  // eingestelltes Brühprofil für dieses Setup übernehmen
      const brewdb::Setup s = brewdb::setup();
      if (!s.recipeId) break;
      brewdb::Choice c;
      c.id = s.recipeId;
      c.title = s.recipe;
      c.coffeeId = s.coffeeId;
      c.coffee = s.coffee;
      c.doseG = s.doseG;
      c.yieldG = s.yieldG;
      c.timeS = s.timeS;
      c.pour = s.pour;
      c.mine = s.recipeMine;
      c.setupId = s.recipeSetupId;
      openRecipe(&c);
      draftFromMenu = true;
      break;
    }
    case Act::BdSetup:
      if (z.arg >= static_cast<int>(setupIds.size())) break;
      switch (brewdb::chooseSetup(setupIds[z.arg])) {
        case brewdb::SetupChoice::Full:
          replaceFor = setupIds[z.arg];
          menuScroll = 0;
          break;
        case brewdb::SetupChoice::Busy: brewdbBusy(); break;
        default: break;  // die Meldung kommt mit der Antwort von brewdb
      }
      break;
    case Act::BdReplace:
      if (!confirmTap(z.act, z.arg)) break;
      if (brewdb::chooseSetup(replaceFor, z.arg) == brewdb::SetupChoice::Busy) {
        brewdbBusy();
        break;
      }
      replaceFor = 0;
      break;
    case Act::BdReplaceCancel: replaceFor = 0; break;
    case Act::SoundLoad:
    case Act::SoundSave: {
      const uint32_t id = slotList[z.arg % cfg::kProfileSlots].setupId;
      const bool load = z.act == Act::SoundLoad;
      if ((!load || brewdb::soundState(z.arg) == soundsync::State::Conflict) && !confirmTap(z.act, z.arg)) break;
      if (load ? brewdb::loadSounds(id) : brewdb::saveSounds(id)) toast(load ? TR("Aufnahmen werden geladen …", "Loading recordings …", "Chargement …", "Cargando grabaciones …", "Caricamento …") : TR("Aufnahmen werden gesichert …", "Saving recordings …", "Sauvegarde …", "Guardando grabaciones …", "Salvataggio …"));
      else brewdbBusy();
      break;
    }
    case Act::BdAll:
      pickAll = !pickAll;
      pickScroll = 0;
      break;
    case Act::BdGrindSave:
      if (!brewdb::saveGrind()) brewdbBusy();
      break;
    case Act::RcEdit: {
      if (draftSaving) break;
      const Field f = static_cast<Field>(z.arg);
      if (f == Field::Coffee) {
        pickSearch = "";
        if (brewdb::searchCoffees("")) {
          pickForDraft = true;
          openPick();
        } else {
          brewdbBusy();
        }
        break;
      }
      const float* v = draftNumber(f);
      openKeyboard(KbPurpose::RecipeField, z.arg, fieldLabel(f), v ? (f == Field::Pours ? TR("ohne Blooming", "without the bloom", "sans la préinfusion", "sin la preinfusión", "senza la preinfusione") : isSeconds(f) ? TR("in Sekunden", "in seconds", "en secondes", "en segundos", "in secondi") : TR("in Gramm", "in grams", "en grammes", "en gramos", "in grammi")) : "",
                   v ? (isnan(*v) ? String() : f == Field::GrindTime ? grindSeconds(*v) : decimal(*v)) : f == Field::Title ? draft.title : draft.grind, f == Field::Title ? 100 : v ? 6 : 40, false);
      break;
    }
    case Act::RcMinus:
    case Act::RcPlus: {
      const Field f = static_cast<Field>(z.arg);
      float* v = draftNumber(f);
      if (!v || draftSaving) break;
      const bool guided = draft.kind != filter::Kind::Espresso;
      const float dir = z.act == Act::RcPlus ? 1.0f : -1.0f;
      if (guided && isnan(*v) && f != Field::Dose && f != Field::GrindTime) *v = f == Field::Yield ? 288.0f : f == Field::Time ? 180.0f : f == Field::Pours ? 3.0f : f == Field::Press ? 30.0f : 40.0f;
      else if (guided && f != Field::Dose && f != Field::GrindTime) *v = constrain(*v + dir * (f == Field::Pours ? 1.0f : 5.0f), 1.0f, draftMax(f));
      else if (isnan(*v)) *v = f == Field::Dose ? 18.0f : f == Field::Yield ? 36.0f : f == Field::GrindTime ? 8.0f : 28.0f;  // üblicher Startwert
      else if (f == Field::GrindTime) *v = constrain(*v + (z.act == Act::RcPlus ? 0.05f : -0.05f), 0.1f, 600.0f);
      else *v = constrain(*v + (z.act == Act::RcPlus ? 0.5f : -0.5f), 0.5f, f == Field::Dose ? 200.0f : 600.0f);
      break;
    }
    case Act::RcSave:
      if (draftSaving) break;
      if (!draft.coffeeId) toast(TR("Bitte zuerst einen Kaffee wählen", "Please choose a coffee first", "Choisis d’abord un café", "Elige primero un café", "Scegli prima un caffè"));
      else if (brewdb::createRecipe(draft)) draftSaving = true;
      else brewdbBusy();
      break;
    case Act::BdImport:
      if (z.arg) brewdb::stopImport();
      else if (confirmTap(z.act, z.arg) && !brewdb::startImport()) toast(TR("Keine Bezüge auf der SD-Karte", "No shots on the SD card", "Aucune extraction sur la carte SD", "Sin extracciones en la tarjeta SD", "Nessuna erogazione sulla scheda SD"));
      break;

    // --- Gelerntes ---
    case Act::GrinderRename:
      if (z.arg < snap.grinderCount) {
        openKeyboard(KbPurpose::GrinderName, z.arg, TR("Mühle umbenennen", "Rename grinder", "Renommer le moulin", "Renombrar molino", "Rinomina macinino"), TR("Name der Mühle", "grinder name", "nom du moulin", "nombre del molino", "nome del macinino"),
                     snap.grinderNames[z.arg], GrinderProfile::kNameLen - 1, false);
      }
      break;
    case Act::GrinderDelete:
      if (confirmTap(z.act, z.arg)) toast(app().cmdDeleteGrinder(z.arg) ? TR("Mühle gelöscht", "Grinder deleted", "Moulin supprimé", "Molino borrado", "Macinino eliminato") : TR("Löschen fehlgeschlagen", "Deleting failed", "Échec de la suppression", "Error al borrar", "Eliminazione non riuscita"));
      break;
    case Act::NoiseDelete:
      if (confirmTap(z.act, z.arg)) {
        toast(app().cmdDeleteNoise(z.arg) ? TR("Störgeräusch gelöscht", "Noise deleted", "Bruit supprimé", "Ruido borrado", "Rumore eliminato") : TR("Löschen fehlgeschlagen", "Deleting failed", "Échec de la suppression", "Error al borrar", "Eliminazione non riuscita"));
      }
      break;
    case Act::NoiseClear:
      if (confirmTap(z.act, z.arg)) {
        app().cmdClearNoise();
        toast(TR("Störgeräusche gelöscht", "Noises deleted", "Bruits supprimés", "Ruidos borrados", "Rumori eliminati"));
      }
      break;

    // --- Konto, WLAN, Diagnose ---
    case Act::AccountEdit:
      openKeyboard(KbPurpose::CloudUser, 0, TR("La-Marzocco-Konto: E-Mail", "La Marzocco account: email", "Compte La Marzocco : e-mail", "Cuenta La Marzocco: correo", "Account La Marzocco: e-mail"),
                   TR("E-Mail der La-Marzocco-App – leer lassen = Konto entfernen", "email of the La Marzocco app – leave empty = remove account", "e-mail de l’app La Marzocco – laisser vide = supprimer le compte", "correo de la app La Marzocco – vacío = eliminar cuenta", "e-mail dell’app La Marzocco – vuoto = rimuovi account"), machine::config().cloudUser,
                   machine::kCloudLen - 1, false);
      break;
    case Act::WifiOpen:
      screen = Screen::Wifi;
      net::startScan();
      break;
    case Act::WifiScan: net::startScan(); break;
    case Act::WifiPick:
      if (z.arg < (int)wifiList.size()) {
        const String& ssid = wifiList[z.arg].ssid;
        if (std::find(wifiKnown.begin(), wifiKnown.end(), ssid) != wifiKnown.end()) {  // Passwort ist gespeichert
          if (net::connected() && net::networkName() == ssid) break;
          if (confirmTap(z.act, z.arg) && net::preferNetwork(ssid)) restartForWifi(ssid);
          break;
        }
        kbPendingSsid = wifiList[z.arg].ssid;
        openKeyboard(KbPurpose::WifiPass, 0, TR("Passwort für „", "Password for “", "Mot de passe pour « ", "Contraseña para “", "Password per “") + kbPendingSsid + "“",
                     wifiList[z.arg].open ? TR("offenes WLAN – leer lassen", "open Wi-Fi – leave empty", "Wi-Fi ouvert – laisser vide", "Wi-Fi abierta – dejar vacío", "Wi-Fi aperto – lascia vuoto") : TR("WLAN-Passwort", "Wi-Fi password", "Mot de passe Wi-Fi", "Contraseña Wi-Fi", "Password Wi-Fi"), "", 63, true);
      }
      break;
    case Act::WifiForget:
      if (z.arg < (int)wifiList.size() && confirmTap(z.act, z.arg)) {
        net::forgetNetwork(wifiList[z.arg].ssid);
        toast(TR("WLAN vergessen", "Wi-Fi forgotten", "Wi-Fi oublié", "Wi-Fi olvidada", "Wi-Fi dimenticato"));
      }
      break;
    case Act::WifiOther:
      openKeyboard(KbPurpose::WifiSsid, 0, TR("Anderes WLAN", "Other Wi-Fi", "Autre Wi-Fi", "Otra Wi-Fi", "Altro Wi-Fi"), TR("Name (SSID) des WLANs", "Wi-Fi name (SSID)", "nom du Wi-Fi (SSID)", "nombre de la Wi-Fi (SSID)", "nome del Wi-Fi (SSID)"), "", 32, false);
      break;
    case Act::WifiAp:
      if (confirmTap(z.act, 0)) saveWifiAndRestart("", "");
      break;
    case Act::DiagOpen: openText(TextSrc::Diag, 0); break;
    case Act::SdCheck:
      toast(shotlog::check() ? TR("SD-Karte bereit", "SD card ready", "Carte SD prête", "Tarjeta SD lista", "Scheda SD pronta") : TR("Keine SD-Karte gefunden (FAT32?)", "No SD card found (FAT32?)", "Aucune carte SD trouvée (FAT32 ?)", "No se encontró tarjeta SD (¿FAT32?)", "Nessuna scheda SD trovata (FAT32?)"));
      break;
    case Act::SdShots:
      if (shotlog::check()) openShotList(screen);
      else toast(TR("Keine SD-Karte gefunden (FAT32?)", "No SD card found (FAT32?)", "Aucune carte SD trouvée (FAT32 ?)", "No se encontró tarjeta SD (¿FAT32?)", "Nessuna scheda SD trovata (FAT32?)"));
      break;
    case Act::SdShotOpen: openShot(z.arg); break;
    case Act::SdNewer: openShot(sdSel - 1); break;
    case Act::SdOlder:
      if (sdSel + 1 >= static_cast<int>(sdList.size())) sdLoadMore();
      openShot(sdSel + 1);
      break;
    case Act::PowerOff:
      if (confirmTap(z.act, z.arg)) powerOff();
      break;
    case Act::SdDelete:
      if (sdSel < 0 || sdSel >= static_cast<int>(sdList.size()) || !confirmTap(z.act, z.arg)) break;
      if (app().cmdDeleteShot(sdList[sdSel].curve)) {
        sdList.erase(sdList.begin() + sdSel);
        sdTotal = shotlog::count();
        screen = Screen::ShotList;
        toast(TR("Bezug gelöscht", "Shot deleted", "Extraction supprimée", "Extracción borrada", "Erogazione eliminata"));
      } else {
        toast(TR("Löschen gerade nicht möglich", "Cannot delete right now", "Suppression impossible pour l’instant", "No se puede borrar ahora", "Eliminazione non possibile ora"));
      }
      break;
    case Act::SdSave:
      if (sdSel < 0 || sdSel >= static_cast<int>(sdList.size()) || !confirmTap(z.act, z.arg)) break;
      if (brewdb::saveShot(sdList[sdSel].stamp)) toast(TR("Übernehme ins Brühprofil …", "Saving to the brew profile …", "Enregistrement dans le profil …", "Guardando en el perfil …", "Salvataggio nel profilo …"));
      else brewdbBusy();
      break;
    case Act::SdReload:
      sdReload();
      toast(TR("Neu geladen", "Reloaded", "Rechargé", "Recargado", "Ricaricato"));
      break;
    case Act::TextReload:
      loadText();
      toast(TR("Neu geladen", "Reloaded", "Rechargé", "Recargado", "Ricaricato"));
      break;

    // --- Tastatur ---
    case Act::Key: kbType(z.arg); break;
    case Act::KbShift: kb.shift = (kb.shift + 1) % 3; break;
    case Act::KbSymbols: kb.symbols = !kb.symbols; break;
    case Act::KbBackspace: kbBackspace(); break;
    case Act::KbShowPw: kb.reveal = !kb.reveal; break;
    case Act::KbOk: kbSubmit(); break;
    case Act::KbCancel: screen = kb.back; break;
    case Act::None: break;
  }
}

/// Fläche unter dem aufgesetzten Finger (zuletzt gezeichnete gewinnt), sonst nullptr.
const Zone* zoneAt(int x, int y) {
  for (size_t i = zoneCount; i-- > 0;) {
    const Zone& z = zones[i];
    if (x >= z.x && x < z.x + z.w && y >= z.y && y < z.y + z.h) return &z;
  }
  return nullptr;
}

/// Rahmen um die berührte Fläche, solange der Finger liegt und nicht wischt.
/// direct: sofort aufs Display (ein Bild braucht einige hundert ms), sonst in den Sprite.
void highlightPress(bool direct) {
  if (gestureMoved || !M5.Touch.getDetail().isPressed()) return;
  const Zone* z = zoneAt(gestureX, gestureY);
  if (!z || z->act == Act::None) return;
  constexpr int t = 4;
  for (int i = 0; i < t; ++i) {
    if (direct) M5.Display.drawRoundRect(z->x + i, z->y + i, z->w - 2 * i, z->h - 2 * i, 14, C.accent);
    else canvas.drawRoundRect(z->x + i, z->y + i, z->w - 2 * i, z->h - 2 * i, 14, C.accent);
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
    if (!swallowTouch && down) highlightPress(true);
  }
  if (swallowTouch) {
    if (!down) swallowTouch = false;
    return;
  }
  // Menü-Liste bzw. Textansicht mit dem Finger verschieben
  if (screen == Screen::Menu && ev.dragDy != 0 && ev.dragX >= paneX && ev.dragY >= paneTop &&
      ev.dragY < paneBottom) {
    menuScroll -= ev.dragDy;
    lastDrawMs = 0;
    return;
  }
  if (screen == Screen::TextView && ev.dragDy != 0 && ev.dragY >= tvTop && ev.dragY < tvBottom) {
    tvScroll -= ev.dragDy;
    lastDrawMs = 0;
    return;
  }
  if (screen == Screen::ShotList && ev.dragDy != 0 && ev.dragY >= sdTop && ev.dragY < sdBottom) {
    sdScroll -= ev.dragDy;
    lastDrawMs = 0;
    return;
  }
  if (screen == Screen::Pick && ev.dragDy != 0 && ev.dragY >= pickTop && ev.dragY < pickBottom) {
    pickScroll -= ev.dragDy;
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
  recorder::begin(onShotFinished);
}

void loop() {
  handleTouch();
  recorder::sample(snap, snapMs);  // Brühkurve unabhängig von der Bildrate aufzeichnen

  const uint32_t now = millis();
  const uint32_t interval = power() == Power::Awake ? kDrawIntervalMs : cfg::kDisplayDimIntervalMs;
  if (lastDrawMs && now - lastDrawMs < interval) return;
  lastDrawMs = now;

  app().snapshot(snap);
  snapMs = millis();
  updatePendingToggles();
  recorder::finish(snap);
  if (!snap.timerRunning) {  // Einhängen dauert einen Moment, nicht während des Bezugs
    switch (shotlog::poll()) {
      case shotlog::CardEvent::Inserted:
        if (screen == Screen::ShotList) sdReload();
        toast(TR("SD-Karte erkannt", "SD card detected", "Carte SD détectée", "Tarjeta SD detectada", "Scheda SD rilevata"));
        break;
      case shotlog::CardEvent::Removed:
        sdList.clear();
        sdTotal = 0;
        toast(TR("SD-Karte entfernt", "SD card removed", "Carte SD retirée", "Tarjeta SD retirada", "Scheda SD rimossa"));
        break;
      case shotlog::CardEvent::Unreadable:
        toast(TR("SD-Karte nicht lesbar (FAT32?)", "SD card not readable (FAT32?)", "Carte SD illisible (FAT32 ?)", "Tarjeta SD ilegible (¿FAT32?)", "Scheda SD non leggibile (FAT32?)"));
        break;
      case shotlog::CardEvent::None: break;
    }
  }
  if (sdMessage) {
    toast(sdMessage);
    sdMessage = nullptr;
  }
  {
    // Hinweise der Waage (nicht tariert, Siebträger gespeichert …)
    static uint32_t lastNotice = scale::noticeSeq();
    const uint32_t n = scale::noticeSeq();
    if (n != lastNotice) {
      lastNotice = n;
      toast(scale::notice());
    }
  }
  {
    // Rückmeldungen von brewdb
    static uint32_t lastSeq = 0;
    uint32_t n;
    const String r = brewdb::result(n);
    if (n != lastSeq) {
      lastSeq = n;
      toast(r);
    }
  }
  {
    // Rückmeldungen der Maschine (Rückspülen, Token, Befehle) kurz einblenden
    static String lastMachineResult;
    static bool first = true;
    const String r = snap.machineEnabled ? machine::lastResult() : String();
    if (r != lastMachineResult) {
      if (!first && r.length() && !r.endsWith("…")) toast(r);
      lastMachineResult = r;
    }
    first = false;
  }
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
    case Screen::Main:
      // Auf brewdb geändert? Höchstens einmal pro Minute und nie, solange etwas läuft
      if (power() == Power::Awake && !snap.timerRunning && !snap.pumpRunning && !snap.grinderOn) brewdb::refresh();
      drawMain();
      break;
    case Screen::TeachSelect: drawTeachSelect(); break;
    case Screen::Teach:       drawTeach(); break;
    case Screen::Menu:        drawMenu(); break;
    case Screen::ResetMenu:   drawResetMenu(); break;
    case Screen::Keyboard:    drawKeyboard(); break;
    case Screen::Wifi:        drawWifi(); break;
    case Screen::TextView:    drawTextView(); break;
    case Screen::ShotList:    drawShotList(); break;
    case Screen::ShotDetail:  drawShotDetail(); break;
    case Screen::Pick:        drawPick(); break;
    case Screen::Recipe:      drawRecipe(); break;
  }
  if (screen == Screen::Pick || screen == Screen::Recipe ||
      (screen == Screen::Keyboard && (kb.purpose == KbPurpose::CoffeeSearch || kb.purpose == KbPurpose::Grind || kb.purpose == KbPurpose::GrindTime || kb.purpose == KbPurpose::RecipeField))) {
    brewdb::keepWarm();
  }
  drawToast();
  highlightPress(false);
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
  // Ein Bild dauert ~330 ms. Währenddessen stauen sich die WLAN-Pakete des Uploads im
  // ESP-Hosted-Treiber, bis ihm der Speicher ausgeht (Absturz) -> selten zeichnen.
  static int lastPercent = -2;
  static uint32_t lastMs = 0;
  if (percent == lastPercent && percent >= 0 && percent < 100) return;
  const bool edge = percent <= 0 || percent >= 100 || lastPercent < 0;
  if (!edge && millis() - lastMs < 1500) return;
  lastPercent = percent;
  lastMs = millis();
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
    text(TR("Bitte nicht ausschalten", "Please do not switch off", "Ne pas éteindre", "No apagar", "Non spegnere"), scrW / 2, top + 250, fText, C.muted, textdatum_t::middle_center);
  }
  pushFrame();
}

}  // namespace ui

#endif  // COFFEE_TAB5
