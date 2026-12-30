// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file web_server.cpp
 * @brief Implementierung von Webseite und JSON-API.
 */
#include "web_server.h"
#include "i18n.h"

#include <ArduinoJson.h>
#include <Update.h>
#include <WebServer.h>

#include <algorithm>
#include <memory>
#include <new>

#include "app.h"
#include "battery.h"
#include "brewdb.h"
#include "fw_update.h"
#include "machine.h"
#include "net_manager.h"
#include "scale.h"
#include "shot_log.h"
#include "shot_recorder.h"
#include "vibration.h"
#include "ui.h"
#include "ui_model.h"
#include "web_page.h"

namespace {

WebServer server(80);

/// Neustart nach dem Speichern der WLAN-Daten (verzögert, damit die Antwort
/// noch beim Browser ankommt).
uint32_t restartAtMs = 0;

const char* qualityName(TeachQuality q) {
  switch (q) {
    case TeachQuality::Ok:      return "ok";
    case TeachQuality::Warning: return "warning";
    case TeachQuality::Error:   return "error";
  }
  return "?";
}

/// Sendet ein JsonDocument als Antwort.
void sendJson(const JsonDocument& doc, int code = 200) {
  String out;
  serializeJson(doc, out);
  server.send(code, "application/json", out);
}

/// Einfache Antwort {"ok": true/false, "message": "..."}.
void sendOk(bool ok = true, const char* message = nullptr) {
  JsonDocument doc;
  doc["ok"] = ok;
  if (message) doc["message"] = message;
  sendJson(doc, ok ? 200 : 400);
}

void fillSettings(JsonObject o, const DetectorSettings& s) {
  o["levelThreshold"] = s.levelThreshold;
  o["onDelayMs"] = s.onDelayMs;
  o["offDelayMs"] = s.offDelayMs;
  o["minShotSeconds"] = s.minShotSeconds;
}

/// Zubereitungsart im JSON, wie in bezuege.csv.
const char* kindCode(filter::Kind k) {
  return k == filter::Kind::Filter ? "filter" : k == filter::Kind::Timed ? "aeropress" : "espresso";
}

/// Woher Art und Rezept des aktiven Setups kommen: Was brewdb vorgibt, lässt sich hier nicht ändern.
void guideSource(uint32_t setupId, bool& kindFixed, bool& recipeFixed) {
  kindFixed = recipeFixed = false;
  const brewdb::Config c = brewdb::config();
  if (!c.enabled || !c.key[0] || !setupId) return;
  const brewdb::Setup s = brewdb::setup();
  kindFixed = s.known && s.kindKnown && s.setupId == setupId;
  recipeFixed = kindFixed && s.guided;
}

/// Geführtes Brühen: Ablauf, Rezept und Töne.
void fillGuide(JsonObject o, const StatusSnapshot& s) {
  const filter::View& v = s.filter;
  o["text"] = uimodel::guideText(s);
  o["buttonId"] = static_cast<int>(s.filterButton);
  o["button"] = String(uimodel::guideButton(s));
  o["dosing"] = v.phase == filter::Phase::Dose;
  o["brewing"] = v.phase == filter::Phase::Brewing;
  o["done"] = v.phase == filter::Phase::Done;
  o["act"] = v.phase == filter::Phase::Brewing && (v.task == filter::Task::Pour || v.task == filter::Task::Press || v.task == filter::Task::Over);
  if (!isnan(v.doseG)) o["dose"] = v.doseG;
  if (!isnan(v.waterG)) o["water"] = v.waterG;
  o["ms"] = v.elapsedMs;
  o["waitMs"] = v.waitMs;
  o["totalMs"] = v.plan.totalMs;
  JsonArray plan = o["plan"].to<JsonArray>();
  for (uint8_t i = 0; i < v.plan.count; ++i) {
    JsonArray p = plan.add<JsonArray>();
    p.add(v.plan.steps[i].startMs);
    p.add(v.plan.steps[i].untilG);
  }
  o["flowing"] = v.flowingMs > 0;
  o["pouring"] = v.phase == filter::Phase::Brewing && v.task == filter::Task::Pour;
  if (!isnan(v.lastGs)) o["lastGs"] = v.lastGs;
  static const char* const kPace[] = {"", "slow", "good", "fast"};  // filter::Pace
  const filter::Pace p = uimodel::guidePace(s);
  o["pace"] = kPace[static_cast<uint8_t>(p)];
  o["paceText"] = String(uimodel::paceText(p));
  o["sound"] = s.filterSound;
  const filter::Recipe& r = s.filterRecipe;
  JsonObject rec = o["recipe"].to<JsonObject>();
  rec["dose"] = r.doseG;
  rec["water"] = r.waterG;
  rec["bloom"] = r.bloomG;
  rec["bloomTime"] = r.bloomS;
  rec["pours"] = r.pours;
  rec["total"] = r.totalS;
  rec["press"] = r.pressS;
  rec["planned"] = r.planned;
  rec["rate"] = r.pourGs;
}

/// Zahl aus der Webseite übernehmen, wenn sie dabei ist. @return false außerhalb des Bereichs
bool readNumber(JsonVariant in, float lo, float hi, float& out) {
  if (in.isNull()) return true;
  if (!in.is<float>()) return false;
  const float v = in.as<float>();
  if (!(v >= lo && v <= hi)) return false;
  out = v;
  return true;
}

/// Art, Töne und Rezept des aktiven Setups: {"kind": "filter"}, {"sound": 0..2} oder {"recipe": {…}}
void handleBrewSetup() {
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain"))) return sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
  static StatusSnapshot s;
  app().snapshot(s);
  bool kindFixed, recipeFixed;
  guideSource(s.setupId, kindFixed, recipeFixed);
  const char* const wrong = TR("Ungültige Werte", "Invalid values", "Valeurs invalides", "Valores no válidos", "Valori non validi");

  if (in["kind"].is<const char*>()) {
    if (kindFixed) return sendOk(false, TR("Die Zubereitung legt das Setup auf Open Coffee Lab fest", "The brew method is set by the setup on Open Coffee Lab", "La préparation est définie par le setup sur Open Coffee Lab", "La preparación la define el setup en Open Coffee Lab", "La preparazione è definita dal setup su Open Coffee Lab"));
    const String code = in["kind"].as<String>();
    for (const filter::Kind k : {filter::Kind::Espresso, filter::Kind::Filter, filter::Kind::Timed}) {
      if (code != kindCode(k)) continue;
      const bool ok = app().cmdSetKind(s.activeSlot, k);
      if (ok) recorder::clear();
      return sendOk(ok, ok ? "" : TR("Erst fertig brühen", "Finish brewing first", "Termine d’abord", "Termina primero", "Prima finisci"));
    }
    return sendOk(false, wrong);
  }
  if (!s.filterOn) return sendOk(false, wrong);
  if (in["sound"].is<int>()) {
    const int level = in["sound"];
    if (level < 0 || level > 2) return sendOk(false, wrong);
    app().cmdSetSound(level);
    return sendOk();
  }
  JsonObject rec = in["recipe"];
  if (rec.isNull()) return sendOk(false, wrong);
  if (recipeFixed) return sendOk(false, TR("Das Rezept kommt vom Brühprofil auf Open Coffee Lab", "The recipe comes from the brew profile on Open Coffee Lab", "La recette vient du profil sur Open Coffee Lab", "La receta viene del perfil en Open Coffee Lab", "La ricetta arriva dal profilo su Open Coffee Lab"));
  filter::Recipe r = s.filterRecipe;
  float bloomS = r.bloomS, pours = r.pours, totalS = r.totalS, pressS = r.pressS;
  if (!readNumber(rec["dose"], filter::kMinDoseG, filter::kMaxDoseG, r.doseG) || !readNumber(rec["water"], 20.0f, 2000.0f, r.waterG) ||
      !readNumber(rec["bloom"], 0.0f, 1000.0f, r.bloomG) || !readNumber(rec["bloomTime"], 0.0f, 300.0f, bloomS) ||
      !readNumber(rec["pours"], 1.0f, filter::kMaxSteps - 1, pours) || !readNumber(rec["total"], 0.0f, filter::kMaxBrewMs / 1000 - 60, totalS) ||
      !readNumber(rec["rate"], 0.0f, filter::kMaxTargetGs, r.pourGs) || !readNumber(rec["press"], 0.0f, 300.0f, pressS)) return sendOk(false, wrong);
  r.bloomS = lroundf(bloomS);
  r.pours = lroundf(pours);
  r.totalS = lroundf(totalS);
  r.pressS = lroundf(pressS);
  if (r.bloomG > 0 && !r.bloomS) r.bloomS = 40;
  app().cmdFilterRecipe(s.activeSlot, r);
  sendOk(true, TR("Gespeichert", "Saved", "Enregistré", "Guardado", "Salvato"));
}

// --- Routen-Handler --------------------------------------------------------

void handleRoot() {
  server.send_P(200, "text/html; charset=utf-8", kWebPage);
}

void handleStatus() {
  // Snapshot ist groß (Teach-Ergebnis, Historie) -> statisch statt auf dem Stack.
  static StatusSnapshot s;
  app().snapshot(s);

  JsonDocument doc;
  doc["running"] = s.timerRunning;
  doc["timerMs"] = s.timerMs;
  doc["pumpOn"] = s.pumpRunning;
  doc["uptimeMs"] = millis();
  doc["kind"] = kindCode(s.kind);
  if (s.filterOn) fillGuide(doc["guide"].to<JsonObject>(), s);
  {
    bool kindFixed, recipeFixed;
    guideSource(s.setupId, kindFixed, recipeFixed);
    doc["kindFixed"] = kindFixed;
    doc["recipeFixed"] = recipeFixed;
  }
  doc["audioFrames"] = s.audioFrames;

  JsonObject live = doc["live"].to<JsonObject>();
  live["rmsDb"] = s.detector.rmsDb;
  live["grinderOn"] = s.grinderOn;
  live["grindMs"] = s.grindMs;  // für den nächsten Bezug, 0 = nicht gemahlen
  if (s.grinderOn && s.grinderActive >= 0 && s.grinderActive < s.grinderCount) {
    live["grinderName"] = s.grinderNames[s.grinderActive];
  }
  live["levelRatio"] = s.detector.scores.levelRatio;
  live["rawActive"] = s.detector.rawActive;
  live["rejected"] = s.detector.rejected;
  live["steadiness"] = fminf(s.detector.scores.steadiness, 20.0f);

  JsonObject prof = doc["profile"].to<JsonObject>();
  prof["slot"] = s.activeSlot;
  prof["name"] = s.profileName;
  prof["setup"] = s.setupId;
  {
    static SlotSummary slots[cfg::kProfileSlots];
    uint8_t active;
    app().slots(slots, active);
    const settings::GearLink& g = slots[active].gear;
    if (g.grinderId) prof["setupGrinder"] = g.grinder;
    prof["grinderLinked"] = g.grinderLinked;
  }
  prof["isDefault"] = s.profileDefault;
  prof["saveOk"] = s.lastSaveOk;
  prof["valid"] = s.profileValid;
  prof["bgDb"] = s.profileBgDb;
  prof["pumpDb"] = s.profilePumpDb;
  prof["quality"] = s.profileQuality;
  prof["recordings"] = s.profileRecordings;
  prof["steadyThreshold"] = s.profileSteadyTh;
  prof["noiseCount"] = s.noiseCount;
  prof["maxGrinders"] = cfg::kMaxGrinders;
  JsonArray grinders = prof["grinders"].to<JsonArray>();
  for (uint8_t i = 0; i < s.grinderCount; ++i) grinders.add(s.grinderNames[i]);

  fillSettings(doc["settings"].to<JsonObject>(), s.settings);

  JsonArray hist = doc["history"].to<JsonArray>();
  for (size_t i = 0; i < s.historyCount; ++i) {
    JsonObject h = hist.add<JsonObject>();
    h["ms"] = s.history[i].durationMs;
    h["epoch"] = static_cast<uint32_t>(s.history[i].endEpoch);
    char stamp[20];
    shotlog::formatStamp(s.history[i].endEpoch, stamp, sizeof(stamp));
    h["time"] = stamp;  // wie auf der SD-Karte, zum Abgleich mit deren Liste
    if (!isnan(s.history[i].weightG)) h["g"] = s.history[i].weightG;
    if (!isnan(s.history[i].doseG)) h["dose"] = s.history[i].doseG;
    if (s.history[i].grindMs) h["grindMs"] = s.history[i].grindMs;
    h["kind"] = kindCode(s.history[i].kind);
  }

  JsonObject teach = doc["teach"].to<JsonObject>();
  teach["phase"] = TeachController::phaseName(s.teachPhase);
  teach["mode"] = TeachController::modeName(s.teachMode);
  teach["progress"] = s.teachProgress;
  teach["recordedMs"] = s.teachRecordedMs;
  teach["instruction"] = s.teachInstruction;
  teach["liveDb"] = s.teachLiveDb;
  teach["bgDb"] = s.teachBgDb;
  if (s.teachPhase == TeachPhase::Done) {
    const TeachResult& r = s.teachResult;
    JsonObject res = teach["result"].to<JsonObject>();
    res["quality"] = qualityName(r.quality);
    res["score"] = r.score;
    res["snrDb"] = r.snrDb;
    res["bgStdDb"] = r.bgStdDb;
    res["clip"] = r.clipRatio;
    res["activeSeconds"] = r.activeSeconds;
    res["longestPauseMs"] = r.longestPauseMs;
    res["pumpSteadiness"] = r.pumpSteadiness;
    res["steadyThreshold"] = r.profile.steadyThreshold;
    res["trainFrames"] = r.trainFrames;
    res["clsReady"] = r.clsReady;
    res["clsAsPump"] = r.clsAsPump;
    res["grinderMatch"] = r.grinderMatch;
    res["grinderMatchShare"] = r.grinderMatchShare;
    res["noiseMatch"] = r.noiseMatch;
    res["noiseMatchShare"] = r.noiseMatchShare;
    res["suggestedOffDelayMs"] = r.suggestedOffDelayMs;
    JsonArray msgs = res["messages"].to<JsonArray>();
    for (uint8_t i = 0; i < r.messageCount; ++i) msgs.add(r.messages[i]);
  }

  JsonObject netObj = doc["net"].to<JsonObject>();
  netObj["ip"] = net::ip();
  netObj["name"] = net::networkName();
  netObj["ap"] = net::apActive();
  for (const String& n : net::knownNetworks()) netObj["known"].add(n);

  doc["firmware"] = cfg::kFirmwareVersion;
  JsonObject up = doc["update"].to<JsonObject>();
  up["state"] = fwupdate::stateText();
  up["busy"] = fwupdate::busy();
  if (fwupdate::available()) {
    up["version"] = fwupdate::latest();
    up["notes"] = fwupdate::notes();
  }
  doc["lang"] = i18n::code(i18n::lang());

  JsonObject sc = doc["scale"].to<JsonObject>();
  const scale::Config scfg = scale::config();
  sc["enabled"] = scfg.enabled;
  sc["autoTare"] = scfg.autoTare;
  sc["syncTimer"] = scfg.syncTimer;
  sc["grindTare"] = scfg.grindTare;
  sc["portafilterG"] = scfg.portafilterG;
  sc["doseMode"] = s.scaleDoseMode;
  sc["tarePending"] = s.scaleTarePending;
  sc["noticeSeq"] = scale::noticeSeq();  // ändert sich -> Hinweis einblenden
  sc["notice"] = scale::notice();
  if (!isnan(s.doseG)) sc["dose"] = s.doseG;
  sc["model"] = scale::model();
  sc["state"] = s.scaleState;
  sc["connected"] = s.scaleConnected;
  if (!isnan(s.scaleWeight)) sc["weight"] = s.scaleWeight;
  sc["flow"] = s.scaleFlow;
  sc["battery"] = s.scaleBattery;
  sc["name"] = scale::deviceName();
  sc["address"] = scale::deviceAddress();
  // String(...): ArduinoJson kopiert den Text. Ein const char* würde nur als
  // Zeiger gespeichert und könnte beim Serialisieren schon ungültig sein.
  sc["boundAddr"] = String(scfg.boundAddr);
  sc["boundName"] = String(scfg.boundName);
  sc["searching"] = scale::searching();
  JsonArray found = sc["found"].to<JsonArray>();
  for (const scale::Found& f : scale::found()) {  // temporäre Liste -> Texte kopieren
    JsonObject o = found.add<JsonObject>();
    o["name"] = String(f.name);
    o["addr"] = String(f.addr);
    o["rssi"] = f.rssi;
  }

  JsonObject ma = doc["machine"].to<JsonObject>();
  {
    const machine::Config mc = machine::config();
    const machine::Status& m = s.machine;
    ma["enabled"] = mc.enabled;
    ma["shotSource"] = mc.shotSource;
    ma["shotActive"] = s.shotFromMachine;
    ma["hasToken"] = mc.token[0] != '\0';  // der Token selbst verlässt das Gerät nicht
    ma["state"] = machine::stateText();
    ma["connected"] = s.machineConnected;
    ma["name"] = String(m.name);
    ma["address"] = String(m.addr);
    ma["model"] = String(m.model);
    ma["mode"] = machine::modeText(m.mode);
    ma["on"] = m.mode == machine::Mode::On;
    if (!isnan(m.coffeeTemp)) ma["coffeeTemp"] = m.coffeeTemp;
    if (!isnan(m.coffeeTarget)) ma["coffeeTarget"] = m.coffeeTarget;
    if (!isnan(m.steamTemp)) ma["steamTemp"] = m.steamTemp;
    if (!isnan(m.steamTarget)) ma["steamTarget"] = m.steamTarget;
    if (m.steamEnabled >= 0) ma["steamOn"] = m.steamEnabled == 1;
    if (m.waterOk >= 0) ma["waterOk"] = m.waterOk == 1;
    ma["brewing"] = m.brewing;
    ma["backflush"] = m.backflush;
    if (!isnan(m.lastShotS)) ma["lastShotS"] = m.lastShotS;
    if (m.standbyEnabled >= 0) {
      ma["standbyEnabled"] = m.standbyEnabled == 1;
      ma["standbyMinutes"] = m.standbyMinutes;
      ma["standbyAfterBrew"] = m.standbyAfterBrew;
    }
    ma["result"] = machine::lastResult();
    ma["cloudUser"] = String(mc.cloudUser);  // das Passwort verlässt das Gerät nicht
    ma["hasCloud"] = mc.cloudUser[0] && mc.cloudPass[0];
    ma["cloudLoginBad"] = machine::cloudLoginRejected();
    ma["cloudBusy"] = machine::fetchingCloudToken();
    ma["backflushBusy"] = machine::startingBackflush();
    ma["boundAddr"] = String(mc.boundAddr);
    ma["boundName"] = String(mc.boundName);
    ma["searching"] = machine::searching();
    JsonArray mf = ma["found"].to<JsonArray>();
    for (const machine::Found& f : machine::found()) {
      JsonObject o = mf.add<JsonObject>();
      o["name"] = String(f.name);
      o["addr"] = String(f.addr);
      o["rssi"] = f.rssi;
    }
  }

  JsonObject cls = doc["classifier"].to<JsonObject>();
  cls["ready"] = s.clsReady;
  cls["pumpKnown"] = s.clsPumpKnown;
  cls["minProb"] = cfg::kClsMinProb;
  cls["classes"] = s.clsClasses;
  cls["frames"] = s.clsFrames;
  if (s.clsAccuracy >= 0.0f) cls["accuracy"] = s.clsAccuracy;  // fehlt, solange nicht prüfbar
  if (s.detector.scores.clsActive) {
    cls["kind"] = classifier::kindName(s.detector.scores.clsKind);
    cls["index"] = s.detector.scores.clsIndex;
    cls["prob"] = s.detector.scores.clsProb;
    cls["pump"] = s.detector.scores.clsPump;
    cls["unknown"] = s.detector.scores.clsStrange > 1.0f;  // klingt anders als die Aufnahmen der Mühle
  }

  JsonObject vib = doc["vibration"].to<JsonObject>();
  vib["available"] = s.vibAvailable;
  vib["mode"] = s.vibMode;
  vib["thresholdDb"] = s.vibThresholdDb;
  vib["levelDb"] = s.vibLevelDb;
  vib["baselineDb"] = s.vibBaselineDb;
  vib["steadiness"] = fminf(s.vibSteadiness, 20.0f);
  vib["active"] = s.vibActive;

  JsonObject mic = doc["mic"].to<JsonObject>();
  mic["gain"] = s.micGain;
  mic["clip"] = s.clipRatio;

  JsonObject disp = doc["display"].to<JsonObject>();
  disp["offMin"] = ui::screenOffMin();

  JsonObject bat = doc["battery"].to<JsonObject>();
  bat["level"] = battery::level();
  bat["charging"] = battery::charging();
  if (battery::voltageMv()) {
    bat["mV"] = battery::voltageMv();
    bat["mA"] = battery::currentMa();
  }

  JsonObject bd = doc["brewdb"].to<JsonObject>();
  {
    const brewdb::Config bc = brewdb::config();
    bd["enabled"] = bc.enabled;
    bd["hasKey"] = bc.key[0] != '\0';  // der Schlüssel selbst verlässt das Gerät nicht
    bd["state"] = brewdb::stateText();
    bd["pending"] = brewdb::pending();
    bd["busy"] = brewdb::busy();
    bd["working"] = brewdb::working();
    uint32_t seq;
    bd["result"] = brewdb::result(seq);
    bd["resultSeq"] = seq;
    brewdb::ListKind kind;
    bool loading;
    brewdb::choicesState(kind, loading, seq);
    bd["listSeq"] = seq;
    bd["listLoading"] = loading;
    const brewdb::Setup st = brewdb::setup();
    JsonObject su = bd["setup"].to<JsonObject>();
    su["known"] = st.known;
    su["coffee"] = st.coffee;
    su["roaster"] = st.roaster;
    su["recipe"] = st.recipe;
    su["grinder"] = st.grinder;
    su["grind"] = st.grind;
    su["coffeeId"] = st.coffeeId;
    su["recipeGrind"] = st.recipeGrind;
    if (st.recipeBasket.length()) su["basket"] = st.recipeBasket;
    if (st.portafilter.length()) su["portafilter"] = st.portafilter;
    if (st.recipeId) su["recipeId"] = st.recipeId;
    su["recipeMine"] = st.recipeMine;
    if (!isnan(st.grindTimeS)) su["grindTime"] = st.grindTimeS;
    if (!isnan(st.recipeGrindTimeS)) su["recipeGrindTime"] = st.recipeGrindTimeS;
    if (s.lastGrindMs) su["measuredGrind"] = roundf(s.lastGrindMs / 100.0f) / 10.0f;
    if (!isnan(st.doseG)) su["dose"] = st.doseG;
    if (!isnan(st.yieldG)) su["yield"] = st.yieldG;
    if (!isnan(st.timeS)) su["time"] = st.timeS;
    for (const String& c : st.slotCoffee) su["slots"].add(c);
    su["setupId"] = st.setupId;
    su["setupName"] = st.setupName;
    su["setupSub"] = st.setupSub;
    su["recipeElsewhere"] = st.recipeElsewhere;
    // Ändert sich, sobald die Liste der Setups neu geladen werden muss
    String key;
    for (const brewdb::Gear& g : st.setups) key += String(g.id) + g.name + g.sub + (g.setupRev || g.machineRev || g.grinderRev ? "*" : "") + "|";
    static SlotSummary slots[cfg::kProfileSlots];
    uint8_t active;
    app().slots(slots, active);
    for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) key += static_cast<int>(brewdb::soundState(i));
    for (const SlotSummary& sl : slots) key += String(sl.setupId) + sl.name + "/" + sl.gear.machineId + "/" + sl.gear.grinderId + (sl.gear.grinderLinked ? "+" : "-") + sl.recordings + static_cast<int>(sl.kind) + ",";
    su["setupsKey"] = key;
    const brewdb::Import im = brewdb::importStatus();
    bd["import"]["running"] = im.running;
    bd["import"]["done"] = im.done;
    bd["import"]["total"] = im.total;
    bd["import"]["skipped"] = im.skipped;
  }

