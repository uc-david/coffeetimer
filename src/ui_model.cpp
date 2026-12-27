// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file ui_model.cpp
 * @brief Gemeinsame Logik der Display-Oberflächen: Energiesparen und Einstellungsmenü.
 */
#include "ui_model.h"

#include <M5Unified.h>

#include <algorithm>

#include "fw_update.h"
#include "i18n.h"
#include "machine.h"
#include "scale.h"
#include "settings.h"
#include "shot_log.h"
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

String formatClock(uint32_t ms, bool up) {
  const uint32_t s = (ms + (up ? 999 : 0)) / 1000;
  char buf[16];
  snprintf(buf, sizeof(buf), "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
  return buf;
}

const char* kindName(filter::Kind k) {
  return k == filter::Kind::Filter ? TR("Filterkaffee", "Pour-over", "Café filtre", "Café de filtro", "Caffè filtro") : k == filter::Kind::Timed ? "AeroPress" : "Espresso";
}

const char* soundName(uint8_t level) {
  return level == 0 ? TR("aus", "off", "arrêt", "apagado", "spento") : level == 1 ? TR("leise", "quiet", "faible", "bajo", "basso") : TR("laut", "loud", "fort", "alto", "alto");
}

filter::Pace guidePace(const StatusSnapshot& snap) {
  const filter::View& v = snap.filter;
  if (v.phase != filter::Phase::Brewing || v.task != filter::Task::Pour) return filter::Pace::None;
  return filter::pace(snap.scaleFlow, snap.filterRecipe.pourGs, v.flowingMs);
}

const char* paceText(filter::Pace p) {
  switch (p) {
    case filter::Pace::Slow: return TR("schneller gießen", "pour faster", "verser plus vite", "vierte más rápido", "versa più veloce");
    case filter::Pace::Fast: return TR("langsamer gießen", "pour slower", "verser plus lentement", "vierte más despacio", "versa più piano");
    case filter::Pace::Good: return TR("gut so", "just right", "parfait", "perfecto", "perfetto");
    default: return "";
  }
}

bool guideSoon() {
  const filter::View& v = snap.filter;
  return v.phase == filter::Phase::Brewing && v.waitMs && v.waitMs <= 5000 && (v.task == filter::Task::Wait || v.task == filter::Task::Steep || v.task == filter::Task::Press);
}

String guideText(const StatusSnapshot& snap) {
  using filter::Kind;
  using filter::Phase;
  using filter::Task;
  const filter::View& v = snap.filter;
  const bool timed = snap.kind == Kind::Timed;
  char buf[96];
  switch (v.phase) {
    case Phase::Dose:
      if (timed) {
        snprintf(buf, sizeof(buf), TR("%.0f g Kaffee, %.0f g Wasser", "%.0f g coffee, %.0f g water", "%.0f g café, %.0f g eau", "%.0f g café, %.0f g agua", "%.0f g caffè, %.0f g acqua"), snap.filterRecipe.doseG, snap.filterRecipe.waterG);
        return buf;
      }
      if (isnan(snap.scaleWeight)) return TR("Ohne Waage: START, dann nach Zeit", "No scale: START, then by time", "Sans balance : DÉMARRER, puis au temps", "Sin báscula: INICIAR, luego por tiempo", "Senza bilancia: AVVIA, poi a tempo");
      if (snap.filterButton == filter::Button::Tare) return TR("Leeres Gefäß tarieren", "Tare the empty vessel", "Tarer le récipient vide", "Tara el recipiente vacío", "Tara il recipiente vuoto");
      snprintf(buf, sizeof(buf), TR("Kaffeemehl wiegen, Ziel %.1f g", "Weigh the ground coffee, target %.1f g", "Peser la mouture, objectif %.1f g", "Pesa el café molido, objetivo %.1f g", "Pesa il macinato, obiettivo %.1f g"), snap.filterRecipe.doseG);
      return buf;
    case Phase::Ready:
      if (v.taring) return TR("Tariere …", "Taring …", "Tarage …", "Tarando …", "Taratura …");
      return TR("Aufsetzen und angießen", "Set up and start pouring", "Installer et verser", "Coloca y empieza a verter", "Posiziona e inizia a versare");
    case Phase::Done: return TR("Fertig", "Done", "Terminé", "Listo", "Fatto");
    case Phase::Brewing: break;
  }
  const bool more = v.step < v.plan.count;
  const filter::Step step = more ? v.plan.steps[v.step] : filter::Step{};
  const String wait = formatClock(v.waitMs, true);
  if (v.lifted) return TR("Angehoben …", "Lifted …", "Soulevé …", "Levantado …", "Sollevato …");
  switch (v.task) {
    case Task::Pour:
      if (step.bloom) snprintf(buf, sizeof(buf), TR("Blooming: bis %.0f g gießen", "Bloom: pour to %.0f g", "Préinfusion : verser jusqu’à %.0f g", "Preinfusión: vierte hasta %.0f g", "Preinfusione: versa fino a %.0f g"), step.untilG);
      else snprintf(buf, sizeof(buf), TR("Gießen bis %.0f g", "Pour to %.0f g", "Verser jusqu’à %.0f g", "Vierte hasta %.0f g", "Versa fino a %.0f g"), step.untilG);
      return buf;
    case Task::Wait: {
      const bool blooming = v.step && v.plan.steps[v.step - 1].bloom;
      snprintf(buf, sizeof(buf), blooming ? TR("Blooming: noch %s", "Bloom: %s left", "Préinfusion : encore %s", "Preinfusión: quedan %s", "Preinfusione: ancora %s")
                                          : TR("Nächster Guss in %s", "Next pour in %s", "Prochain versement dans %s", "Siguiente vertido en %s", "Prossima versata tra %s"), wait.c_str());
      return buf;
    }
    case Task::Drain: return TR("Durchlaufen lassen", "Let it drain", "Laisser s’écouler", "Deja que filtre", "Lascia filtrare");
    case Task::Steep: return TR("Ziehen lassen", "Let it steep", "Laisser infuser", "Deja infusionar", "Lascia in infusione");
    case Task::Press: return TR("Langsam pressen", "Press slowly", "Presser lentement", "Presiona despacio", "Premi lentamente");
    default: return TR("Zeit ist um", "Time is up", "Temps écoulé", "Se acabó el tiempo", "Tempo scaduto");
  }
}

const char* guideButton(const StatusSnapshot& snap) {
  switch (snap.filterButton) {
    case filter::Button::Tare: return TR("TARIEREN", "TARE", "TARER", "TARAR", "TARA");
    case filter::Button::TakeDose: return TR("DOSIS OK", "DOSE OK", "DOSE OK", "DOSIS OK", "DOSE OK");
    case filter::Button::SkipDose: return TR("OHNE DOSIS", "NO DOSE", "SANS DOSE", "SIN DOSIS", "SENZA DOSE");
    case filter::Button::Start: return TR("START", "START", "DÉMARRER", "INICIAR", "AVVIA");
    case filter::Button::Finish: return TR("FERTIG", "DONE", "TERMINÉ", "LISTO", "FATTO");
    default: return TR("NEUER KAFFEE", "NEW COFFEE", "NOUVEAU", "NUEVO", "NUOVO");
  }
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

const char* firmwareNote = nullptr;  ///< warum das Update gerade nicht geht
uint32_t firmwareNoteMs = 0;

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
    case SetItem::MachineForget: machine::forget(); break;
    case SetItem::MachineBackflush: machine::startBackflush(); break;
    case SetItem::Firmware:
      if (fwupdate::available()) firmwareNote = fwupdate::install();
      else firmwareNote = fwupdate::check() ? nullptr : TR("Kein WLAN", "No Wi-Fi", "Pas de Wi-Fi", "Sin Wi-Fi", "Nessun Wi-Fi");
      firmwareNoteMs = millis();
      break;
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
    case SetItem::MachineForget:
      return SetGroup::Machine;
    case SetItem::Grinder: case SetItem::Noise: case SetItem::ResetProfile:
      return SetGroup::Learned;
    case SetItem::Language: case SetItem::ScreenOff: case SetItem::ClearHistory: case SetItem::Firmware:
      return SetGroup::Device;
  }
  return SetGroup::Device;
}

