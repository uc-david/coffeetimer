// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file ui_model.cpp
 * @brief Gemeinsame Logik der Display-Oberflächen: Energiesparen und Einstellungsmenü.
 */
#include "ui_model.h"

#include <M5Unified.h>

#include <algorithm>

#include "machine.h"
#include "scale.h"
#include "settings.h"
#include "ui.h"
#include "vibration.h"

namespace uimodel {

StatusSnapshot snap;  // groß -> statisch statt auf dem Stack

// ---------------------------------------------------------------------------
// Energiesparen: Display nach einer Weile ohne Aktivität dimmen, dann aus.
// Mikrofon, Erkennung, WLAN und Bluetooth laufen unverändert weiter.
// ---------------------------------------------------------------------------
namespace {

Power powerState = Power::Awake;
uint8_t offMin = cfg::kScreenOffMinDefault;  ///< 0 = nie dimmen
uint32_t lastActivityMs = 0;
float lastWakeWeight = NAN;

/// Auswahlstufen für "Display dimmen" (Minuten, 0 = nie).
constexpr uint8_t kScreenOffSteps[] = {0, 1, 2, 5, 10, 30};

void setPower(Power p) {
  if (p == powerState) return;
#ifndef COFFEE_TAB5
  if (powerState == Power::Off) M5.Display.wakeup();
#endif
  switch (p) {
    case Power::Awake: M5.Display.setBrightness(cfg::kBrightnessAwake); break;
    case Power::Dim:   M5.Display.setBrightness(cfg::kBrightnessDim); break;
    case Power::Off:
      M5.Display.setBrightness(0);
#ifndef COFFEE_TAB5
      M5.Display.sleep();  // Panel in den Schlafmodus, Hintergrundbeleuchtung aus
#endif
      // Tab5: nur die Beleuchtung aus. Beim ST7123 sitzen Display und Touch in
      // einem Chip – im Schlafmodus reagiert der Touch nicht mehr (kein Aufwecken).
      break;
  }
  powerState = p;
}

}  // namespace

Power power() { return powerState; }

void beginPower() {
  offMin = settings::loadScreenOffMin();
  lastActivityMs = millis();
  M5.Display.setBrightness(cfg::kBrightnessAwake);
}

void wake() {
  lastActivityMs = millis();
  setPower(Power::Awake);
}

void updatePower() {
  const uint32_t now = millis();
  bool active = snap.pumpRunning || snap.timerRunning || snap.grinderOn || snap.teachPhase != TeachPhase::Idle;
  if (!isnan(snap.scaleWeight)) {
    if (isnan(lastWakeWeight) || fabsf(snap.scaleWeight - lastWakeWeight) >= cfg::kWakeWeightG) {
      if (!isnan(lastWakeWeight)) active = true;
      lastWakeWeight = snap.scaleWeight;
    }
  }
  if (active || offMin == 0) {
    wake();
    return;
  }
  const uint32_t idle = now - lastActivityMs;
  const uint32_t dimAfter = offMin * 60000UL;
  if (idle >= dimAfter + cfg::kScreenDimToOffMs) {
    setPower(Power::Off);
  } else if (idle >= dimAfter) {
    setPower(Power::Dim);
  }
}

// ---------------------------------------------------------------------------
// Formatierung
// ---------------------------------------------------------------------------

String formatSeconds(uint32_t ms) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%lu.%lu", (unsigned long)(ms / 1000), (unsigned long)((ms % 1000) / 100));
  return buf;
}

String formatTemp(float t) {
  if (isnan(t)) return "–";
  char buf[12];
  snprintf(buf, sizeof(buf), "%.1f", t);
  return buf;
}

// ---------------------------------------------------------------------------
// Einstellungsmenü
// ---------------------------------------------------------------------------
namespace {

uint8_t noiseSel = 0;         ///< gewähltes Störgeräusch (zum Löschen)
uint8_t grinderSel = 0;       ///< gewählte Mühle (zum Löschen)
uint8_t scaleSel = 0;         ///< gewählte Waage aus der Suche (zum Koppeln)
uint8_t machineSel = 0;       ///< gewählte Maschine aus der Suche (zum Koppeln)
SetItem confirmItem = SetItem::Profile;
uint32_t confirmUntil = 0;    ///< Ausführen erst nach zweitem Tippen bis zu diesem Zeitpunkt

/// Stufen der Mikrofon-Verstärkung (feiner im unteren Bereich).
constexpr uint8_t kGainSteps[] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64};
/// Stufen für die Smart-Standby-Zeit der Maschine (Minuten).
constexpr uint16_t kStandbySteps[] = {5, 10, 15, 20, 30, 45, 60, 90, 120, 180, 240};