  JsonObject sd = doc["sd"].to<JsonObject>();
  sd["available"] = shotlog::available();
  sd["rev"] = shotlog::revision();  // ändert sich -> Liste neu laden

  sendJson(doc);
}

void handleGetSettings() {
  JsonDocument doc;
  fillSettings(doc.to<JsonObject>(), app().settings());
  sendJson(doc);
}

void handlePostSettings() {
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain"))) {
    sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    return;
  }
  DetectorSettings ds = app().settings();  // nicht übergebene Felder bleiben erhalten

  ds.levelThreshold = in["levelThreshold"] | ds.levelThreshold;
  ds.onDelayMs = in["onDelayMs"] | ds.onDelayMs;
  ds.offDelayMs = in["offDelayMs"] | ds.offDelayMs;
  ds.minShotSeconds = in["minShotSeconds"] | ds.minShotSeconds;
  app().cmdApplySettings(ds);
  sendOk();
}

// --- Firmware-Update per Upload ------------------------------------------------

/// Fehlertext des laufenden Uploads (leer = alles in Ordnung).
String updateError;
size_t updateTotal = 0;  ///< Dateigröße laut Browser (für die Prozentanzeige)

/// Die Webseite schickt die Datei in Stücken (Header X-File-Offset) und wartet jeweils auf die
/// Bestätigung. In einem Stück käme sie schneller herein, als sie geschrieben ist: Am Tab5 läuft
/// dann der Speicher des WLAN-Treibers (ESP-Hosted) voll und das Gerät stürzt ab.
constexpr uint32_t kChunkTimeoutMs = 20000;  ///< so lange auf das nächste Stück warten
bool chunked = false;         ///< aktueller Aufruf ist ein Stück
bool chunkSkip = false;       ///< Stück passt nicht zum Stand (z. B. doppelt gesendet)
bool chunksPending = false;   ///< es fehlen noch Stücke
size_t chunkDone = 0;         ///< bisher geschrieben
uint32_t chunkMs = 0;         ///< letztes Stück