const char* groupLabel(SetGroup g) {
  switch (g) {
    case SetGroup::Detection: return TR("Teach-Parameter", "Teach parameters", "Paramètres", "Parámetros", "Parametri");
    case SetGroup::Scale:     return TR("Waage", "Scale", "Balance", "Báscula", "Bilancia");
    case SetGroup::Machine:   return TR("Maschine", "Machine", "Machine", "Máquina", "Macchina");
    case SetGroup::Learned:   return TR("Teach-in", "Teach-in", "Appris", "Aprendido", "Appreso");
    case SetGroup::Device:    return TR("Gerät", "Device", "Appareil", "Dispositivo", "Dispositivo");
    case SetGroup::All:       return TR("Alle", "All", "Tout", "Todo", "Tutto");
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
  if (machine::remembered()) all[n++] = SetItem::MachineForget;
  if (snap.grinderCount > 0) all[n++] = SetItem::Grinder;
  if (snap.noiseCount > 0) all[n++] = SetItem::Noise;
  all[n++] = SetItem::Language;
  all[n++] = SetItem::ScreenOff;
  if (!shotlog::available()) all[n++] = SetItem::ClearHistory;  // mit SD-Karte kommt die Liste von dort
  all[n++] = SetItem::Firmware;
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
    case SetItem::Profile:      return "Setup";
    case SetItem::Source:       return TR("Erkennung", "Detection", "Détection", "Detección", "Rilevamento");
    case SetItem::VibThreshold: return TR("Vibr.-Schwelle", "Vibr. threshold", "Seuil vibr.", "Umbral vibr.", "Soglia vibr.");
    case SetItem::Level:        return TR("Pegel-Schwelle", "Level threshold", "Seuil de niveau", "Umbral de nivel", "Soglia di livello");
    case SetItem::OnDelay:      return TR("Einschaltverz.", "On delay", "Délai march.", "Retardo enc.", "Ritardo acc.");
    case SetItem::OffDelay:     return TR("Ausschaltverz.", "Off delay", "Délai arrêt", "Retardo apag.", "Ritardo spegn.");
    case SetItem::MinShot:      return TR("Mindestdauer", "Min. duration", "Durée min.", "Duración mín.", "Durata min.");
    case SetItem::MicGain:      return TR("Mikrofon", "Microphone", "Micro", "Micrófono", "Microfono");
    case SetItem::Scale:        return TR("Waage", "Scale", "Balance", "Báscula", "Bilancia");
    case SetItem::ScaleAutoTare:return TR("Auto-Tara", "Auto tare", "Tare auto", "Tara auto", "Tara auto");
    case SetItem::ScaleTimer:   return TR("Waagen-Timer", "Scale timer", "Minuteur balance", "Temporiz. báscula", "Timer bilancia");
    case SetItem::ScaleGrindTare: return TR("Mühlen-Tara", "Grinder tare", "Tare moulin", "Tara molino", "Tara macinino");
    case SetItem::ScalePortafilter: return TR("Siebträger", "Portafilter", "Porte-filtre", "Portafiltro", "Portafiltro");
    case SetItem::ScaleSearch:  return TR("Waage suchen", "Find scale", "Chercher balance", "Buscar báscula", "Cerca bilancia");
    case SetItem::ScaleChoose:  return TR("Waage wählen", "Choose scale", "Choisir balance", "Elegir báscula", "Scegli bilancia");
    case SetItem::ScaleBound:   return TR("Gekoppelt", "Paired", "Appairée", "Emparejada", "Associata");
    case SetItem::Machine:      return TR("Maschine", "Machine", "Machine", "Máquina", "Macchina");
    case SetItem::MachineShot:  return TR("Bezug von Masch.", "Shot from mach.", "Extraction mach.", "Extracción máq.", "Erogaz. macch.");
    case SetItem::MachinePower: return TR("Maschine an", "Machine on", "Machine allumée", "Máquina enc.", "Macchina accesa");
    case SetItem::MachineSteam: return TR("Dampfkessel", "Steam boiler", "Chaudière vapeur", "Caldera vapor", "Caldaia vapore");
    case SetItem::MachineCoffee: return TR("Kaffee-Temp.", "Coffee temp.", "Temp. café", "Temp. café", "Temp. caffè");
    case SetItem::MachineSteamLevel: return TR("Dampfstufe", "Steam level", "Niveau vapeur", "Nivel vapor", "Livello vapore");
    case SetItem::MachineStandby: return TR("Smart-Standby", "Smart standby", "Veille auto", "Reposo intelig.", "Standby smart");
    case SetItem::MachineStandbyMin: return TR("Standby nach", "Standby after", "Veille après", "Reposo tras", "Standby dopo");
    case SetItem::MachineStandbyAfterBrew: return TR("Standby ab", "Standby from", "Veille depuis", "Reposo desde", "Standby da");
    case SetItem::MachineBackflush: return TR("Rückspülen", "Backflush", "Rétrolavage", "Retrolavado", "Controlavaggio");
    case SetItem::MachineToken: return TR("Token", "Token", "Jeton", "Token", "Token");
    case SetItem::MachineSearch: return TR("Masch. suchen", "Find machine", "Chercher mach.", "Buscar máq.", "Cerca macch.");
    case SetItem::MachineChoose: return TR("Masch. wählen", "Choose machine", "Choisir mach.", "Elegir máq.", "Scegli macch.");
    case SetItem::MachineForget: return TR("Masch. vergessen", "Forget machine", "Oublier mach.", "Olvidar máq.", "Dimentica macch.");
    case SetItem::MachineBound: return TR("Masch. gekoppelt", "Paired machine", "Mach. appairée", "Máq. emparejada", "Macch. associata");
    case SetItem::Grinder:      return TR("Mühle", "Grinder", "Moulin", "Molino", "Macinino");
    case SetItem::Noise:        return TR("Störgeräusch", "Noise", "Bruit parasite", "Ruido", "Rumore");
    case SetItem::Language:     return TR("Sprache", "Language", "Langue", "Idioma", "Lingua");
    case SetItem::ScreenOff:    return TR("Display dimmen", "Dim display", "Assombrir écran", "Atenuar pantalla", "Oscura display");
    case SetItem::ClearHistory: return TR("Historie", "History", "Historique", "Historial", "Cronologia");
    case SetItem::Firmware:     return "Firmware";
    case SetItem::ResetProfile: return TR("Pumpe zurücks.", "Reset pump", "Réinit. pompe", "Restabl. bomba", "Reset pompa");
  }
  return "";
}