int steamLevel(float t) { return t < 128.0f ? 1 : t <= 130.0f ? 2 : 3; }

void runAction(SetItem it) {
  switch (it) {
    case SetItem::Noise:        app().cmdDeleteNoise(noiseSel); noiseSel = 0; break;
    case SetItem::Grinder:      app().cmdDeleteGrinder(grinderSel); grinderSel = 0; break;
    case SetItem::ClearHistory: app().cmdClearHistory(); break;
    case SetItem::ResetProfile: app().cmdDeleteSlot(snap.activeSlot); break;
    case SetItem::ScalePortafilter: scale::learnPortafilter(); break;
    case SetItem::ScaleSearch:  scale::startSearch(); scaleSel = 0; break;
    case SetItem::ScaleChoose: {
      const std::vector<scale::Found> list = scale::found();
      if (scaleSel < list.size()) scale::bind(list[scaleSel].addr, list[scaleSel].name);
      break;
    }
    case SetItem::ScaleBound:
      // gekoppelt: Kopplung lösen, sonst die gerade verbundene Waage merken
      if (scale::config().boundAddr[0]) scale::unbind();
      else if (scale::connected()) scale::bind(scale::deviceAddress().c_str(), scale::deviceName().c_str());
      break;
    case SetItem::MachineToken:
      // Mit Konto aus der Cloud, sonst von der Maschine (Pairing-Modus)
      if (machine::config().cloudUser[0] && machine::config().cloudPass[0]) machine::fetchCloudToken();
      else machine::readToken();
      break;
    case SetItem::MachineSearch: machine::startSearch(); machineSel = 0; break;
    case SetItem::MachineChoose: {
      const std::vector<machine::Found> list = machine::found();
      if (machineSel < list.size()) machine::bind(list[machineSel].addr, list[machineSel].name);
      break;
    }
    case SetItem::MachineBound: machine::unbind(); break;
    case SetItem::MachineBackflush: machine::startBackflush(); break;
    default: break;
  }
}

}  // namespace

SetGroup itemGroup(SetItem it) {
  switch (it) {
    case SetItem::Profile: case SetItem::Source: case SetItem::VibThreshold: case SetItem::Level:
    case SetItem::OnDelay: case SetItem::OffDelay: case SetItem::MinShot: case SetItem::MicGain:
      return SetGroup::Detection;
    case SetItem::Scale: case SetItem::ScaleAutoTare: case SetItem::ScaleTimer: case SetItem::ScaleGrindTare:
    case SetItem::ScalePortafilter: case SetItem::ScaleSearch: case SetItem::ScaleChoose: case SetItem::ScaleBound:
      return SetGroup::Scale;
    case SetItem::Machine: case SetItem::MachineShot: case SetItem::MachinePower: case SetItem::MachineSteam:
    case SetItem::MachineCoffee: case SetItem::MachineSteamLevel: case SetItem::MachineStandby:
    case SetItem::MachineStandbyMin: case SetItem::MachineStandbyAfterBrew: case SetItem::MachineBackflush:
    case SetItem::MachineToken:
    case SetItem::MachineSearch: case SetItem::MachineChoose: case SetItem::MachineBound:
      return SetGroup::Machine;
    case SetItem::Grinder: case SetItem::Noise: case SetItem::ResetProfile:
      return SetGroup::Learned;
    case SetItem::ScreenOff: case SetItem::ClearHistory:
      return SetGroup::Device;
  }
  return SetGroup::Device;
}

const char* groupLabel(SetGroup g) {
  switch (g) {
    case SetGroup::Detection: return "Erkennung";
    case SetGroup::Scale:     return "Waage";
    case SetGroup::Machine:   return "Maschine";
    case SetGroup::Learned:   return "Gelernt";
    case SetGroup::Device:    return "Gerät";
    case SetGroup::All:       return "Alle";
  }
  return "";
}