/**
 * Wird vom WebServer für jedes empfangene Stück der Datei aufgerufen.
 * Das Update wird direkt in den freien App-Slot geschrieben – die Datei muss
 * nicht vollständig in den RAM passen.
 */
void handleUpdateUpload() {
  HTTPUpload& up = server.upload();
  switch (up.status) {
    case UPLOAD_FILE_START: {
      const String offset = server.header("X-File-Offset");
      chunked = offset.length() > 0;
      chunkMs = millis();
      chunkSkip = chunked && offset != "0" && (!chunksPending || static_cast<size_t>(offset.toInt()) != chunkDone);
      if (chunkSkip || (chunked && offset != "0")) break;
      if (Update.isRunning()) Update.abort();  // Rest eines abgebrochenen Uploads
      chunkDone = 0;
      updateError = "";
      updateTotal = server.header("X-File-Size").toInt();
      Serial.printf("[update] Upload '%s' (%u Bytes)\n", up.filename.c_str(), (unsigned)updateTotal);
      if (!up.filename.endsWith(".bin")) {
        updateError = TR("Bitte eine .bin-Firmwaredatei wählen (firmware.bin).", "Please choose a .bin firmware file (firmware.bin).", "Veuillez choisir un fichier firmware .bin (firmware.bin).", "Elige un archivo de firmware .bin (firmware.bin).", "Scegli un file firmware .bin (firmware.bin).");
      } else if (chunked && !updateTotal) {
        updateError = TR("Dateigröße fehlt", "File size missing", "Taille du fichier manquante", "Falta el tamaño del archivo", "Dimensione del file mancante");
      } else if (!Update.begin(updateTotal > 0 ? updateTotal : UPDATE_SIZE_UNKNOWN, U_FLASH)) {
        updateError = String(TR("Update-Start fehlgeschlagen: ", "Update start failed: ", "Échec du démarrage de la mise à jour : ", "Error al iniciar la actualización: ", "Avvio aggiornamento non riuscito: ")) + Update.errorString();
      }
      chunksPending = chunked && updateError.isEmpty();
      ui::showUpdateProgress(0, "Firmware-Update (Web)");
      break;
    }

    case UPLOAD_FILE_WRITE:
      if (chunkSkip) break;
      if (updateError.isEmpty() && Update.write(up.buf, up.currentSize) != up.currentSize) {
        updateError = String(TR("Schreibfehler: ", "Write error: ", "Erreur d’écriture : ", "Error de escritura: ", "Errore di scrittura: ")) + Update.errorString();
      }
      chunkDone += up.currentSize;
      if (updateTotal > 0) {
        ui::showUpdateProgress(static_cast<int>(static_cast<uint64_t>(chunkDone) * 100 / updateTotal), "Firmware-Update (Web)");
      }
      break;

    case UPLOAD_FILE_END:
      if (chunkSkip || (chunked && updateError.isEmpty() && chunkDone < updateTotal)) break;
      chunksPending = false;
      // end(true): Größe aus den empfangenen Daten übernehmen, Prüfsumme testen
      // und den neuen Slot als Startpartition setzen.
      if (updateError.isEmpty() && !Update.end(true)) {
        updateError = String(TR("Prüfung fehlgeschlagen: ", "Verification failed: ", "Échec de la vérification : ", "Error de verificación: ", "Verifica non riuscita: ")) + Update.errorString();
      }
      break;

    case UPLOAD_FILE_ABORTED:
      if (chunked) break;  // die Webseite setzt an der erreichten Stelle fort
      Update.abort();
      updateError = TR("Upload abgebrochen", "Upload aborted", "Envoi interrompu", "Subida cancelada", "Caricamento interrotto");
      break;
  }
}