const char* itemLabelLong(SetItem it) {
  switch (it) {
    case SetItem::Profile:      return "Setup";
    case SetItem::Source:       return TR("Erkennung über", "Detection via", "Détection par", "Detección por", "Rilevamento tramite");
    case SetItem::VibThreshold: return TR("Vibrations-Schwelle", "Vibration threshold", "Seuil de vibration", "Umbral de vibración", "Soglia di vibrazione");
    case SetItem::Level:        return TR("Pegel-Schwelle", "Level threshold", "Seuil de niveau", "Umbral de nivel", "Soglia di livello");
    case SetItem::OnDelay:      return TR("Einschaltverzögerung", "Switch-on delay", "Délai de démarrage", "Retardo de encendido", "Ritardo di accensione");
    case SetItem::OffDelay:     return TR("Ausschaltverzögerung", "Switch-off delay", "Délai d’arrêt", "Retardo de apagado", "Ritardo di spegnimento");
    case SetItem::MinShot:      return TR("Mindestdauer eines Bezugs", "Minimum shot duration", "Durée minimale d’extraction", "Duración mínima de extracción", "Durata minima erogazione");
    case SetItem::MicGain:      return TR("Mikrofon-Verstärkung", "Microphone gain", "Gain du micro", "Ganancia del micrófono", "Guadagno microfono");
    case SetItem::Scale:        return TR("Bluetooth-Waage", "Bluetooth scale", "Balance Bluetooth", "Báscula Bluetooth", "Bilancia Bluetooth");
    case SetItem::ScaleAutoTare:return TR("Automatisch tarieren", "Auto tare", "Tare automatique", "Tara automática", "Tara automatica");
    case SetItem::ScaleTimer:   return TR("Timer der Waage mitlaufen lassen", "Run the scale timer too", "Lancer aussi le minuteur de la balance", "Usar también el temporizador de la báscula", "Avvia anche il timer della bilancia");
    case SetItem::ScaleGrindTare: return TR("Mühlen-Tara", "Grinder tare", "Tare moulin", "Tara molino", "Tara macinino");
    case SetItem::ScalePortafilter: return TR("Gewicht Siebträger", "Portafilter weight", "Poids du porte-filtre", "Peso del portafiltro", "Peso portafiltro");
    case SetItem::ScaleSearch:  return TR("Waagen suchen", "Search for scales", "Chercher des balances", "Buscar básculas", "Cerca bilance");
    case SetItem::ScaleChoose:  return TR("Gefundene Waage", "Found scale", "Balance trouvée", "Báscula encontrada", "Bilancia trovata");
    case SetItem::ScaleBound:   return TR("Gekoppelte Waage", "Paired scale", "Balance appairée", "Báscula emparejada", "Bilancia associata");
    case SetItem::Machine:      return TR("La-Marzocco-Maschine", "La Marzocco machine", "Machine La Marzocco", "Máquina La Marzocco", "Macchina La Marzocco");
    case SetItem::MachineShot:  return TR("Timer folgt der Maschine", "Timer follows the machine", "Le minuteur suit la machine", "El temporizador sigue a la máquina", "Il timer segue la macchina");
    case SetItem::MachinePower: return TR("Maschine eingeschaltet", "Machine switched on", "Machine allumée", "Máquina encendida", "Macchina accesa");
    case SetItem::MachineSteam: return TR("Dampfkessel", "Steam boiler", "Chaudière vapeur", "Caldera vapor", "Caldaia vapore");
    case SetItem::MachineCoffee: return TR("Kaffee-Temperatur", "Coffee temperature", "Température café", "Temperatura del café", "Temperatura caffè");
    case SetItem::MachineSteamLevel: return TR("Dampfstufe", "Steam level", "Niveau vapeur", "Nivel vapor", "Livello vapore");
    case SetItem::MachineStandby: return TR("Smart-Standby", "Smart standby", "Veille auto", "Reposo intelig.", "Standby smart");
    case SetItem::MachineStandbyMin: return TR("Standby-Zeit", "Standby time", "Délai de veille", "Tiempo de reposo", "Tempo di standby");
    case SetItem::MachineStandbyAfterBrew: return TR("Standby-Zeit zählt ab", "Standby time counts from", "Délai de veille compté depuis", "Tiempo de reposo desde", "Tempo di standby da");
    case SetItem::MachineBackflush: return TR("Rückspülen (Reinigung)", "Backflush (cleaning)", "Rétrolavage (nettoyage)", "Retrolavado (limpieza)", "Controlavaggio (pulizia)");
    case SetItem::MachineToken: return TR("Bluetooth-Token", "Bluetooth token", "Jeton Bluetooth", "Token Bluetooth", "Token Bluetooth");
    case SetItem::MachineSearch: return TR("Maschinen suchen", "Search for machines", "Chercher des machines", "Buscar máquinas", "Cerca macchine");
    case SetItem::MachineChoose: return TR("Gefundene Maschine", "Found machine", "Machine trouvée", "Máquina encontrada", "Macchina trovata");
    case SetItem::MachineForget: return TR("Maschine vergessen", "Forget machine", "Oublier la machine", "Olvidar la máquina", "Dimentica la macchina");
    case SetItem::MachineBound: return TR("Gekoppelte Maschine", "Paired machine", "Machine appairée", "Máquina emparejada", "Macchina associata");
    case SetItem::Grinder:      return TR("Mühle", "Grinder", "Moulin", "Molino", "Macinino");
    case SetItem::Noise:        return TR("Störgeräusch", "Noise", "Bruit parasite", "Ruido", "Rumore");
    case SetItem::Language:     return TR("Sprache", "Language", "Langue", "Idioma", "Lingua");
    case SetItem::ScreenOff:    return TR("Display dimmen", "Dim display", "Assombrir écran", "Atenuar pantalla", "Oscura display");
    case SetItem::ClearHistory: return TR("Letzte Bezüge", "Recent shots", "Dernières extractions", "Últimas extracciones", "Ultime erogazioni");
    case SetItem::Firmware:     return "Firmware";
    case SetItem::ResetProfile: return TR("Pumpe zurücksetzen", "Reset pump", "Réinitialiser la pompe", "Restablecer bomba", "Reimposta pompa");
  }
  return "";
}