int buildItems(SetItem* out, SetGroup group) {
  SetItem all[kMaxSetItems];
  int n = 0;
  all[n++] = SetItem::Profile;
  if (snap.vibAvailable) {
    all[n++] = SetItem::Source;
    if (snap.vibMode != 0) all[n++] = SetItem::VibThreshold;
  }
  all[n++] = SetItem::Level;
  all[n++] = SetItem::OnDelay;
  all[n++] = SetItem::OffDelay;
  all[n++] = SetItem::MinShot;
  all[n++] = SetItem::MicGain;
  all[n++] = SetItem::Scale;
  if (snap.scaleEnabled) {
    all[n++] = SetItem::ScaleAutoTare;
    all[n++] = SetItem::ScaleTimer;
    all[n++] = SetItem::ScaleGrindTare;
    all[n++] = SetItem::ScalePortafilter;
    all[n++] = SetItem::ScaleSearch;
    if (!scale::found().empty()) all[n++] = SetItem::ScaleChoose;
    all[n++] = SetItem::ScaleBound;
  }
  all[n++] = SetItem::Machine;
  if (snap.machineEnabled) {
    if (snap.machineConnected) {
      all[n++] = SetItem::MachinePower;
      all[n++] = SetItem::MachineSteam;
      all[n++] = SetItem::MachineCoffee;
      all[n++] = SetItem::MachineSteamLevel;
      if (snap.machine.standbyEnabled >= 0) {  // erst bekannt, wenn die Maschine es gemeldet hat
        all[n++] = SetItem::MachineStandby;
        all[n++] = SetItem::MachineStandbyMin;
        all[n++] = SetItem::MachineStandbyAfterBrew;
      }
    }
    all[n++] = SetItem::MachineShot;
    all[n++] = SetItem::MachineBackflush;
    all[n++] = SetItem::MachineToken;
    all[n++] = SetItem::MachineSearch;
    if (!machine::found().empty()) all[n++] = SetItem::MachineChoose;
    all[n++] = SetItem::MachineBound;
  }
  if (snap.grinderCount > 0) all[n++] = SetItem::Grinder;
  if (snap.noiseCount > 0) all[n++] = SetItem::Noise;
  all[n++] = SetItem::ScreenOff;
  all[n++] = SetItem::ClearHistory;
  all[n++] = SetItem::ResetProfile;

  if (noiseSel >= snap.noiseCount) noiseSel = 0;
  if (grinderSel >= snap.grinderCount) grinderSel = 0;

  int m = 0;
  for (int i = 0; i < n; ++i) {
    if (group == SetGroup::All || itemGroup(all[i]) == group) out[m++] = all[i];
  }
  return m;
}

const char* itemLabel(SetItem it) {
  switch (it) {
    case SetItem::Profile:      return "Profil";
    case SetItem::Source:       return "Erkennung";
    case SetItem::VibThreshold: return "Vibr.-Schwelle";
    case SetItem::Level:        return "Pegel-Schwelle";
    case SetItem::OnDelay:      return "Einschaltverz.";
    case SetItem::OffDelay:     return "Ausschaltverz.";
    case SetItem::MinShot:      return "Mindestdauer";
    case SetItem::MicGain:      return "Mikrofon";
    case SetItem::Scale:        return "Waage";
    case SetItem::ScaleAutoTare:return "Auto-Tara";
    case SetItem::ScaleTimer:   return "Waagen-Timer";
    case SetItem::ScaleGrindTare: return "Mühlen-Tara";
    case SetItem::ScalePortafilter: return "Siebträger";
    case SetItem::ScaleSearch:  return "Waage suchen";
    case SetItem::ScaleChoose:  return "Waage wählen";
    case SetItem::ScaleBound:   return "Gekoppelt";
    case SetItem::Machine:      return "Maschine";
    case SetItem::MachineShot:  return "Bezug von Masch.";
    case SetItem::MachinePower: return "Maschine an";
    case SetItem::MachineSteam: return "Dampfkessel";
    case SetItem::MachineCoffee: return "Kaffee-Temp.";
    case SetItem::MachineSteamLevel: return "Dampfstufe";
    case SetItem::MachineStandby: return "Smart-Standby";
    case SetItem::MachineStandbyMin: return "Standby nach";
    case SetItem::MachineStandbyAfterBrew: return "Standby ab";
    case SetItem::MachineBackflush: return "Rückspülen";
    case SetItem::MachineToken: return "Token";
    case SetItem::MachineSearch: return "Masch. suchen";
    case SetItem::MachineChoose: return "Masch. wählen";
    case SetItem::MachineBound: return "Masch. gekoppelt";
    case SetItem::Grinder:      return "Mühle";
    case SetItem::Noise:        return "Störgeräusch";
    case SetItem::ScreenOff:    return "Display dimmen";
    case SetItem::ClearHistory: return "Historie";
    case SetItem::ResetProfile: return "Profil zurücks.";
  }
  return "";
}