/// Antwort nach Abschluss des Uploads; bei Erfolg Neustart in die neue Firmware.
void handleUpdateDone() {
  if (chunked && updateError.isEmpty() && (chunkSkip || chunksPending)) {
    chunkMs = millis();
    JsonDocument doc;
    doc["ok"] = !chunkSkip;
    doc["next"] = chunkDone;  // hier geht es weiter
    sendJson(doc);
    return;
  }
  chunksPending = false;
  if (updateError.isEmpty() && Update.isFinished()) {
    ui::showUpdateProgress(100, TR("Update fertig – Neustart …", "Update done – restarting …", "Mise à jour terminée – redémarrage …", "Actualización lista – reiniciando …", "Aggiornamento completato – riavvio …"));
    sendOk(true, TR("Update erfolgreich – Gerät startet neu", "Update successful – device restarting", "Mise à jour réussie – redémarrage de l’appareil", "Actualización correcta – el dispositivo se reinicia", "Aggiornamento riuscito – il dispositivo si riavvia"));
    restartAtMs = millis() + 1000;
  } else {
    if (Update.isRunning()) Update.abort();
    Serial.printf("[update] Fehler: %s\n", updateError.c_str());
    ui::showUpdateProgress(-1, TR("Update fehlgeschlagen", "Update failed", "Échec de la mise à jour", "Error en la actualización", "Aggiornamento non riuscito"));
    sendOk(false, updateError.isEmpty() ? TR("Update unvollständig", "Update incomplete", "Mise à jour incomplète", "Actualización incompleta", "Aggiornamento incompleto") : updateError.c_str());
  }
}

// --- Profil-Slots --------------------------------------------------------------

/// Liest {"slot": n, ...} aus dem Body; -1 bei Fehler.
int slotFromBody(JsonDocument& in) {
  if (deserializeJson(in, server.arg("plain"))) return -1;
  const int slot = in["slot"] | -1;
  return (slot >= 0 && slot < (int)cfg::kProfileSlots) ? slot : -1;
}

void handleProfiles() {
  SlotSummary list[cfg::kProfileSlots];
  uint8_t active = 0;
  app().slots(list, active);
  const brewdb::Config bc = brewdb::config();
  const brewdb::Setup bd = bc.enabled && bc.key[0] ? brewdb::setup() : brewdb::Setup{};
  JsonDocument doc;
  doc["active"] = active;
  JsonArray setups = doc["setups"].to<JsonArray>();  // leer: ohne brewdb zählen nur die Plätze
  for (const brewdb::Gear& g : bd.setups) {
    JsonObject o = setups.add<JsonObject>();
    o["id"] = g.id;
    o["name"] = g.name;
    o["sub"] = g.sub;
    o["machineId"] = g.machineId;
    o["grinderId"] = g.grinderId;
    if (g.kindKnown) o["kind"] = kindCode(g.kind);
    o["online"] = g.setupRev || g.machineRev || g.grinderRev;  // Eingelerntes auf brewdb
  }
  JsonArray arr = doc["slots"].to<JsonArray>();
  for (const SlotSummary& s : list) {
    JsonObject o = arr.add<JsonObject>();
    const bool linked = bc.enabled && bc.key[0];
    o["setup"] = linked ? s.setupId : 0;
    if (linked && s.gear.machineId) {
      o["machineId"] = s.gear.machineId;
      o["machine"] = s.gear.machine;
    }
    if (linked && s.gear.grinderId) {
      o["grinderId"] = s.gear.grinderId;
      o["grinder"] = s.gear.grinder;
      o["grinderLinked"] = s.gear.grinderLinked;
    }
    o["name"] = s.name;
    o["stored"] = s.stored;
    o["kind"] = kindCode(s.kind);
    o["isDefault"] = s.isDefault;
    o["recordings"] = s.recordings;
    o["noise"] = s.noiseCount;
    o["grinders"] = s.grinderCount;
    o["quality"] = s.quality;
    if (linked) {
      static const char* const kStates[] = {"", "", "saved", "upload", "newer", "conflict"};  // soundsync::State
      o["sound"] = kStates[static_cast<uint8_t>(brewdb::soundState(&s - list))];
    }
  }
  sendJson(doc);
}

void handleProfileExport() {
  const int slot = server.arg("slot").toInt();
  String name, pump, grinders, noise, training;
  if (slot < 0 || slot >= (int)cfg::kProfileSlots || !app().exportSlot(slot, name, pump, grinders, noise, training)) {
    sendOk(false, TR("Export fehlgeschlagen", "Export failed", "Échec de l’export", "Error al exportar", "Esportazione non riuscita"));
    return;
  }
  // Version 2: jeder Teil einzeln (beim Import einzeln auswählbar)
  JsonDocument doc;
  doc["format"] = "coffeetimer-profile";
  doc["version"] = 2;
  doc["firmware"] = cfg::kFirmwareVersion;
  doc["name"] = name;
  doc["pump"] = pump;          // Pumpe + Einstellungen + Profilname
  doc["grinders"] = grinders;  // Mühlen
  doc["noise"] = noise;        // Störgeräusche
  doc["training"] = training;  // KI-Trainingsdaten (Klangbilder)
  // In einen eigenen Puffer statt in einen String: Arduino-ESP32 2.x schneidet
  // beim Vergrößern eines Strings dessen Länge auf 16 Bit ab (String::changeBuffer) –
  // der Export (~100 kB) würde ab 64 kB von vorne überschrieben.
  const size_t len = measureJson(doc);
  std::unique_ptr<char[]> out(new (std::nothrow) char[len + 1]);  // > 4 kB -> PSRAM
  if (!out) return sendOk(false, TR("Export fehlgeschlagen (Speicher)", "Export failed (memory)", "Échec de l’export (mémoire)", "Error al exportar (memoria)", "Esportazione non riuscita (memoria)"));
  serializeJson(doc, out.get(), len + 1);
  // Dateiname ohne Sonderzeichen
  String file = name;
  for (size_t i = 0; i < file.length(); ++i) {
    if (!isalnum(static_cast<unsigned char>(file[i]))) file.setCharAt(i, '_');
  }
  server.sendHeader("Content-Disposition", "attachment; filename=\"coffeetimer-" + file + ".json\"");
  server.setContentLength(len);
  server.send(200, "application/json", "");  // nur Kopfzeilen
  server.sendContent(out.get(), len);
}