const char* itemHint(SetItem it) {
  switch (it) {
    case SetItem::Profile:      return TR("Maschine mit Mühle", "Machine with grinder", "Machine avec moulin", "Máquina con molino", "Macchina con macinino");
    case SetItem::Source:       return TR("Mikrofon, Beschleunigungssensor oder beides", "Microphone, accelerometer or both", "Micro, accéléromètre ou les deux", "Micrófono, acelerómetro o ambos", "Microfono, accelerometro o entrambi");
    case SetItem::VibThreshold: return TR("so viel lauter als der Ruhepegel = Pumpe", "this much louder than idle = pump", "autant au-dessus du calme = pompe", "tanto más fuerte que el reposo = bomba", "tanto più forte del silenzio = pompa");
    case SetItem::Level:        return TR("niedriger = empfindlicher", "lower = more sensitive", "plus bas = plus sensible", "más bajo = más sensible", "più basso = più sensibile");
    case SetItem::OnDelay:      return TR("so lange muss die Pumpe hörbar sein", "pump must be audible this long", "durée d’écoute minimale de la pompe", "tiempo que la bomba debe oírse", "durata minima udibile della pompa");
    case SetItem::OffDelay:     return TR("überbrückt kurze Pausen (Pre-Infusion)", "bridges short pauses (pre-infusion)", "ignore les courtes pauses (pré-infusion)", "ignora pausas cortas (preinfusión)", "ignora brevi pause (preinfusione)");
    case SetItem::MinShot:      return TR("kürzere Läufe zählen nicht als Bezug", "shorter runs are not counted", "les cycles plus courts ne comptent pas", "los ciclos más cortos no cuentan", "i cicli più brevi non contano");
    case SetItem::MicGain:      return TR("bei Übersteuerung verringern", "reduce if clipping", "réduire en cas de saturation", "reducir si satura", "ridurre in caso di saturazione");
    case SetItem::Scale:        return "Felicita, Acaia, Bookoo, Decent";
    case SetItem::ScaleAutoTare:return TR("beim Bezugsstart auf 0 setzen", "zero when the shot starts", "remise à 0 au début", "poner a 0 al empezar", "azzera all’inizio");
    case SetItem::ScaleTimer:   return TR("Start, Stopp und Reset an die Waage senden", "send start, stop and reset to the scale", "envoyer départ, arrêt et RAZ à la balance", "enviar inicio, parada y reinicio a la báscula", "invia avvio, stop e reset alla bilancia");
    case SetItem::ScaleGrindTare: return TR("beim Mahlen das Kaffeemehl wiegen", "weigh the grounds while grinding", "peser la mouture pendant le broyage", "pesar el café molido al moler", "pesa il macinato durante la macinatura");
    case SetItem::ScalePortafilter: return TR("leer auflegen, dann WIEGEN", "place it empty, then WEIGH", "poser à vide, puis PESER", "colocarlo vacío y PESAR", "appoggialo vuoto, poi PESA");
    case SetItem::ScaleSearch:  return TR("Waage einschalten, dann suchen", "switch on the scale, then search", "allumer la balance, puis chercher", "encender la báscula y buscar", "accendi la bilancia, poi cerca");
    case SetItem::ScaleChoose:  return TR("mit -/+ wählen, dann koppeln", "choose with -/+, then pair", "choisir avec -/+, puis appairer", "elegir con -/+ y emparejar", "scegli con -/+, poi associa");
    case SetItem::ScaleBound:   return TR("nur mit dieser Waage verbinden (MERKEN: die verbundene)", "connect only to this scale (REMEMBER: the connected one)", "se connecter uniquement à cette balance (MÉMORISER : celle connectée)", "conectar solo con esta báscula (RECORDAR: la conectada)", "collega solo questa bilancia (MEMORIZZA: quella collegata)");
    case SetItem::Machine:      return TR("Status, Bezüge und Steuerung über Bluetooth", "status, shots and control via Bluetooth", "état, extractions et commande via Bluetooth", "estado, extracciones y control por Bluetooth", "stato, erogazioni e controllo via Bluetooth");
    case SetItem::MachineShot:  return TR("statt Mikrofon bzw. Vibration", "instead of microphone or vibration", "au lieu du micro ou des vibrations", "en lugar de micrófono o vibración", "invece di microfono o vibrazione");
    case SetItem::MachinePower: return TR("aus = Standby", "off = standby", "arrêt = veille", "apagado = reposo", "spento = standby");
    case SetItem::MachineSteam: return TR("Dampfkessel heizen", "heat the steam boiler", "chauffer la chaudière vapeur", "calentar la caldera de vapor", "riscalda la caldaia vapore");
    case SetItem::MachineCoffee: return TR("in 0,5-°C-Schritten", "in 0.5 °C steps", "par pas de 0,5 °C", "en pasos de 0,5 °C", "a passi di 0,5 °C");
    case SetItem::MachineSteamLevel: return "1 = 126 °C, 2 = 128 °C, 3 = 131 °C";
    case SetItem::MachineStandby: return TR("Maschine geht von selbst in den Standby", "machine goes to standby by itself", "la machine se met en veille seule", "la máquina entra sola en reposo", "la macchina va in standby da sola");
    case SetItem::MachineStandbyMin: return TR("Minuten bis zum Standby", "minutes until standby", "minutes avant la veille", "minutos hasta el reposo", "minuti fino allo standby");
    case SetItem::MachineStandbyAfterBrew: return TR("an = ab letztem Bezug, aus = ab Einschalten", "on = from last shot, off = from power-on", "oui = depuis la dernière extraction, non = depuis l’allumage", "sí = desde la última extracción, no = desde el encendido", "sì = dall’ultima erogazione, no = dall’accensione");
    case SetItem::MachineBackflush: return TR("über die Cloud starten, dann Blindsieb mit Reiniger und Hebel", "start via the cloud, then blind basket with cleaner and lever", "lancer via le cloud, puis filtre aveugle avec nettoyant et levier", "iniciar por la nube, luego filtro ciego con limpiador y palanca", "avvia via cloud, poi filtro cieco con detergente e leva");
    case SetItem::MachineToken: return TR("mit Cloud-Konto (Webseite) oder Pairing-Modus", "with cloud account (web page) or pairing mode", "avec compte cloud (page web) ou mode appairage", "con cuenta en la nube (web) o modo emparejamiento", "con account cloud (pagina web) o modalità abbinamento");
    case SetItem::MachineSearch: return TR("Maschine einschalten, dann suchen", "switch on the machine, then search", "allumer la machine, puis chercher", "encender la máquina y buscar", "accendi la macchina, poi cerca");
    case SetItem::MachineChoose: return TR("mit -/+ wählen, dann koppeln", "choose with -/+, then pair", "choisir avec -/+, puis appairer", "elegir con -/+ y emparejar", "scegli con -/+, poi associa");
    case SetItem::MachineForget: return TR("löscht Kopplung, Token und Konto (Passwort)", "deletes pairing, token and account (password)", "supprime appairage, jeton et compte (mot de passe)", "borra emparejamiento, token y cuenta (contraseña)", "elimina associazione, token e account (password)");
    case SetItem::MachineBound: return TR("nur mit dieser Maschine verbinden", "connect only to this machine", "se connecter uniquement à cette machine", "conectar solo con esta máquina", "collega solo questa macchina");
    case SetItem::Grinder:      return TR("mit -/+ wählen, dann löschen", "choose with -/+, then delete", "choisir avec -/+, puis supprimer", "elegir con -/+ y borrar", "scegli con -/+, poi elimina");
    case SetItem::Noise:        return TR("mit -/+ wählen, dann löschen", "choose with -/+, then delete", "choisir avec -/+, puis supprimer", "elegir con -/+ y borrar", "scegli con -/+, poi elimina");
    case SetItem::Language:     return "Deutsch · English · Français · Español · Italiano";
    case SetItem::ScreenOff:    return TR("ohne Bedienung abdunkeln, danach aus", "dim when idle, then off", "assombrir sans utilisation, puis éteindre", "atenuar sin uso y luego apagar", "oscura se inattivo, poi spegni");
    case SetItem::ClearHistory: return TR("Liste der Bezüge leeren", "clear the shot list", "vider la liste des extractions", "vaciar la lista de extracciones", "svuota l’elenco erogazioni");
    case SetItem::Firmware: {
      if (firmwareNote && millis() - firmwareNoteMs < 5000) return firmwareNote;
      static char text[128];  // gilt bis zum nächsten Bild
      strlcpy(text, fwupdate::stateText().c_str(), sizeof(text));
      return text;
    }
    case SetItem::ResetProfile: return TR("gelernte Pumpe dieses Setups löschen", "delete the learned pump of this setup", "supprimer la pompe apprise de ce setup", "borrar la bomba aprendida de este setup", "elimina la pompa appresa di questo setup");
  }
  return "";
}