const char* itemLabelLong(SetItem it) {
  switch (it) {
    case SetItem::Profile:      return "Profil";
    case SetItem::Source:       return "Erkennung über";
    case SetItem::VibThreshold: return "Vibrations-Schwelle";
    case SetItem::Level:        return "Pegel-Schwelle";
    case SetItem::OnDelay:      return "Einschaltverzögerung";
    case SetItem::OffDelay:     return "Ausschaltverzögerung";
    case SetItem::MinShot:      return "Mindestdauer eines Bezugs";
    case SetItem::MicGain:      return "Mikrofon-Verstärkung";
    case SetItem::Scale:        return "Bluetooth-Waage";
    case SetItem::ScaleAutoTare:return "Automatisch tarieren";
    case SetItem::ScaleTimer:   return "Timer der Waage mitlaufen lassen";
    case SetItem::ScaleGrindTare: return "Mühlen-Tara";
    case SetItem::ScalePortafilter: return "Gewicht Siebträger";
    case SetItem::ScaleSearch:  return "Waagen suchen";
    case SetItem::ScaleChoose:  return "Gefundene Waage";
    case SetItem::ScaleBound:   return "Gekoppelte Waage";
    case SetItem::Machine:      return "La-Marzocco-Maschine";
    case SetItem::MachineShot:  return "Timer folgt der Maschine";
    case SetItem::MachinePower: return "Maschine eingeschaltet";
    case SetItem::MachineSteam: return "Dampfkessel";
    case SetItem::MachineCoffee: return "Kaffee-Temperatur";
    case SetItem::MachineSteamLevel: return "Dampfstufe";
    case SetItem::MachineStandby: return "Smart-Standby";
    case SetItem::MachineStandbyMin: return "Standby-Zeit";
    case SetItem::MachineStandbyAfterBrew: return "Standby-Zeit zählt ab";
    case SetItem::MachineBackflush: return "Rückspülen (Reinigung)";
    case SetItem::MachineToken: return "Bluetooth-Token";
    case SetItem::MachineSearch: return "Maschinen suchen";
    case SetItem::MachineChoose: return "Gefundene Maschine";
    case SetItem::MachineBound: return "Gekoppelte Maschine";
    case SetItem::Grinder:      return "Mühle";
    case SetItem::Noise:        return "Störgeräusch";
    case SetItem::ScreenOff:    return "Display dimmen";
    case SetItem::ClearHistory: return "Letzte Bezüge";
    case SetItem::ResetProfile: return "Profil zurücksetzen";
  }
  return "";
}

const char* itemHint(SetItem it) {
  switch (it) {
    case SetItem::Profile:      return "Speicherplatz für Maschine bzw. Ort";
    case SetItem::Source:       return "Mikrofon, Beschleunigungssensor oder beides";
    case SetItem::VibThreshold: return "so viel lauter als der Ruhepegel = Pumpe";
    case SetItem::Level:        return "niedriger = empfindlicher";
    case SetItem::OnDelay:      return "so lange muss die Pumpe hörbar sein";
    case SetItem::OffDelay:     return "überbrückt kurze Pausen (Pre-Infusion)";
    case SetItem::MinShot:      return "kürzere Läufe zählen nicht als Bezug";
    case SetItem::MicGain:      return "bei Übersteuerung verringern";
    case SetItem::Scale:        return "Felicita, Acaia, Bookoo, Decent";
    case SetItem::ScaleAutoTare:return "beim Bezugsstart auf 0 setzen";
    case SetItem::ScaleTimer:   return "Start, Stopp und Reset an die Waage senden";
    case SetItem::ScaleGrindTare: return "beim Mahlen das Kaffeemehl wiegen";
    case SetItem::ScalePortafilter: return "leer auflegen, dann WIEGEN";
    case SetItem::ScaleSearch:  return "Waage einschalten, dann suchen";
    case SetItem::ScaleChoose:  return "mit -/+ wählen, dann koppeln";
    case SetItem::ScaleBound:   return "nur mit dieser Waage verbinden (MERKEN: die verbundene)";
    case SetItem::Machine:      return "Status, Bezüge und Steuerung über Bluetooth";
    case SetItem::MachineShot:  return "statt Mikrofon bzw. Vibration";
    case SetItem::MachinePower: return "aus = Standby";
    case SetItem::MachineSteam: return "Dampfkessel heizen";
    case SetItem::MachineCoffee: return "in 0,5-°C-Schritten";
    case SetItem::MachineSteamLevel: return "1 = 126 °C, 2 = 128 °C, 3 = 131 °C";
    case SetItem::MachineStandby: return "Maschine geht von selbst in den Standby";
    case SetItem::MachineStandbyMin: return "Minuten bis zum Standby";
    case SetItem::MachineStandbyAfterBrew: return "an = ab letztem Bezug, aus = ab Einschalten";
    case SetItem::MachineBackflush: return "über die Cloud starten, dann Blindsieb mit Reiniger und Hebel";
    case SetItem::MachineToken: return "mit Cloud-Konto (Webseite) oder Pairing-Modus";
    case SetItem::MachineSearch: return "Maschine einschalten, dann suchen";
    case SetItem::MachineChoose: return "mit -/+ wählen, dann koppeln";
    case SetItem::MachineBound: return "nur mit dieser Maschine verbinden";
    case SetItem::Grinder:      return "mit -/+ wählen, dann löschen";
    case SetItem::Noise:        return "mit -/+ wählen, dann löschen";
    case SetItem::ScreenOff:    return "ohne Bedienung abdunkeln, danach aus";
    case SetItem::ClearHistory: return "Liste der Bezüge leeren";
    case SetItem::ResetProfile: return "gelernte Pumpe dieses Profils löschen";
  }
  return "";
}