/// Gespeicherte Bezüge von der SD-Karte, der neueste zuerst (?first=0&count=30).
void handleSdShots() {
  constexpr size_t kMax = 50;
  const size_t first = static_cast<size_t>(std::max(0L, server.arg("first").toInt()));
  size_t want = server.hasArg("count") ? static_cast<size_t>(std::max(1L, server.arg("count").toInt())) : 30;
  want = std::min(want, kMax);
  std::unique_ptr<shotlog::Entry[]> e(new (std::nothrow) shotlog::Entry[want]);
  if (!e) return sendOk(false, TR("Zu wenig Speicher", "Not enough memory", "Mémoire insuffisante", "Memoria insuficiente", "Memoria insufficiente"));
  JsonDocument doc;
  doc["available"] = shotlog::check();
  doc["total"] = shotlog::count();
  doc["first"] = first;
  const size_t n = shotlog::list(first, e.get(), want);
  JsonArray arr = doc["shots"].to<JsonArray>();
  for (size_t i = 0; i < n; ++i) {
    const shotlog::Entry& x = e[i];
    JsonObject o = arr.add<JsonObject>();
    o["time"] = x.stamp;
    if (!isnan(x.durationS)) o["s"] = x.durationS;
    if (!isnan(x.doseG)) o["dose"] = x.doseG;
    if (!isnan(x.yieldG)) o["g"] = x.yieldG;
    if (!isnan(x.grindS)) o["grind"] = x.grindS;
    if (!isnan(x.coffeeTemp)) o["temp"] = x.coffeeTemp;
    o["profile"] = x.profile;
    o["machine"] = x.machine;
    o["fromMachine"] = x.fromMachine;
    o["kind"] = kindCode(x.kind);
    o["file"] = x.curve;
  }
  sendJson(doc);
}

/// Datei von der SD-Karte (?name=bezuege.csv oder kurven/….csv, &dl=1 zum Herunterladen).
void handleSdFile() {
  const String name = server.arg("name");
  fs::File f = shotlog::openFile(name.c_str());
  if (!f) {
    server.send(404, "text/plain", TR("Nicht gefunden", "Not found", "Introuvable", "No encontrado", "Non trovato"));
    return;
  }
  if (server.arg("dl") == "1") {
    const int slash = name.lastIndexOf('/');
    server.sendHeader("Content-Disposition", "attachment; filename=\"" + name.substring(slash + 1) + "\"");
  }
  server.sendHeader("Cache-Control", "no-store");
  server.streamFile(f, "text/csv; charset=utf-8");
  f.close();
}

void handleWifi() {
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain"))) {
    sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    return;
  }
  if (in["forget"].is<const char*>()) {  // gilt sofort, ohne Neustart
    const String ssid = in["forget"].as<String>();
    if (ssid.length()) net::forgetNetwork(ssid);
    return sendOk(ssid.length() > 0, TR("WLAN vergessen", "Wi-Fi forgotten", "Wi-Fi oublié", "Wi-Fi olvidada", "Wi-Fi dimenticato"));
  }
  WifiSettings w;
  w.ssid = in["ssid"] | "";
  w.password = in["password"] | "";
  w.ssid.trim();
  if (w.ssid.isEmpty()) settings::forgetNetwork("");
  else settings::saveNetwork(w);
  sendOk(true, w.ssid.isEmpty() ? TR("WLAN gelöscht – Neustart im AP-Modus", "Wi-Fi deleted – restarting in AP mode", "Wi-Fi supprimé – redémarrage en mode AP", "Wi-Fi borrado – reiniciando en modo AP", "Wi-Fi eliminato – riavvio in modalità AP")
                                : TR("Gespeichert – Gerät startet neu", "Saved – device restarting", "Enregistré – redémarrage de l’appareil", "Guardado – el dispositivo se reinicia", "Salvato – il dispositivo si riavvia"));
  restartAtMs = millis() + 1000;
}

}  // namespace

namespace web {

void begin() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/settings", HTTP_GET, handleGetSettings);
  server.on("/api/settings", HTTP_POST, handlePostSettings);