String itemValue(SetItem it) {
  const DetectorSettings& st = snap.settings;
  char buf[40];
  switch (it) {
    case SetItem::Profile:
      if (snap.setupId) snprintf(buf, sizeof(buf), "%s", snap.profileName);
      else snprintf(buf, sizeof(buf), "%u: %.14s", snap.activeSlot + 1, snap.profileName);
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
      snprintf(buf, sizeof(buf), "%s", snap.scaleEnabled ? snap.scaleState : TR("aus", "off", "arrêt", "apagado", "spento"));
      break;
    case SetItem::ScaleAutoTare: snprintf(buf, sizeof(buf), scale::config().autoTare ? TR("an", "on", "marche", "encendido", "acceso") : TR("aus", "off", "arrêt", "apagado", "spento")); break;
    case SetItem::ScaleTimer:    snprintf(buf, sizeof(buf), scale::config().syncTimer ? TR("an", "on", "marche", "encendido", "acceso") : TR("aus", "off", "arrêt", "apagado", "spento")); break;
    case SetItem::ScaleGrindTare: snprintf(buf, sizeof(buf), scale::config().grindTare ? TR("an", "on", "marche", "encendido", "acceso") : TR("aus", "off", "arrêt", "apagado", "spento")); break;
    case SetItem::ScalePortafilter: snprintf(buf, sizeof(buf), "%.1f g", scale::config().portafilterG); break;
    case SetItem::ScaleSearch: {
      const size_t n = scale::found().size();
      if (scale::searching()) {
        snprintf(buf, sizeof(buf), TR("sucht …", "searching …", "recherche …", "buscando …", "ricerca …"));
      } else {
        snprintf(buf, sizeof(buf), TR("%u gefunden", "%u found", "%u trouvé(s)", "%u encontrado(s)", "%u trovato/i"), (unsigned)n);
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
      snprintf(buf, sizeof(buf), "%.18s", c.boundAddr[0] ? (c.boundName[0] ? c.boundName : c.boundAddr) : TR("keine", "none", "aucune", "ninguna", "nessuna"));
      break;
    }
    case SetItem::Machine:
      snprintf(buf, sizeof(buf), "%s", snap.machineEnabled ? machine::stateText() : TR("aus", "off", "arrêt", "apagado", "spento"));
      break;
    case SetItem::MachineShot: snprintf(buf, sizeof(buf), machine::config().shotSource ? TR("an", "on", "marche", "encendido", "acceso") : TR("aus", "off", "arrêt", "apagado", "spento")); break;
    case SetItem::MachinePower:
      snprintf(buf, sizeof(buf), "%s", machine::modeText(snap.machine.mode));
      break;
    case SetItem::MachineSteam:
      snprintf(buf, sizeof(buf), "%s", snap.machine.steamEnabled < 0 ? "–" : snap.machine.steamEnabled ? TR("an", "on", "marche", "encendido", "acceso") : TR("aus", "off", "arrêt", "apagado", "spento"));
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
      snprintf(buf, sizeof(buf), "%s", snap.machine.standbyEnabled < 0 ? "–" : snap.machine.standbyEnabled ? TR("an", "on", "marche", "encendido", "acceso") : TR("aus", "off", "arrêt", "apagado", "spento"));
      break;
    case SetItem::MachineStandbyMin: snprintf(buf, sizeof(buf), "%u min", snap.machine.standbyMinutes); break;
    case SetItem::MachineStandbyAfterBrew:
      snprintf(buf, sizeof(buf), "%s", snap.machine.standbyAfterBrew ? TR("letztem Bezug", "last shot", "dernière extraction", "última extracción", "ultima erogazione") : TR("Einschalten", "power-on", "allumage", "encendido", "accensione"));
      break;
    case SetItem::MachineBackflush:
      snprintf(buf, sizeof(buf), "%s", machine::startingBackflush()           ? TR("startet …", "starting …", "démarrage …", "iniciando …", "avvio …")
                                       : snap.machine.backflush && snap.machine.brewing ? TR("läuft", "running", "en cours", "en marcha", "in corso")
                                       : !machine::config().cloudUser[0]      ? TR("Konto fehlt", "no account", "compte manquant", "falta la cuenta", "account mancante")
                                                                              : "");
      break;
    case SetItem::MachineToken:
      snprintf(buf, sizeof(buf), "%s", machine::readingToken()         ? TR("liest …", "reading …", "lecture …", "leyendo …", "lettura …")
                                       : machine::fetchingCloudToken() ? TR("Cloud …", "cloud …", "cloud …", "nube …", "cloud …")
                                       : machine::config().token[0]    ? TR("gespeichert", "saved", "enregistré", "guardado", "salvato")
                                                                       : TR("fehlt", "missing", "manquant", "falta", "mancante"));
      break;
    case SetItem::MachineSearch:
      if (machine::searching()) {
        snprintf(buf, sizeof(buf), TR("sucht …", "searching …", "recherche …", "buscando …", "ricerca …"));
      } else {
        snprintf(buf, sizeof(buf), TR("%u gefunden", "%u found", "%u trouvé(s)", "%u encontrado(s)", "%u trovato/i"), (unsigned)machine::found().size());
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
    case SetItem::MachineForget: buf[0] = '\0'; break;
    case SetItem::MachineBound: {
      const machine::Config c = machine::config();
      snprintf(buf, sizeof(buf), "%.18s", c.boundAddr[0] ? (c.boundName[0] ? c.boundName : c.boundAddr) : TR("keine", "none", "aucune", "ninguna", "nessuna"));
      break;
    }
    case SetItem::Grinder:
      snprintf(buf, sizeof(buf), "%.12s (%u/%u)", snap.grinderNames[grinderSel], grinderSel + 1,
               snap.grinderCount);
      break;
    case SetItem::Noise:       snprintf(buf, sizeof(buf), TR("%u von %u", "%u of %u", "%u sur %u", "%u de %u", "%u di %u"), noiseSel + 1, snap.noiseCount); break;
    case SetItem::Language:    snprintf(buf, sizeof(buf), "%s", i18n::name(i18n::lang())); break;
    case SetItem::ScreenOff:
      if (offMin) snprintf(buf, sizeof(buf), TR("nach %u min", "after %u min", "après %u min", "tras %u min", "dopo %u min"), offMin);
      else snprintf(buf, sizeof(buf), TR("nie", "never", "jamais", "nunca", "mai"));
      break;
    case SetItem::ClearHistory: snprintf(buf, sizeof(buf), TR("%u Einträge", "%u entries", "%u entrées", "%u entradas", "%u voci"), (unsigned)snap.historyCount); break;
    case SetItem::Firmware:
      if (fwupdate::busy()) strlcpy(buf, "…", sizeof(buf));
      else if (fwupdate::available()) snprintf(buf, sizeof(buf), "%s → %s", cfg::kVersion, fwupdate::latest().c_str());
      else strlcpy(buf, cfg::kVersion, sizeof(buf));
      break;
    case SetItem::ResetProfile: snprintf(buf, sizeof(buf), snap.profileDefault ? TR("Standard", "default", "par défaut", "estándar", "standard") : TR("gelernt", "learned", "appris", "aprendido", "appreso")); break;
  }
  return buf;
}

bool hasValue(SetItem it) {
  return it != SetItem::ClearHistory && it != SetItem::ResetProfile && it != SetItem::ScaleSearch &&
         it != SetItem::ScaleBound && it != SetItem::MachineToken && it != SetItem::MachineSearch &&
         it != SetItem::MachineBound && it != SetItem::MachineForget && it != SetItem::MachineBackflush &&
         it != SetItem::Firmware;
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
         (it == SetItem::MachineBound && machine::config().boundAddr[0]) || it == SetItem::MachineForget ||
         (it == SetItem::MachineBackflush && !machine::startingBackflush()) ||
         (it == SetItem::Firmware && !fwupdate::busy());
}

bool isHarmless(SetItem it) {
  // Kopplung lösen (ScaleBound) bewusst mit Rückfrage
  return it == SetItem::ScalePortafilter || it == SetItem::ScaleSearch || it == SetItem::ScaleChoose ||
         (it == SetItem::ScaleBound && !scale::config().boundAddr[0]) ||  // MERKEN
         it == SetItem::MachineToken || it == SetItem::MachineSearch || it == SetItem::MachineChoose ||
         (it == SetItem::Firmware && !fwupdate::available());  // nur nachfragen
}

const char* actionLabel(SetItem it) {
  switch (it) {
    case SetItem::ResetProfile:     return "RESET";
    case SetItem::ScalePortafilter: return TR("WIEGEN", "WEIGH", "PESER", "PESAR", "PESA");
    case SetItem::ScaleSearch:
    case SetItem::MachineSearch:    return TR("SUCHEN", "SEARCH", "CHERCHER", "BUSCAR", "CERCA");
    case SetItem::ScaleChoose:
    case SetItem::MachineChoose:    return TR("KOPPELN", "PAIR", "APPAIRER", "EMPAREJAR", "ASSOCIA");
    case SetItem::ScaleBound:       return scale::config().boundAddr[0] ? TR("LÖSEN", "UNPAIR", "DISSOCIER", "DESVINCULAR", "SCOLLEGA") : TR("MERKEN", "REMEMBER", "MÉMORISER", "RECORDAR", "MEMORIZZA");
    case SetItem::MachineBound:     return TR("LÖSEN", "UNPAIR", "DISSOCIER", "DESVINCULAR", "SCOLLEGA");
    case SetItem::MachineToken:     return TR("HOLEN", "FETCH", "OBTENIR", "OBTENER", "OTTIENI");
    case SetItem::MachineBackflush: return TR("STARTEN", "START", "LANCER", "INICIAR", "AVVIA");
    case SetItem::Firmware:         return fwupdate::available() ? "UPDATE" : TR("PRÜFEN", "CHECK", "VÉRIFIER", "COMPROBAR", "VERIFICA");
    default:                        return TR("LÖSCHEN", "DELETE", "SUPPRIMER", "BORRAR", "ELIMINA");
  }
}

void adjustItem(SetItem it, int dir) {
  DetectorSettings s = app().settings();
  switch (it) {
    case SetItem::Profile:
    {
      static SlotSummary list[cfg::kProfileSlots];
      uint8_t to;
      app().slots(list, to);
      // Mit Setups von brewdb sind leere Plätze uninteressant, neue Setups wählt man am Tab5 oder auf der Webseite
      do to = (to + cfg::kProfileSlots + dir) % cfg::kProfileSlots;
      while (snap.setupId && !list[to].stored && to != snap.activeSlot);
      if (to != snap.activeSlot) app().cmdSelectSlot(to);
      return;
    }
    case SetItem::Source:
    case SetItem::VibThreshold: {
      vibration::Config c = vibration::config();
      if (it == SetItem::Source) {
        c.mode = static_cast<vibration::Mode>((static_cast<int>(c.mode) + 3 + dir) % 3);
      } else {
        c.thresholdDb += dir;
      }
      app().cmdSetVibration(c);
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
    case SetItem::Language:
      i18n::setLang(static_cast<i18n::Lang>((static_cast<int>(i18n::lang()) + i18n::kLangCount + dir) %
                                            i18n::kLangCount));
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