String itemValue(SetItem it) {
  const DetectorSettings& st = snap.settings;
  char buf[40];
  switch (it) {
    case SetItem::Profile:
      snprintf(buf, sizeof(buf), "%u: %.14s", snap.activeSlot + 1, snap.profileName);
      break;
    case SetItem::Source:
      snprintf(buf, sizeof(buf), "%s", vibration::modeName(static_cast<vibration::Mode>(snap.vibMode)));
      break;
    case SetItem::VibThreshold: snprintf(buf, sizeof(buf), "+%.0f dB", snap.vibThresholdDb); break;
    case SetItem::Level:       snprintf(buf, sizeof(buf), "%.0f %%", st.levelThreshold * 100.0f); break;
    case SetItem::OnDelay:     snprintf(buf, sizeof(buf), "%u ms", st.onDelayMs); break;
    case SetItem::OffDelay:    snprintf(buf, sizeof(buf), "%.1f s", st.offDelayMs / 1000.0f); break;
    case SetItem::MinShot:     snprintf(buf, sizeof(buf), "%.0f s", st.minShotSeconds); break;
    case SetItem::MicGain:     snprintf(buf, sizeof(buf), "%ux", snap.micGain); break;
    case SetItem::Scale:
      snprintf(buf, sizeof(buf), "%s", snap.scaleEnabled ? snap.scaleState : "aus");
      break;
    case SetItem::ScaleAutoTare: snprintf(buf, sizeof(buf), scale::config().autoTare ? "an" : "aus"); break;
    case SetItem::ScaleTimer:    snprintf(buf, sizeof(buf), scale::config().syncTimer ? "an" : "aus"); break;
    case SetItem::ScaleGrindTare: snprintf(buf, sizeof(buf), scale::config().grindTare ? "an" : "aus"); break;
    case SetItem::ScalePortafilter: snprintf(buf, sizeof(buf), "%.1f g", scale::config().portafilterG); break;
    case SetItem::ScaleSearch: {
      const size_t n = scale::found().size();
      if (scale::searching()) {
        snprintf(buf, sizeof(buf), "sucht …");
      } else {
        snprintf(buf, sizeof(buf), "%u gefunden", (unsigned)n);
      }
      break;
    }
    case SetItem::ScaleChoose: {
      const std::vector<scale::Found> list = scale::found();
      if (scaleSel >= list.size()) scaleSel = 0;
      if (list.empty()) {
        snprintf(buf, sizeof(buf), "-");
      } else {
        snprintf(buf, sizeof(buf), "%.14s (%u/%u)", list[scaleSel].name, scaleSel + 1, (unsigned)list.size());
      }
      break;
    }
    case SetItem::ScaleBound: {
      const scale::Config c = scale::config();
      snprintf(buf, sizeof(buf), "%.18s", c.boundAddr[0] ? (c.boundName[0] ? c.boundName : c.boundAddr) : "keine");
      break;
    }
    case SetItem::Machine:
      snprintf(buf, sizeof(buf), "%s", snap.machineEnabled ? machine::stateText() : "aus");
      break;
    case SetItem::MachineShot: snprintf(buf, sizeof(buf), machine::config().shotSource ? "an" : "aus"); break;
    case SetItem::MachinePower:
      snprintf(buf, sizeof(buf), "%s", machine::modeText(snap.machine.mode));
      break;
    case SetItem::MachineSteam:
      snprintf(buf, sizeof(buf), "%s", snap.machine.steamEnabled < 0 ? "–" : snap.machine.steamEnabled ? "an" : "aus");
      break;
    case SetItem::MachineCoffee:
      snprintf(buf, sizeof(buf), "%s °C", formatTemp(snap.machine.coffeeTarget).c_str());
      break;
    case SetItem::MachineSteamLevel: {
      const float t = snap.machine.steamTarget;
      if (isnan(t)) {
        snprintf(buf, sizeof(buf), "–");
      } else {
        snprintf(buf, sizeof(buf), "%d (%.0f °C)", steamLevel(t), t);
      }
      break;
    }
    case SetItem::MachineStandby:
      snprintf(buf, sizeof(buf), "%s", snap.machine.standbyEnabled < 0 ? "–" : snap.machine.standbyEnabled ? "an" : "aus");
      break;
    case SetItem::MachineStandbyMin: snprintf(buf, sizeof(buf), "%u min", snap.machine.standbyMinutes); break;
    case SetItem::MachineStandbyAfterBrew:
      snprintf(buf, sizeof(buf), "%s", snap.machine.standbyAfterBrew ? "letztem Bezug" : "Einschalten");
      break;
    case SetItem::MachineBackflush:
      snprintf(buf, sizeof(buf), "%s", machine::startingBackflush()           ? "startet …"
                                       : snap.machine.backflush && snap.machine.brewing ? "läuft"
                                       : !machine::config().cloudUser[0]      ? "Konto fehlt"
                                                                              : "");
      break;
    case SetItem::MachineToken:
      snprintf(buf, sizeof(buf), "%s", machine::readingToken()         ? "liest …"
                                       : machine::fetchingCloudToken() ? "Cloud …"
                                       : machine::config().token[0]    ? "gespeichert"
                                                                       : "fehlt");
      break;
    case SetItem::MachineSearch:
      if (machine::searching()) {
        snprintf(buf, sizeof(buf), "sucht …");
      } else {
        snprintf(buf, sizeof(buf), "%u gefunden", (unsigned)machine::found().size());
      }
      break;
    case SetItem::MachineChoose: {
      const std::vector<machine::Found> list = machine::found();
      if (machineSel >= list.size()) machineSel = 0;
      if (list.empty()) {
        snprintf(buf, sizeof(buf), "-");
      } else {
        snprintf(buf, sizeof(buf), "%.14s (%u/%u)", list[machineSel].name, machineSel + 1, (unsigned)list.size());
      }
      break;
    }
    case SetItem::MachineBound: {
      const machine::Config c = machine::config();
      snprintf(buf, sizeof(buf), "%.18s", c.boundAddr[0] ? (c.boundName[0] ? c.boundName : c.boundAddr) : "keine");
      break;
    }
    case SetItem::Grinder:
      snprintf(buf, sizeof(buf), "%.12s (%u/%u)", snap.grinderNames[grinderSel], grinderSel + 1,
               snap.grinderCount);
      break;
    case SetItem::Noise:       snprintf(buf, sizeof(buf), "%u von %u", noiseSel + 1, snap.noiseCount); break;
    case SetItem::ScreenOff:
      if (offMin) snprintf(buf, sizeof(buf), "nach %u min", offMin);
      else snprintf(buf, sizeof(buf), "nie");
      break;
    case SetItem::ClearHistory: snprintf(buf, sizeof(buf), "%u Einträge", (unsigned)snap.historyCount); break;
    case SetItem::ResetProfile: snprintf(buf, sizeof(buf), snap.profileDefault ? "Standard" : "gelernt"); break;
  }
  return buf;
}