  server.on("/api/teach/start", HTTP_POST, [] {
    // Body {"mode": "pump" | "noise" | "grinder"}
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const bool ok = app().cmdStartTeach(TeachController::modeFromName(in["mode"] | "pump"));
    sendOk(ok, ok ? "" : TR("Beim geführten Brühen gibt es nichts einzulernen", "Guided brewing needs no teaching", "Rien à apprendre pour la préparation guidée", "La preparación guiada no necesita aprendizaje", "La preparazione guidata non richiede apprendimento"));
  });
  // Geführtes Brühen: die Aktionstaste, Body {"button": n} wie zuletzt in guide.buttonId
  server.on("/api/brew/button", HTTP_POST, [] {
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const int n = in["button"] | -1;
    if (n < 0 || n > static_cast<int>(filter::Button::Restart)) return sendOk(false, TR("Ungültige Werte", "Invalid values", "Valeurs invalides", "Valores no válidos", "Valori non validi"));
    const filter::Button b = static_cast<filter::Button>(n);
    const bool ok = app().cmdFilterButton(b);
    if (ok && b == filter::Button::Restart) recorder::clear();
    sendOk(ok, ok ? "" : TR("Hat sich gerade geändert, bitte noch einmal", "It just changed, please try again", "Vient de changer, réessaie", "Acaba de cambiar, inténtalo de nuevo", "È appena cambiato, riprova"));
  });
  server.on("/api/brew/setup", HTTP_POST, handleBrewSetup);
  // Profil-Slots
  server.on("/api/profiles", HTTP_GET, handleProfiles);
  server.on("/api/profiles/export", HTTP_GET, handleProfileExport);
  // Klartext eines Profils (zum Ansehen im Browser)
  server.on("/api/profiles/text", HTTP_GET, [] {
    String text;
    if (!app().slotText(server.arg("slot").toInt(), text)) return sendOk(false, TR("Dieses Setup gibt es nicht", "This setup does not exist", "Ce setup n’existe pas", "Este setup no existe", "Questo setup non esiste"));
    server.send(200, "text/plain; charset=utf-8", text);
  });
  server.on("/api/profiles/select", HTTP_POST, [] {
    JsonDocument in;
    const int slot = slotFromBody(in);
    if (slot < 0) return sendOk(false, TR("Ungültiger Slot", "Invalid slot", "Emplacement invalide", "Espacio no válido", "Slot non valido"));
    app().cmdSelectSlot(slot);
    sendOk(true, TR("Setup gewechselt", "Setup changed", "Setup changé", "Setup cambiado", "Setup cambiato"));
  });
  server.on("/api/profiles/rename", HTTP_POST, [] {
    JsonDocument in;
    const int slot = slotFromBody(in);
    const bool ok = slot >= 0 && app().cmdRenameSlot(slot, in["name"] | "");
    sendOk(ok, ok ? TR("Umbenannt", "Renamed", "Renommé", "Renombrado", "Rinominato") : TR("Umbenennen fehlgeschlagen", "Renaming failed", "Échec du renommage", "Error al renombrar", "Rinomina non riuscita"));
  });
  server.on("/api/profiles/delete", HTTP_POST, [] {
    JsonDocument in;
    const int slot = slotFromBody(in);
    const bool ok = slot >= 0 && app().cmdDeleteSlot(slot);
    sendOk(ok, ok ? TR("Aufnahmen gelöscht", "Recordings deleted", "Enregistrements supprimés", "Grabaciones borradas", "Registrazioni eliminate") : TR("Löschen fehlgeschlagen", "Deleting failed", "Échec de la suppression", "Error al borrar", "Eliminazione non riuscita"));
  });
  // Aufnahmen einer Maschine oder Mühle in allen Setups löschen: {"id": n, "grinder": bool}
  server.on("/api/gear/forget", HTTP_POST, [] {
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const bool ok = app().cmdForgetGear(in["id"] | 0u, in["grinder"] | false);
    sendOk(ok, ok ? TR("Aufnahmen gelöscht", "Recordings deleted", "Enregistrements supprimés", "Grabaciones borradas", "Registrazioni eliminate") : TR("Löschen fehlgeschlagen", "Deleting failed", "Échec de la suppression", "Error al borrar", "Eliminazione non riuscita"));
  });
  // Gelernte Mühle dem aktiven Setup zuordnen: {"index": n}
  server.on("/api/grinders/link", HTTP_POST, [] {
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const bool ok = app().cmdLinkGrinder(in["index"] | 255);
    sendOk(ok, ok ? TR("Mühle zugeordnet", "Grinder assigned", "Moulin associé", "Molino asignado", "Macinino assegnato") : TR("Speichern fehlgeschlagen", "Saving failed", "Échec de l’enregistrement", "Error al guardar", "Salvataggio non riuscito"));
  });
  server.on("/api/profiles/import", HTTP_POST, [] {
    // Body {"slot": n, "parts": ["pump","grinders","noise"], "pump": "...", "grinders": "...",
    //       "noise": "...", "training": "...", "withTraining": bool}
    JsonDocument in;
    const int slot = slotFromBody(in);
    uint8_t parts = 0;
    for (JsonVariant p : in["parts"].as<JsonArray>()) {
      const String name = p.as<String>();
      if (name == "pump") parts |= settings::kPartPump;
      if (name == "grinders") parts |= settings::kPartGrinders;
      if (name == "noise") parts |= settings::kPartNoise;
    }
    if (!parts) return sendOk(false, TR("Nichts zum Importieren ausgewählt", "Nothing selected to import", "Rien de sélectionné à importer", "Nada seleccionado para importar", "Niente selezionato da importare"));
    const bool ok = slot >= 0 && app().cmdImportSlot(slot, parts, in["pump"] | "", in["grinders"] | "",
                                                   in["noise"] | "",
                                                   in["withTraining"] | false ? (in["training"] | "") : "");
    sendOk(ok, ok ? TR("Import abgeschlossen", "Import complete", "Import terminé", "Importación completada", "Importazione completata") : TR("Import fehlgeschlagen (Datei ungültig oder andere Version)", "Import failed (invalid file or other version)", "Échec de l’import (fichier invalide ou autre version)", "Error al importar (archivo no válido u otra versión)", "Importazione non riuscita (file non valido o altra versione)"));
  });
  // Einzelnes Störgeräusch löschen, Body {"index": n}
  server.on("/api/noise/delete", HTTP_POST, [] {
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const bool ok = app().cmdDeleteNoise(in["index"] | 255);
    sendOk(ok, ok ? TR("Störgeräusch gelöscht", "Noise deleted", "Bruit supprimé", "Ruido borrado", "Rumore eliminato") : TR("Löschen fehlgeschlagen", "Deleting failed", "Échec de la suppression", "Error al borrar", "Eliminazione non riuscita"));
  });
  // Waage: Einstellungen und Tara
  server.on("/api/scale", HTTP_POST, [] {
    JsonDocument in;
    if (deserializeJson(in, server.arg("plain"))) return sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    scale::Config c = scale::config();
    c.enabled = in["enabled"] | c.enabled;
    c.autoTare = in["autoTare"] | c.autoTare;
    c.syncTimer = in["syncTimer"] | c.syncTimer;
    c.grindTare = in["grindTare"] | c.grindTare;
    c.portafilterG = in["portafilterG"] | c.portafilterG;
    scale::setConfig(c);
    sendOk(true, c.enabled ? TR("Waage gespeichert – suche Waage …", "Scale saved – searching for scale …", "Balance enregistrée – recherche …", "Báscula guardada – buscando …", "Bilancia salvata – ricerca …") : TR("Waage deaktiviert", "Scale disabled", "Balance désactivée", "Báscula desactivada", "Bilancia disattivata"));
  });
  server.on("/api/scale/portafilter", HTTP_POST, [] {
    if (!scale::connected()) return sendOk(false, TR("Waage nicht verbunden", "Scale not connected", "Balance non connectée", "Báscula no conectada", "Bilancia non collegata"));
    if (!scale::learnPortafilter()) return sendOk(false, TR("Leeren Siebträger auflegen und ruhig liegen lassen", "Place the empty portafilter and keep it still", "Poser le porte-filtre vide sans le bouger", "Coloca el portafiltro vacío y déjalo quieto", "Appoggia il portafiltro vuoto e lascialo fermo"));
    char msg[48];
    snprintf(msg, sizeof(msg), TR("Siebträger: %.1f g", "Portafilter: %.1f g", "Porte-filtre : %.1f g", "Portafiltro: %.1f g", "Portafiltro: %.1f g"), scale::config().portafilterG);
    sendOk(true, msg);
  });
  // Mühlen: löschen {"index": n} bzw. umbenennen {"index": n, "name": "..."}
  server.on("/api/grinders/delete", HTTP_POST, [] {
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const bool ok = app().cmdDeleteGrinder(in["index"] | 255);
    sendOk(ok, ok ? TR("Mühle gelöscht", "Grinder deleted", "Moulin supprimé", "Molino borrado", "Macinino eliminato") : TR("Löschen fehlgeschlagen", "Deleting failed", "Échec de la suppression", "Error al borrar", "Eliminazione non riuscita"));
  });
  server.on("/api/grinders/rename", HTTP_POST, [] {
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const bool ok = app().cmdRenameGrinder(in["index"] | 255, in["name"] | "");
    sendOk(ok, ok ? TR("Umbenannt", "Renamed", "Renommé", "Renombrado", "Rinominato") : TR("Umbenennen fehlgeschlagen", "Renaming failed", "Échec du renommage", "Error al renombrar", "Rinomina non riuscita"));
  });
  // Waagen suchen / koppeln: Body {"addr": "...", "name": "..."}
  server.on("/api/scale/search", HTTP_POST, [] {
    if (!scale::config().enabled) return sendOk(false, TR("Waage zuerst einschalten", "Enable the scale first", "Activer d’abord la balance", "Activa primero la báscula", "Attiva prima la bilancia"));
    scale::startSearch();
    sendOk(true, TR("Suche läuft (ca. 5 s) …", "Searching (approx. 5 s) …", "Recherche (env. 5 s) …", "Buscando (aprox. 5 s) …", "Ricerca (circa 5 s) …"));
  });
  server.on("/api/scale/bind", HTTP_POST, [] {
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const char* addr = in["addr"] | "";
    if (strlen(addr) < 11) return sendOk(false, TR("Ungültige Adresse", "Invalid address", "Adresse invalide", "Dirección no válida", "Indirizzo non valido"));
    scale::bind(addr, in["name"] | "");
    sendOk(true, TR("Waage gekoppelt – es wird nur noch mit ihr verbunden", "Scale paired – only this one will be used", "Balance appairée – seule celle-ci sera utilisée", "Báscula emparejada – solo se usará esta", "Bilancia associata – verrà usata solo questa"));
  });
  server.on("/api/scale/unbind", HTTP_POST, [] {
    scale::unbind();
    sendOk(true, TR("Kopplung gelöst – erste passende Waage wird verwendet", "Unpaired – the first matching scale will be used", "Dissociée – la première balance compatible sera utilisée", "Desvinculada – se usará la primera báscula compatible", "Scollegata – verrà usata la prima bilancia compatibile"));
  });
  server.on("/api/scale/timer-reset", HTTP_POST, [] {
    if (!scale::connected()) return sendOk(false, TR("Waage nicht verbunden", "Scale not connected", "Balance non connectée", "Báscula no conectada", "Bilancia non collegata"));
    scale::timerStop();
    scale::timerReset();
    sendOk(true, TR("Waagen-Zeit auf 0", "Scale time reset", "Temps de la balance à 0", "Tiempo de báscula a 0", "Tempo bilancia azzerato"));
  });
  server.on("/api/scale/tare", HTTP_POST, [] {
    if (!scale::connected()) return sendOk(false, TR("Waage nicht verbunden", "Scale not connected", "Balance non connectée", "Báscula no conectada", "Bilancia non collegata"));
    if (!app().cmdTare()) return sendOk(false, TR("Beim Brühen wird nicht tariert", "No taring while brewing", "Pas de tarage pendant la préparation", "No se tara durante la preparación", "Nessuna tara durante la preparazione"));
    sendOk(true, TR("Tariert", "Tared", "Tarée", "Tarada", "Tarata"));
  });
  // Kaffeemaschine: Einstellungen {"enabled", "shotSource", "cloudUser", "cloudPass"}
  server.on("/api/machine", HTTP_POST, [] {
    JsonDocument in;
    if (deserializeJson(in, server.arg("plain"))) return sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    machine::Config c = machine::config();
    c.enabled = in["enabled"] | c.enabled;
    c.shotSource = in["shotSource"] | c.shotSource;
    if (in["cloudUser"].is<const char*>()) {
      String u = in["cloudUser"].as<String>();
      u.trim();
      if (u.length() >= sizeof(c.cloudUser)) return sendOk(false, TR("E-Mail zu lang", "Email too long", "E-mail trop long", "Correo demasiado largo", "E-mail troppo lunga"));
      strlcpy(c.cloudUser, u.c_str(), sizeof(c.cloudUser));
      if (u.isEmpty()) c.cloudPass[0] = '\0';  // Konto entfernen
    }
    if (in["cloudPass"].is<const char*>() && c.cloudUser[0]) {
      const char* p = in["cloudPass"];
      if (strlen(p) >= sizeof(c.cloudPass)) return sendOk(false, TR("Passwort zu lang", "Password too long", "Mot de passe trop long", "Contraseña demasiado larga", "Password troppo lunga"));
      strlcpy(c.cloudPass, p, sizeof(c.cloudPass));
    }
    machine::setConfig(c);
    sendOk(true, !c.enabled ? TR("Maschine deaktiviert", "Machine disabled", "Machine désactivée", "Máquina desactivada", "Macchina disattivata")
                 : c.token[0] ? TR("Gespeichert – verbinde mit der Maschine …", "Saved – connecting to the machine …", "Enregistré – connexion à la machine …", "Guardado – conectando con la máquina …", "Salvato – connessione alla macchina …")
                              : TR("Gespeichert – Token fehlt noch", "Saved – token still missing", "Enregistré – jeton encore manquant", "Guardado – aún falta el token", "Salvato – manca ancora il token"));
  });
  server.on("/api/machine/search", HTTP_POST, [] {
    if (!machine::config().enabled) return sendOk(false, TR("Maschine zuerst einschalten", "Enable the machine first", "Activer d’abord la machine", "Activa primero la máquina", "Attiva prima la macchina"));
    machine::startSearch();
    sendOk(true, TR("Suche läuft (ca. 5 s) …", "Searching (approx. 5 s) …", "Recherche (env. 5 s) …", "Buscando (aprox. 5 s) …", "Ricerca (circa 5 s) …"));
  });
  server.on("/api/machine/bind", HTTP_POST, [] {
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const char* addr = in["addr"] | "";
    if (strlen(addr) < 11) return sendOk(false, TR("Ungültige Adresse", "Invalid address", "Adresse invalide", "Dirección no válida", "Indirizzo non valido"));
    machine::bind(addr, in["name"] | "");
    sendOk(true, TR("Maschine gekoppelt", "Machine paired", "Machine appairée", "Máquina emparejada", "Macchina associata"));
  });
  server.on("/api/machine/unbind", HTTP_POST, [] {
    machine::unbind();
    sendOk(true, TR("Kopplung gelöst – erste passende Maschine wird verwendet", "Unpaired – the first matching machine will be used", "Dissociée – la première machine compatible sera utilisée", "Desvinculada – se usará la primera máquina compatible", "Scollegata – verrà usata la prima macchina compatibile"));
  });
  server.on("/api/machine/forget", HTTP_POST, [] {
    machine::forget();
    sendOk(true, TR("Maschine vergessen", "Machine forgotten", "Machine oubliée", "Máquina olvidada", "Macchina dimenticata"));
  });
  server.on("/api/machine/cloud-token", HTTP_POST, [] {
    const machine::Config c = machine::config();
    if (!c.enabled) return sendOk(false, TR("Maschine zuerst einschalten", "Enable the machine first", "Activer d’abord la machine", "Activa primero la máquina", "Attiva prima la macchina"));
    if (!c.cloudUser[0] || !c.cloudPass[0]) return sendOk(false, TR("Zuerst E-Mail und Passwort eintragen und übernehmen", "Enter and apply email and password first", "Saisir et valider d’abord e-mail et mot de passe", "Introduce y aplica primero correo y contraseña", "Inserisci e applica prima e-mail e password"));
    machine::fetchCloudToken();
    sendOk(true, TR("Token wird aus der La-Marzocco-Cloud geholt …", "Fetching token from the La Marzocco cloud …", "Récupération du jeton dans le cloud La Marzocco …", "Obteniendo token de la nube La Marzocco …", "Recupero token dal cloud La Marzocco …"));
  });
  // Rückspülen: Reinigungsprogramm über die Cloud starten (nicht per Bluetooth möglich)
  server.on("/api/machine/backflush", HTTP_POST, [] {
    const machine::Config c = machine::config();
    if (!c.enabled) return sendOk(false, TR("Maschine zuerst einschalten", "Enable the machine first", "Activer d’abord la machine", "Activa primero la máquina", "Attiva prima la macchina"));
    if (!c.cloudUser[0] || !c.cloudPass[0]) return sendOk(false, TR("Rückspülen geht nur über die Cloud – zuerst das Konto eintragen", "Backflush only works via the cloud – enter the account first", "Le rétrolavage passe par le cloud – saisir d’abord le compte", "El retrolavado solo funciona por la nube – introduce la cuenta", "Il controlavaggio funziona solo via cloud – inserisci l’account"));
    machine::startBackflush();
    sendOk(true, TR("Rückspülen wird über die Cloud gestartet …", "Starting backflush via the cloud …", "Lancement du rétrolavage via le cloud …", "Iniciando retrolavado por la nube …", "Avvio controlavaggio via cloud …"));
  });
  // Steuerung: {"on": bool} bzw. {"value": x} / {"level": n} / {"enabled", "minutes", "afterBrew"}
  server.on("/api/machine/power", HTTP_POST, [] {
    if (!machine::connected()) return sendOk(false, TR("Maschine nicht verbunden", "Machine not connected", "Machine non connectée", "Máquina no conectada", "Macchina non collegata"));
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    machine::setPower(in["on"] | false);
    sendOk(true, TR("Befehl gesendet", "Command sent", "Commande envoyée", "Orden enviada", "Comando inviato"));
  });
  server.on("/api/machine/steam", HTTP_POST, [] {
    if (!machine::connected()) return sendOk(false, TR("Maschine nicht verbunden", "Machine not connected", "Machine non connectée", "Máquina no conectada", "Macchina non collegata"));
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    machine::setSteam(in["on"] | false);
    sendOk(true, TR("Befehl gesendet", "Command sent", "Commande envoyée", "Orden enviada", "Comando inviato"));
  });
  server.on("/api/machine/coffee-temp", HTTP_POST, [] {
    if (!machine::connected()) return sendOk(false, TR("Maschine nicht verbunden", "Machine not connected", "Machine non connectée", "Máquina no conectada", "Macchina non collegata"));
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const float v = in["value"] | 0.0f;
    if (v < machine::kCoffeeTempMin || v > machine::kCoffeeTempMax) return sendOk(false, "Temperatur 80–100 °C");
    machine::setCoffeeTemp(v);
    sendOk(true, TR("Befehl gesendet", "Command sent", "Commande envoyée", "Orden enviada", "Comando inviato"));
  });
  server.on("/api/machine/steam-level", HTTP_POST, [] {
    if (!machine::connected()) return sendOk(false, TR("Maschine nicht verbunden", "Machine not connected", "Machine non connectée", "Máquina no conectada", "Macchina non collegata"));
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const int level = in["level"] | 0;
    if (level < 1 || level > 3) return sendOk(false, "Dampfstufe 1–3");
    machine::setSteamLevel(level);
    sendOk(true, TR("Befehl gesendet", "Command sent", "Commande envoyée", "Orden enviada", "Comando inviato"));
  });
  server.on("/api/machine/standby", HTTP_POST, [] {
    if (!machine::connected()) return sendOk(false, TR("Maschine nicht verbunden", "Machine not connected", "Machine non connectée", "Máquina no conectada", "Macchina non collegata"));
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    machine::setStandby(in["enabled"] | false, in["minutes"] | 30, in["afterBrew"] | true);
    sendOk(true, TR("Befehl gesendet", "Command sent", "Commande envoyée", "Orden enviada", "Comando inviato"));
  });
  // Erkennungsquelle: Body {"mode": 0|1|2, "thresholdDb": x}
  // opencoffeelab.com: {"enabled", "key"}; leerer Schlüssel = entfernen, fehlender = behalten
  server.on("/api/brewdb", HTTP_POST, [] {
    JsonDocument in;
    if (deserializeJson(in, server.arg("plain"))) return sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    brewdb::Config c = brewdb::config();
    c.enabled = in["enabled"] | c.enabled;
    if (in["key"].is<const char*>()) {
      String k = in["key"].as<String>();
      k.trim();
      if (k.length() && !brewdb::validKey(k.c_str())) {
        return sendOk(false, TR("Das ist kein Schlüssel von Open Coffee Lab (er beginnt mit bdb_)", "This is not a Open Coffee Lab key (it starts with bdb_)", "Ce n’est pas une clé Open Coffee Lab (elle commence par bdb_)", "No es una clave de Open Coffee Lab (empieza por bdb_)", "Non è una chiave Open Coffee Lab (inizia con bdb_)"));
      }
      strlcpy(c.key, k.c_str(), sizeof(c.key));
    }
    if (!c.key[0]) c.enabled = false;
    brewdb::setConfig(c);
    if (c.enabled) brewdb::test();
    sendOk(true, c.enabled ? TR("Gespeichert – Verbindung wird geprüft …", "Saved – checking the connection …", "Enregistré – vérification de la connexion …", "Guardado – comprobando la conexión …", "Salvato – verifica della connessione …")
                           : TR("Open Coffee Lab ausgeschaltet", "Open Coffee Lab switched off", "Open Coffee Lab désactivé", "Open Coffee Lab desactivado", "Open Coffee Lab disattivato"));
  });
  // Auswahl von brewdb: {"load": "recipes"}, {"search": "Text"}, {"recipe": id}, {"coffee": id}, {"setup": id, "slot": n} (slot ab 0: diesen Platz dafür leeren),
  // {"loadSounds": Setup}, {"saveSounds": Setup}, {"grind": "14"},
  // {"grindTime": 8.5} (0 = keine), {"saveGrind": true}, {"refresh": true}
  server.on("/api/brewdb/setup", HTTP_POST, [] {
    JsonDocument in;
    if (deserializeJson(in, server.arg("plain"))) return sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    brewdb::keepWarm();
    bool ok = false;
    if (in["refresh"] | false) {
      brewdb::refresh();
      ok = true;
    } else if (in["saveGrind"] | false) ok = brewdb::saveGrind();
    else if (in["load"].is<const char*>()) ok = brewdb::loadRecipes();
    else if (in["search"].is<const char*>()) ok = brewdb::searchCoffees(in["search"].as<String>().substring(0, 60));
    else if (in["recipe"].is<uint32_t>()) ok = brewdb::chooseRecipe(in["recipe"]);
    else if (in["coffee"].is<uint32_t>()) ok = brewdb::chooseCoffee(in["coffee"]);
    else if (in["setup"].is<uint32_t>()) {
      const brewdb::SetupChoice r = brewdb::chooseSetup(in["setup"], in["slot"] | -1);
      if (r == brewdb::SetupChoice::Full) return sendOk(false, TR("Alle Plätze sind belegt, bitte zuerst ein Setup löschen", "All slots are in use, please delete a setup first", "Tous les emplacements sont pris, supprime d’abord un setup", "Todos los espacios están ocupados, borra primero un setup", "Tutti gli slot sono occupati, elimina prima un setup"));
      ok = r != brewdb::SetupChoice::Busy;
    } else if (in["loadSounds"].is<uint32_t>()) ok = brewdb::loadSounds(in["loadSounds"]);
    else if (in["saveSounds"].is<uint32_t>()) ok = brewdb::saveSounds(in["saveSounds"]);
    else if (in["grind"].is<const char*>()) ok = brewdb::setGrind(in["grind"].as<String>());
    else if (in["grindTime"].is<float>()) {
      const float t = in["grindTime"];
      ok = t <= 600.0f && brewdb::setGrindTime(t > 0.0f ? t : NAN);
    }
    sendOk(ok, ok ? "" : TR("Open Coffee Lab ist gerade nicht bereit, bitte noch einmal versuchen", "Open Coffee Lab is not ready right now, please try again", "Open Coffee Lab n’est pas prêt, réessaie", "Open Coffee Lab no está listo, inténtalo de nuevo", "Open Coffee Lab non è pronto, riprova"));
  });
  // Ergebnis von "load" bzw. "search"
  server.on("/api/brewdb/choices", HTTP_GET, [] {
    const brewdb::ChoiceList l = brewdb::choices();
    JsonDocument doc;
    doc["kind"] = l.kind == brewdb::ListKind::Recipes ? "recipe" : "coffee";
    doc["loading"] = l.loading;
    doc["seq"] = l.seq;
    JsonArray arr = doc["items"].to<JsonArray>();
    for (const brewdb::Choice& c : l.items) {
      JsonObject o = arr.add<JsonObject>();
      o["id"] = c.id;
      o["title"] = c.title;
      o["sub"] = c.sub;
      if (c.coffee.length()) o["coffee"] = c.coffee;
      if (c.coffeeId) o["coffeeId"] = c.coffeeId;
      if (c.basket.length()) o["basket"] = c.basket;
      if (!isnan(c.doseG)) o["dose"] = c.doseG;
      if (!isnan(c.yieldG)) o["yield"] = c.yieldG;
      if (!isnan(c.timeS)) o["time"] = c.timeS;
    }
    sendJson(doc);
  });
  // Bezüge der SD-Karte hochladen: {} = starten, {"stop": true} = anhalten
  server.on("/api/brewdb/import", HTTP_POST, [] {
    JsonDocument in;
    if (deserializeJson(in, server.arg("plain"))) return sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    if (in["stop"] | false) {
      brewdb::stopImport();
      return sendOk(true, TR("Hochladen angehalten", "Upload stopped", "Envoi arrêté", "Subida detenida", "Caricamento interrotto"));
    }
    if (!brewdb::startImport()) return sendOk(false, TR("Keine Bezüge auf der SD-Karte oder Open Coffee Lab ausgeschaltet", "No shots on the SD card or Open Coffee Lab is switched off", "Aucune extraction sur la carte SD ou Open Coffee Lab désactivé", "Sin extracciones en la tarjeta SD o Open Coffee Lab desactivado", "Nessuna erogazione sulla scheda SD o Open Coffee Lab disattivato"));
    sendOk(true, TR("Bezüge werden hochgeladen …", "Uploading shots …", "Envoi des extractions …", "Subiendo extracciones …", "Caricamento delle erogazioni …"));
  });
  server.on("/api/vibration", HTTP_POST, [] {
    JsonDocument in;
    if (deserializeJson(in, server.arg("plain"))) return sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    vibration::Config c = vibration::config();
    c.mode = static_cast<vibration::Mode>(in["mode"] | static_cast<int>(c.mode));
    c.thresholdDb = in["thresholdDb"] | c.thresholdDb;
    app().cmdSetVibration(c);
    sendOk(true, (String("Erkennung: ") + vibration::modeName(vibration::config().mode)).c_str());
  });
  server.on("/api/mic", HTTP_POST, [] {
    JsonDocument in;
    if (deserializeJson(in, server.arg("plain"))) return sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    app().cmdSetMicGain(in["gain"] | cfg::kMicGainDefault);
    sendOk(true, TR("Mikrofon-Verstärkung gesetzt", "Microphone gain set", "Gain du micro réglé", "Ganancia del micrófono ajustada", "Guadagno microfono impostato"));
  });
  server.on("/api/display", HTTP_POST, [] {
    // Body {"offMin": 0 | 1 | 2 | 5 | 10 | 30}  (0 = nie dimmen)
    JsonDocument in;
    if (deserializeJson(in, server.arg("plain"))) return sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    ui::setScreenOffMin(in["offMin"] | ui::screenOffMin());
    sendOk(true, ui::screenOffMin() ? TR("Energiesparen gespeichert", "Power saving saved", "Économie d’énergie enregistrée", "Ahorro de energía guardado", "Risparmio energetico salvato") : TR("Display bleibt immer an", "Display stays on", "L’écran reste allumé", "La pantalla queda encendida", "Il display resta acceso"));
  });

  server.on("/api/lang", HTTP_POST, [] {
    // Body {"lang": "de" | "en" | "fr" | "es" | "it"}
    JsonDocument in;
    if (deserializeJson(in, server.arg("plain"))) return sendOk(false, TR("Ungültiges JSON", "Invalid JSON", "JSON invalide", "JSON no válido", "JSON non valido"));
    i18n::setLang(i18n::fromCode(in["lang"] | "de"));
    sendOk(true);
  });

  server.on("/api/diag", HTTP_GET, [] {
    String text;
    app().diagnosticsText(text);
    server.send(200, "text/plain; charset=utf-8", text);
  });
  server.on("/api/noise/clear", HTTP_POST, [] { app().cmdClearNoise(); sendOk(true, TR("Störgeräusche gelöscht", "Noises deleted", "Bruits supprimés", "Ruidos borrados", "Rumori eliminati")); });
  server.on("/api/teach/cancel", HTTP_POST, [] { app().cmdCancelTeach(); sendOk(); });
  server.on("/api/teach/finish", HTTP_POST, [] { app().cmdFinishTeach(); sendOk(); });
  server.on("/api/teach/save", HTTP_POST, [] {
    // Body {"mode": "replace" | "add"}
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const bool add = strcmp(in["mode"] | "replace", "add") == 0;
    String note;
    const bool ok = app().cmdSaveTeach(add, &note);
    sendOk(ok, ok ? note.c_str() : TR("Ergebnis fehlerhaft – nicht speicherbar", "Result faulty – cannot be saved", "Résultat erroné – impossible d’enregistrer", "Resultado erróneo – no se puede guardar", "Risultato errato – non salvabile"));
  });
  server.on("/api/timer/reset", HTTP_POST, [] { app().cmdResetTimer(); sendOk(); });
  server.on("/api/history/clear", HTTP_POST, [] { app().cmdClearHistory(); sendOk(); });
  server.on("/api/wifi", HTTP_POST, handleWifi);
  server.on("/api/sd/shots", HTTP_GET, handleSdShots);
  // Einen Bezug von der SD-Karte löschen, Body {"file": "kurven/….csv"}
  server.on("/api/sd/delete", HTTP_POST, [] {
    JsonDocument in;
    deserializeJson(in, server.arg("plain"));
    const bool ok = app().cmdDeleteShot(in["file"] | "");
    sendOk(ok, ok ? TR("Bezug gelöscht", "Shot deleted", "Extraction supprimée", "Extracción borrada", "Erogazione eliminata")
                  : TR("Löschen gerade nicht möglich", "Cannot delete right now", "Suppression impossible pour l’instant", "No se puede borrar ahora", "Eliminazione non possibile ora"));
  });
  server.on("/api/sd/file", HTTP_GET, handleSdFile);
  server.on("/api/firmware/check", HTTP_POST, [] {
    if (!fwupdate::check()) sendOk(false, TR("Kein WLAN", "No Wi-Fi", "Pas de Wi-Fi", "Sin Wi-Fi", "Nessun Wi-Fi"));
    else sendOk();
  });
  server.on("/api/firmware/install", HTTP_POST, [] {
    const char* reason = fwupdate::install();
    if (reason) sendOk(false, reason);
    else sendOk(true, TR("Update wird geladen. Das Gerät ist dabei nicht erreichbar und startet danach neu.", "Downloading the update. The device is unreachable meanwhile and restarts afterwards.", "Téléchargement de la mise à jour. L’appareil est injoignable pendant ce temps, puis redémarre.", "Descargando la actualización. El dispositivo no responde mientras tanto y luego se reinicia.", "Download dell’aggiornamento. Il dispositivo non è raggiungibile nel frattempo, poi si riavvia."));
  });
  server.on("/api/update", HTTP_POST, handleUpdateDone, handleUpdateUpload);

  // Dateigröße wird vom Browser als Header mitgeschickt (für die Fortschrittsanzeige).
  static const char* headers[] = {"X-File-Size", "X-File-Offset"};
  server.collectHeaders(headers, 2);

  server.onNotFound([] { server.send(404, "text/plain", TR("Nicht gefunden", "Not found", "Introuvable", "No encontrado", "Non trovato")); });
  server.begin();
}

void loop() {
  server.handleClient();
  // Zwischen den Stücken eines Uploads nicht zurückkehren: Die Oberfläche übermalte den Fortschritt
  while (chunksPending) {
    if (millis() - chunkMs >= kChunkTimeoutMs) {
      chunksPending = false;
      Update.abort();
      Serial.println("[update] Upload abgebrochen");
      ui::showUpdateProgress(-1, TR("Update fehlgeschlagen", "Update failed", "Échec de la mise à jour", "Error en la actualización", "Aggiornamento non riuscito"));
      break;
    }
    server.handleClient();
    delay(1);
  }
  if (restartAtMs && static_cast<int32_t>(millis() - restartAtMs) >= 0) {
    ESP.restart();
  }
}

}  // namespace web