bool hasValue(SetItem it) {
  return it != SetItem::ClearHistory && it != SetItem::ResetProfile && it != SetItem::ScaleSearch &&
         it != SetItem::ScaleBound && it != SetItem::MachineToken && it != SetItem::MachineSearch &&
         it != SetItem::MachineBound && it != SetItem::MachineBackflush;
}

bool isToggle(SetItem it) {
  return it == SetItem::Scale || it == SetItem::ScaleAutoTare || it == SetItem::ScaleTimer ||
         it == SetItem::ScaleGrindTare || it == SetItem::Machine || it == SetItem::MachineShot ||
         it == SetItem::MachinePower || it == SetItem::MachineSteam || it == SetItem::MachineStandby ||
         it == SetItem::MachineStandbyAfterBrew;
}

int toggleState(SetItem it) {
  switch (it) {
    case SetItem::Scale:          return snap.scaleEnabled;
    case SetItem::ScaleAutoTare:  return scale::config().autoTare;
    case SetItem::ScaleTimer:     return scale::config().syncTimer;
    case SetItem::ScaleGrindTare: return scale::config().grindTare;
    case SetItem::Machine:        return snap.machineEnabled;
    case SetItem::MachineShot:    return machine::config().shotSource;
    case SetItem::MachinePower:
      return snap.machine.mode == machine::Mode::Unknown ? -1 : snap.machine.mode == machine::Mode::On;
    case SetItem::MachineSteam:   return snap.machine.steamEnabled < 0 ? -1 : snap.machine.steamEnabled != 0;
    case SetItem::MachineStandby: return snap.machine.standbyEnabled < 0 ? -1 : snap.machine.standbyEnabled != 0;
    case SetItem::MachineStandbyAfterBrew:
      return snap.machine.standbyEnabled < 0 ? -1 : snap.machine.standbyAfterBrew;
    default:                      return -1;
  }
}

bool hasAction(SetItem it) {
  return it == SetItem::Noise || it == SetItem::Grinder || it == SetItem::ClearHistory ||
         it == SetItem::ResetProfile || it == SetItem::ScalePortafilter || it == SetItem::ScaleSearch ||
         it == SetItem::ScaleChoose ||
         (it == SetItem::ScaleBound && (scale::config().boundAddr[0] || scale::connected())) ||
         it == SetItem::MachineToken || it == SetItem::MachineSearch || it == SetItem::MachineChoose ||
         (it == SetItem::MachineBound && machine::config().boundAddr[0]) ||
         (it == SetItem::MachineBackflush && !machine::startingBackflush());
}

bool isHarmless(SetItem it) {
  // Kopplung lösen (ScaleBound) bewusst mit Rückfrage
  return it == SetItem::ScalePortafilter || it == SetItem::ScaleSearch || it == SetItem::ScaleChoose ||
         (it == SetItem::ScaleBound && !scale::config().boundAddr[0]) ||  // MERKEN
         it == SetItem::MachineToken || it == SetItem::MachineSearch || it == SetItem::MachineChoose;
}

const char* actionLabel(SetItem it) {
  switch (it) {
    case SetItem::ResetProfile:     return "RESET";
    case SetItem::ScalePortafilter: return "WIEGEN";
    case SetItem::ScaleSearch:
    case SetItem::MachineSearch:    return "SUCHEN";
    case SetItem::ScaleChoose:
    case SetItem::MachineChoose:    return "KOPPELN";
    case SetItem::ScaleBound:       return scale::config().boundAddr[0] ? "LÖSEN" : "MERKEN";
    case SetItem::MachineBound:     return "LÖSEN";
    case SetItem::MachineToken:     return "HOLEN";
    case SetItem::MachineBackflush: return "STARTEN";
    default:                        return "LÖSCHEN";
  }
}

void adjustItem(SetItem it, int dir) {
  DetectorSettings s = app().settings();
  switch (it) {
    case SetItem::Profile:
      app().cmdSelectSlot((snap.activeSlot + cfg::kProfileSlots + dir) % cfg::kProfileSlots);
      return;
    case SetItem::Source:
    case SetItem::VibThreshold: {
      vibration::Config c = vibration::config();
      if (it == SetItem::Source) {
        c.mode = static_cast<vibration::Mode>((static_cast<int>(c.mode) + 3 + dir) % 3);
      } else {
        c.thresholdDb += dir;
      }
      vibration::setConfig(c);
      return;
    }
    case SetItem::Level:       s.levelThreshold += 0.05f * dir; break;
    case SetItem::OnDelay:     s.onDelayMs = (uint16_t)std::max(0, (int)s.onDelayMs + 50 * dir); break;
    case SetItem::OffDelay:    s.offDelayMs = (uint16_t)std::max(0, (int)s.offDelayMs + 100 * dir); break;
    case SetItem::MinShot:     s.minShotSeconds += dir; break;
    case SetItem::MicGain: {
      // nächste Stufe oberhalb bzw. unterhalb der aktuellen Verstärkung
      int idx = 0;
      while (idx + 1 < (int)sizeof(kGainSteps) && kGainSteps[idx] < snap.micGain) ++idx;
      if (kGainSteps[idx] != snap.micGain && dir < 0) ++idx;  // Zwischenwert -> darunter
      idx = constrain(idx + dir, 0, (int)sizeof(kGainSteps) - 1);
      app().cmdSetMicGain(kGainSteps[idx]);
      return;
    }
    case SetItem::Scale:
    case SetItem::ScaleAutoTare:
    case SetItem::ScaleTimer:
    case SetItem::ScaleGrindTare: {
      // -/+ schaltet aus bzw. ein
      scale::Config c = scale::config();
      bool& flag = it == SetItem::Scale         ? c.enabled
                   : it == SetItem::ScaleAutoTare ? c.autoTare
                   : it == SetItem::ScaleTimer    ? c.syncTimer
                                                  : c.grindTare;
      flag = dir > 0;
      scale::setConfig(c);
      return;
    }
    case SetItem::ScaleChoose: {
      const size_t n = scale::found().size();
      if (n) scaleSel = (scaleSel + n + dir) % n;
      return;
    }
    case SetItem::Machine:
    case SetItem::MachineShot: {
      machine::Config c = machine::config();
      (it == SetItem::Machine ? c.enabled : c.shotSource) = dir > 0;
      machine::setConfig(c);
      return;
    }
    case SetItem::MachinePower: machine::setPower(dir > 0); return;
    case SetItem::MachineSteam: machine::setSteam(dir > 0); return;
    case SetItem::MachineCoffee: {
      const float t = isnan(snap.machine.coffeeTarget) ? 93.0f : snap.machine.coffeeTarget;
      machine::setCoffeeTemp(roundf(t * 2.0f) / 2.0f + 0.5f * dir);  // 0,5-°C-Schritte
      return;
    }
    case SetItem::MachineSteamLevel: {
      const float t = snap.machine.steamTarget;
      const int level = isnan(t) ? 2 : steamLevel(t);
      machine::setSteamLevel(constrain(level + dir, 1, 3));
      return;
    }
    case SetItem::MachineStandby:
    case SetItem::MachineStandbyMin:
    case SetItem::MachineStandbyAfterBrew: {
      // Die Maschine nimmt nur alle drei Werte zusammen
      const machine::Status& m = snap.machine;
      bool enabled = m.standbyEnabled == 1;
      uint16_t minutes = m.standbyMinutes ? m.standbyMinutes : 30;
      bool afterBrew = m.standbyAfterBrew;
      if (it == SetItem::MachineStandby) {
        enabled = dir > 0;
      } else if (it == SetItem::MachineStandbyAfterBrew) {
        afterBrew = dir > 0;
      } else {
        constexpr int kSteps = sizeof(kStandbySteps) / sizeof(kStandbySteps[0]);
        int idx = 0;
        while (idx + 1 < kSteps && kStandbySteps[idx] < minutes) ++idx;
        if (kStandbySteps[idx] != minutes && dir < 0) ++idx;  // Zwischenwert -> darunter
        minutes = kStandbySteps[constrain(idx + dir, 0, kSteps - 1)];
      }
      machine::setStandby(enabled, minutes, afterBrew);
      return;
    }
    case SetItem::MachineChoose: {
      const size_t n = machine::found().size();
      if (n) machineSel = (machineSel + n + dir) % n;
      return;
    }
    case SetItem::ScalePortafilter: {
      scale::Config c = scale::config();
      c.portafilterG = fmaxf(0.0f, roundf(c.portafilterG) + dir);
      scale::setConfig(c);
      return;
    }
    case SetItem::Grinder:
      if (snap.grinderCount) grinderSel = (grinderSel + snap.grinderCount + dir) % snap.grinderCount;
      return;
    case SetItem::Noise:
      if (snap.noiseCount) noiseSel = (noiseSel + snap.noiseCount + dir) % snap.noiseCount;
      return;
    case SetItem::ScreenOff: {
      int idx = 0;
      while (idx + 1 < (int)sizeof(kScreenOffSteps) && kScreenOffSteps[idx] < offMin) ++idx;
      idx = constrain(idx + dir, 0, (int)sizeof(kScreenOffSteps) - 1);
      ui::setScreenOffMin(kScreenOffSteps[idx]);
      return;
    }
    default:
      return;
  }
  app().cmdApplySettings(s);  // begrenzt die Werte und speichert im Profil
}

void pressAction(SetItem it) {
  // Sicherheitsabfrage: erst nach zweitem Tippen innerhalb von 3 s ausführen
  // (harmlose Aktionen wie Tara sofort)
  if (isHarmless(it) || confirming(it)) {
    runAction(it);
    confirmUntil = 0;
  } else {
    confirmItem = it;
    confirmUntil = millis() + 3000;
  }
}

bool confirming(SetItem it) { return confirmItem == it && millis() < confirmUntil; }

void clearConfirm() { confirmUntil = 0; }

void changeSensitivity(float delta) {
  DetectorSettings s = app().settings();
  s.levelThreshold -= delta;
  app().cmdApplySettings(s);  // wird intern begrenzt und gespeichert
}

}  // namespace uimodel

namespace ui {

uint8_t screenOffMin() { return uimodel::offMin; }

void setScreenOffMin(uint8_t minutes) {
  // auf die nächstgelegene wählbare Stufe runden
  uint8_t best = uimodel::kScreenOffSteps[0];
  for (uint8_t s : uimodel::kScreenOffSteps) {
    if (abs((int)s - (int)minutes) < abs((int)best - (int)minutes)) best = s;
  }
  if (best != uimodel::offMin) {
    uimodel::offMin = best;
    settings::saveScreenOffMin(best);
  }
  uimodel::wake();
}

}  // namespace ui
