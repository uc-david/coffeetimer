// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file app.cpp
 * @brief Implementierung der zentralen Anwendungslogik.
 */
#include "app.h"
#include "i18n.h"

#include <M5Unified.h>
#include <esp_attr.h>
#include <esp_core_dump.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <esp_system.h>
#include <math.h>

#include <new>

#include "battery.h"
#include "brewdb.h"
#include "machine.h"
#include "scale.h"
#include "shot_log.h"
#include "shot_recorder.h"
#include "vibration.h"

App& app() {
  // Das Objekt ist ~80 kB groß. Im internen RAM fehlt dieser Platz sonst
  // WLAN/Bluetooth (Webseite fällt aus). PSRAM steht erst ab setup() bereit
  // (initArduino), daher erst beim ersten Aufruf anlegen statt als Global.
  static App* const instance = [] {
    void* mem = heap_caps_malloc(sizeof(App), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) mem = ::operator new(sizeof(App));  // ohne PSRAM: intern
    return new (mem) App();
  }();
  return *instance;
}

namespace {
// Großzügig: die Teach-Auswertung läuft ebenfalls in diesem Task.
constexpr uint32_t kAudioTaskStack = 16384;
constexpr UBaseType_t kAudioTaskPriority = 3;
constexpr BaseType_t kAudioTaskCore = 0;  // Core 1 gehört loop() (Display/Web)
}  // namespace

void App::begin() {
  mutex_ = xSemaphoreCreateMutex();
  // Zeiger bleiben gültig, Inhalt wechselt mit dem Slot
  detector_.setGrinders(&grinders_);
  detector_.setClassifier(&classifier_);

  activeSlot_ = settings::loadActiveSlot();
  micGain_ = settings::loadMicGain();
  requestedGain_ = micGain_;
  {
    Lock lock(mutex_);
    loadSlotLocked(activeSlot_);
    loadFilterLocked();
    refreshSummariesLocked();
  }

  extractor_.begin();
  teach_.begin();

  // Lautsprecher und Mikrofon teilen sich den I2S-Bus (CoreS3 und Tab5):
  // Lautsprecher abschalten, bevor das Mikrofon gestartet wird.
  M5.Speaker.end();
  auto micCfg = M5.Mic.config();
  micCfg.sample_rate = cfg::kSampleRate;
  micCfg.noise_filter_level = 0;  // keine Glättung -> unverfälschtes Spektrum
  micCfg.magnification = micGain_;
  M5.Mic.config(micCfg);
  M5.Mic.begin();

  xTaskCreatePinnedToCore(audioTaskEntry, "audio", kAudioTaskStack, this,
                          kAudioTaskPriority, nullptr, kAudioTaskCore);
}

void App::loop() {
  // Siebträgergewicht, das die Waage nach dem Warten auf ruhiges Gewicht gemessen hat
  float pf;
  if (scale::takeLearnedPortafilter(pf)) {
    scale::savePortafilter(pf);
    char msg[64];
    snprintf(msg, sizeof(msg), TR("Siebträger %.1f g gespeichert – jetzt mahlen", "Portafilter %.1f g saved – grind now", "Porte-filtre %.1f g enregistré – moudre", "Portafiltro %.1f g guardado – a moler", "Portafiltro %.1f g salvato – macina"), pf);
    scale::notify(msg);
  }
  // Schneller Vorab-Check ohne Mutex; Details unter dem Mutex in flushSettings()
  if (settingsDirty_ && millis() - settingsChangedMs_ >= cfg::kSettingsSaveDelayMs) flushSettings();
  if (filterDirty_ && millis() - filterChangedMs_ >= cfg::kSettingsSaveDelayMs) flushSettings();
}

void App::flushSettings() {
  Lock lock(mutex_);
  if (settingsDirty_) persistLocked(settings::kPartPump);  // setzt settingsDirty_ zurück
  saveFilterLocked();
}

void App::audioTaskEntry(void* arg) {
  static_cast<App*>(arg)->audioTask();
}

void App::audioTask() {
  // Drei rotierende Puffer: record() reiht einen Puffer ein und blockiert, bis
  // in der internen Warteschlange (2 Plätze) Platz ist. Damit ist der Puffer,
  // der zwei Aufrufe zuvor eingereiht wurde, sicher vollständig gefüllt –
  // die Aufnahme läuft lückenlos weiter, während wir ihn auswerten.
  static int16_t buffers[3][cfg::kFrameSize];
  size_t idx = 0;
  uint32_t warmup = 0;
  bool micOn = true;

  for (;;) {
    // Geführtes Brühen braucht kein Mikrofon, aber den Lautsprecher (gemeinsamer I2S-Bus)
    bool guided;
    {
      Lock lock(mutex_);
      guided = filter_.on() && !teach_.engaged();
    }
    if (guided) {
      if (micOn) M5.Mic.end();
      micOn = false;
      guidedLoop();
      vTaskDelay(pdMS_TO_TICKS(30));
      continue;
    }
    if (!micOn) {
      if (speakerOn_) M5.Speaker.end();
      speakerOn_ = false;
      M5.Mic.begin();
      extractor_.begin();
      warmup = 0;
      micOn = true;
    }

    // Geänderte Mikrofon-Verstärkung übernehmen (Mikrofon kurz neu starten).
    const uint8_t wanted = requestedGain_.load();
    if (wanted != micGain_) {
      applyMicGain(wanted);
      warmup = 0;
    }

    if (!M5.Mic.record(buffers[idx], cfg::kFrameSize, cfg::kSampleRate)) {
      vTaskDelay(pdMS_TO_TICKS(10));  // Mikrofon nicht bereit
      continue;
    }
    idx = (idx + 1) % 3;
    const int16_t* ready = buffers[idx];  // ältester Puffer = fertig

    // Erste Frames verwerfen (leere Puffer, Einschwingen des Codecs).
    if (warmup < cfg::kWarmupFrames) {
      ++warmup;
      continue;
    }

    AudioFrame frame;
    extractor_.process(ready, frame);  // FFT außerhalb des Mutex
    frame.timestampMs = millis();

    Lock lock(mutex_);
    handleFrame(frame);
  }
}

namespace {

struct Note {
  uint16_t hz, ms;
};

/// Spielt die Töne nacheinander und wartet, bis sie verklungen sind.
void playNotes(const Note* n, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    M5.Speaker.tone(n[i].hz, n[i].ms);
    vTaskDelay(pdMS_TO_TICKS(n[i].ms + 40));
  }
}

void playCue(filter::Cue c) {
  static constexpr Note kReached[] = {{1760, 90}, {1760, 90}};
  static constexpr Note kTimeUp[] = {{1319, 450}};
  static constexpr Note kFinished[] = {{1047, 140}, {1319, 140}, {1568, 320}};
  switch (c) {
    case filter::Cue::Reached: playNotes(kReached, 2); break;
    case filter::Cue::TimeUp: playNotes(kTimeUp, 1); break;
    case filter::Cue::Finished: playNotes(kFinished, 3); break;
    case filter::Cue::None: break;
  }
}

constexpr uint8_t kVolume[] = {0, 90, 220};
constexpr uint32_t kSpeakerIdleMs = 2000;  ///< danach den Verstärker abschalten

}  // namespace

void App::guidedLoop() {
  const uint32_t now = millis();
  filter::Cue cue;
  uint8_t sound;
  bool brewing;
  {
    Lock lock(mutex_);
    clipPeak_ = 0;
    machine::Event me;
    machine::pollEvent(me);  // nicht gebraucht, darf sich aber nicht ansammeln
    if (!filter_.on()) return;
    handleFilter(now);
    sound = filter_.sound;
    brewing = guide_.phase() == filter::Phase::Brewing;
    cue = cue_;
    cue_ = filter::Cue::None;
  }
  // Schon beim Brühbeginn einschalten, sonst verschluckt der Verstärker den ersten Ton
  if (sound && (brewing || cue != filter::Cue::None)) {
    if (!speakerOn_ && !speakerFailed_) {
      speakerOn_ = M5.Speaker.begin();
      speakerFailed_ = !speakerOn_;
      if (!speakerOn_) Serial.println("[ton] FEHLER: Lautsprecher startet nicht");
      else if (cue != filter::Cue::None) vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (speakerOn_ && cue != filter::Cue::None) {
      M5.Speaker.setVolume(kVolume[sound]);
      playCue(cue);
    }
    speakerMs_ = millis();
  } else if (!speakerOn_) {
    speakerFailed_ = false;
  } else if (speakerOn_ && now - speakerMs_ >= kSpeakerIdleMs) {
    M5.Speaker.end();
    speakerOn_ = false;
  }
}

void App::applyMicGain(uint8_t gain) {
  M5.Mic.end();
  auto micCfg = M5.Mic.config();
  micCfg.magnification = gain;
  M5.Mic.config(micCfg);
  M5.Mic.begin();
  extractor_.begin();  // Glättung zurücksetzen (Pegelsprung)
  Lock lock(mutex_);
  micGain_ = gain;
  detector_.reset();
  Serial.printf("[mic] Verstärkung %u\n", gain);
}

void App::handleFrame(AudioFrame& f) {
  ++audioFrames_;
  clipPeak_ = fmaxf(f.clipRatio, clipPeak_ * 0.97f);  // Spitzenwert, klingt in ~1 s ab

  // Frames bleiben unverändert (aktuelle Verstärkung). Jedes Geräusch – Pumpe,
  // Mühle, Störgeräusch – rechnet selbst auf die Verstärkung seiner Aufnahme um.
  detector_.setMicGain(micGain_);

  // Bezugsmeldung der Maschine immer abholen – auch wenn sie gerade nicht
  // verwendet wird, damit sich keine alten Meldungen ansammeln.
  machine::Event me;
  const bool hasMachineEvent = machine::pollEvent(me);

  // Während des Teach-Modus (inkl. Ergebnisanzeige) ruht die Erkennung,
  // damit das Lernen nicht versehentlich Bezüge auslöst.
  if (teach_.engaged()) {
    teach_.process(f);
    return;
  }

  if (filter_.on()) return;  // geführtes Brühen, siehe guidedLoop()

  const vibration::Status vib = vibration::status();
  const auto source = vib.available ? static_cast<PumpDetector::Source>(vibration::config().mode)
                                    : PumpDetector::Source::Mic;
  detector_.setVibration(source, vib.active, vib.sinceMs);
  const PumpDetector::Event detEv = detector_.process(f);
  const DetectorStatus& st = detector_.status();
  if (st.rejected) ++rejectedFrames_;
  handleGrinder(f);

  // Diagnose: jede vom Detektor erkannte Pumpenphase protokollieren
  if (detEv == PumpDetector::Event::Started) current_ = DetectionEvent{};
  if (st.pumpOn || detEv == PumpDetector::Event::Stopped) accumulateEvent(st.scores);
  if (detEv == PumpDetector::Event::Stopped) {
    current_.durationMs = detector_.lastActiveMs() - detector_.onsetMs();
    const time_t now = time(nullptr);
    current_.endEpoch = now > cfg::kValidEpoch ? now : 0;
    if (current_.frames > 0) {
      FrameScores& m = current_.mean;
      const float n = current_.frames;
      m.levelRatio /= n;
      m.steadiness /= n;
      m.clsPump /= n;
    }
    if (eventCount_ == kMaxEvents) {
      memmove(&events_[0], &events_[1], sizeof(DetectionEvent) * (kMaxEvents - 1));
      --eventCount_;
    }
    events_[eventCount_++] = current_;
  }

  // Timer: Bezugsmeldungen der Maschine (falls verbunden und gewählt), sonst der Detektor
  PumpDetector::Event ev = detEv;
  uint32_t startMs = detector_.onsetMs();
  uint32_t endMs = detector_.lastActiveMs();
  bool flush = false;  ///< Spülen/Rückspülen laut Maschine: nicht in die Historie
  // Eine noch offene Stopp-Meldung (z. B. Verbindung mitten im Bezug verloren)
  // gehört noch zur Maschine – sonst fehlte der Bezug in der Historie.
  const bool fromMachine =
      machine::shotSourceActive() || (shotFromMachine_ && hasMachineEvent && !me.started);
  if (fromMachine != shotFromMachine_ && timer_.running()) {
    // Quelle gewechselt (Maschine verbunden bzw. getrennt): Der laufende Timer
    // bekäme sein Ende von der anderen Quelle nie -> ohne Historien-Eintrag beenden.
    timer_.stop(f.timestampMs, UINT32_MAX);
  }
  shotFromMachine_ = fromMachine;
  if (shotFromMachine_) {
    ev = PumpDetector::Event::None;
    if (hasMachineEvent) {
      ev = me.started ? PumpDetector::Event::Started : PumpDetector::Event::Stopped;
      startMs = endMs = me.atMs;
      flush = me.flush;
    }
  }

  switch (ev) {
    case PumpDetector::Event::Started: {
      if (timer_.running()) break;  // z. B. Rückspülen nach einem Bezug ohne Stopp-Meldung
      timer_.start(startMs);
      weightUntilMs_ = 0;
      // "Mühle" kurz vor dem Bezugsstart war der Pumpenstart (Geräusch wie die Mühle):
      // zwischen Mahlen und Bezug liegt immer mehr Zeit -> Dosis von vorher behalten
      if (grinderTareMs_ && f.timestampMs - grinderTareMs_ < cfg::kGrinderBeforeShotMs && isnan(doseG_) &&
          !isnan(prevDoseG_)) {
        doseG_ = prevDoseG_;
        doseAtMs_ = prevDoseAtMs_;
        Serial.printf("[detect] Mühle kurz vor dem Bezug ignoriert – Dosis %.1f g bleibt\n", doseG_);
      }
      grinderTareMs_ = 0;
      grind_.shotStarted(f.timestampMs);
      // Waage: Dosier-Tara beenden, tarieren und ggf. ihren Timer mitstarten
      scale::clearDoseOffset();
      const scale::Config sc = scale::config();
      if (scale::connected()) {
        if (sc.autoTare) scale::tareForShot();
        if (sc.syncTimer) {
          scale::timerReset();
          scale::timerStart();
        }
      }
      if (shotFromMachine_) {
        Serial.println("[detect] Bezug EIN (Maschine)");
      } else {
        Serial.printf("[detect] Pumpe EIN (ki=%.2f lvl=%.2f)\n", st.scores.clsPump, st.scores.levelRatio);
      }
      break;
    }
    case PumpDetector::Event::Stopped: {
      const uint32_t minMs = flush ? UINT32_MAX : static_cast<uint32_t>(settings_.minShotSeconds * 1000.0f);
      if (timer_.stop(endMs, minMs)) {
        Serial.printf("[detect] %s AUS nach %.1f s%s\n", shotFromMachine_ ? "Bezug" : "Pumpe",
                      timer_.displayMs(millis()) / 1000.0f, flush ? " (Spülen)" : "");
        if (scale::connected() && scale::config().syncTimer) scale::timerStop();
        // Endgewicht: jetzt übernehmen und während des Nachtropfens nachführen
        if (timer_.lastStopRecorded() && !isnan(scale::weight())) {
          timer_.setLatestWeight(scale::weight());
          weightUntilMs_ = f.timestampMs + cfg::kWeightSettleMs;
          weightTares_ = scale::tareCount();
        }
        // Vorher gewogenes Kaffeemehl diesem Bezug zuordnen (einmalig)
        if (timer_.lastStopRecorded() && !isnan(doseG_)) {
          if (f.timestampMs - doseAtMs_ < cfg::kDoseValidMs) timer_.setLatestDose(doseG_);
          doseG_ = NAN;
        }
        if (timer_.lastStopRecorded()) timer_.setLatestGrind(grind_.take(f.timestampMs));
      }
      break;
    }
    case PumpDetector::Event::None:
      // Nachtropfen: Gewicht des letzten Bezugs noch einige Sekunden aktualisieren –
      // nicht mehr nach einer Tara (RESET, TARA, Mühle), sonst stünde dort 0 g.
      if (weightUntilMs_) {
        const float w = scale::weight();
        const bool tared = scale::tareCount() != weightTares_;
        if (!tared && static_cast<int32_t>(f.timestampMs - weightUntilMs_) < 0 && !isnan(w)) {
          timer_.setLatestWeight(w);
        } else {
          weightUntilMs_ = 0;
        }
      }
      break;
  }
}

void App::handleGrinder(const AudioFrame& f) {
  const bool on = detector_.status().grinderOn;
  if (!on && grinderWasOn_) {
    // Nach RESET während des Mahlens zählt dieser Lauf nicht, der nächste beginnt neu
    grinderOffMs_ = grindDiscard_ ? 0 : f.timestampMs ? f.timestampMs : 1;
    // Während eines Bezugs ist es keine Mühle (oder sie mahlt schon für einen anderen)
    if (!grindDiscard_ && detector_.grinderRunMs() && !timer_.running()) {
      grind_.finished(detector_.grinderEndMs() - detector_.grinderRunMs(), detector_.grinderEndMs(), grindTopUp_);
      Serial.printf("[detect] Mahldauer %.1f s%s\n", grind_.pendingMs() / 1000.0f, grindTopUp_ ? " (mit Nachmahlen)" : "");
    }
    grindDiscard_ = false;
  }
  // Erneuter Start kurz nach dem Stopp: derselbe Mahlvorgang (Erkennung flackert)
  const bool sameSession = grinderOffMs_ && f.timestampMs - grinderOffMs_ < cfg::kGrinderSessionMs;
  if (on && !grinderWasOn_) grindTopUp_ = sameSession;
  if (on && !grinderWasOn_ && !sameSession) {
    const int8_t gi = detector_.status().grinderIndex;
    Serial.printf("[detect] %s läuft\n", gi >= 0 && gi < grinders_.count ? grinderNameLocked(gi) : "Mühle");
    ++grinderStarts_;
    // Nachmahlen nur, wenn die Waage plausibel Kaffeemehl zeigt (0–40 g) – dann
    // bleibt die erste Portion. Alles andere (Siebträger statt Mehl, -Siebträger,
    // nach Reset oder Tara an der Waage) -> die Waage entscheidet, ob neu tariert wird.
    const float shown = scale::weight();
    const bool recent = scale::doseMode() && f.timestampMs - doseTareMs_ < cfg::kDoseValidMs &&
                        !isnan(shown) && shown > -2.0f && shown <= cfg::kMaxDoseG;
    const scale::Config sc = scale::config();
    // Mahldauer, unabhängig von der Tara: Zum Nachmahlen steckt der Siebträger wieder in der
    // Mühle, die leere Waage zeigt dann -Siebträger. Deshalb zählt auch der Abstand allein.
    grindTopUp_ = recent || (grind_.pendingMs() && grind_.sinceEndMs(f.timestampMs) < cfg::kGrindTopUpMs);
    // Läuft ein Bezug, ist es keine Mühle (oder sie stört nur): nie mitten im Bezug tarieren
    if (sc.grindTare && scale::connected() && !recent && !timer_.running()) {
      // Leerer Siebträger auf der Waage: auf 0, sonst auf -Siebträger (mit gefülltem
      // Siebträger darauf steht dann die Dosis). Die Waage entscheidet, sobald sie ruhig ist.
      scale::tareForGrinder();
      prevDoseG_ = doseG_;
      prevDoseAtMs_ = doseAtMs_;
      grinderTareMs_ = f.timestampMs ? f.timestampMs : 1;
      doseG_ = NAN;
      doseTareMs_ = f.timestampMs;
    }
    // Neuer Bezug wird vorbereitet: Bezugszeit (Anzeige, Historie bleibt) und
    // Timer der Waage auf 0 – sie stehen sonst noch auf dem letzten Bezug.
    if (!timer_.running()) {
      timer_.reset();
      if (sc.syncTimer && scale::connected()) scale::timerReset();
    }
  }
  grinderWasOn_ = on;

  // Dosis: letzter ruhiger, positiver Wert während der Dosier-Tara
  if (scale::doseMode() && scale::stable() && static_cast<int32_t>(f.timestampMs - doseTareMs_) >= static_cast<int32_t>(cfg::kDoseSettleMs)) {
    const float w = scale::weight();
    if (!isnan(w) && w >= cfg::kMinDoseG && w <= cfg::kMaxDoseG) {
      doseG_ = w;
      doseAtMs_ = f.timestampMs;
      doseLate_ = false;
    }
  }
  // Waage beim Mahlen aus oder ohne Mühlen-Tara: Der volle Siebträger wird erst danach gewogen
  latedose::Weighed w;
  if (lateDose(w, f.timestampMs) == latedose::Use::Take) takeDose(w);
}

latedose::Use App::lateDose(latedose::Weighed& w, uint32_t nowMs) const {
  if (filter_.on() || timer_.running() || scale::doseMode()) return latedose::Use::None;
  w = scale::filledPortafilter();
  return latedose::use(w, {doseG_, doseAtMs_, doseLate_}, grind_.pendingMs() > 0, grind_.endMs(), nowMs);
}

void App::takeDose(const latedose::Weighed& w) {
  doseG_ = w.doseG;
  doseAtMs_ = w.atMs;
  doseLate_ = true;
  char buf[64];
  snprintf(buf, sizeof(buf), TR("Dosis %.1f g übernommen", "Dose %.1f g saved", "Dose %.1f g enregistrée", "Dosis %.1f g guardada", "Dose %.1f g salvata"), w.doseG);
  scale::notify(buf);
  Serial.printf("[scale] Dosis nachträglich gewogen: %.1f g\n", w.doseG);
}

bool App::cmdTakeDose() {
  Lock lock(mutex_);
  latedose::Weighed w;
  if (lateDose(w, millis()) == latedose::Use::None) return false;
  takeDose(w);
  return true;
}

void App::handleFilter(uint32_t nowMs) {
  filter::Actions a;
  if (filter_.kind == filter::Kind::Timed) {  // die Waage bleibt unbeachtet
    guide_.tick(nowMs, false, a);
    applyFilter(a, nowMs);
    noteCue(cues_.next(guide_.view(nowMs)));
    return;
  }
  scale::WeightSample s[16];
  size_t n;
  do {
    n = scale::samplesSince(filterSampleMs_, s, 16);
    for (size_t i = 0; i < n; ++i) {
      guide_.sample(s[i].ms, s[i].g, a);
      filterSampleMs_ = s[i].ms;
    }
  } while (n == 16);
  guide_.tick(nowMs, !isnan(scale::weight()), a);
  applyFilter(a, nowMs);
  noteCue(cues_.next(guide_.view(nowMs)));
}

void App::cmdSetSound(uint8_t level) {
  if (level > 2) return;
  Lock lock(mutex_);
  if (!filter_.on() || filter_.sound == level) return;
  filter_.sound = level;
  if (level) cue_ = filter::Cue::Reached;  // Hörprobe
  filterDirty_ = true;
  filterChangedMs_ = millis();
}

void App::applyFilter(const filter::Actions& a, uint32_t nowMs) {
  const bool useScale = filter_.kind == filter::Kind::Filter && scale::connected();
  const bool syncTimer = useScale && scale::config().syncTimer;
  if (a.tare && useScale) scale::tare();
  if (a.started) {
    timer_.start(guide_.startMs());
    if (syncTimer) {
      scale::timerReset();
      scale::timerStart();
    }
    Serial.println("[filter] Brühen beginnt");
  }
  if (a.finished || a.aborted) {
    timer_.stop(guide_.stopMs(), a.finished ? 0 : UINT32_MAX);  // abgebrochen: ohne Eintrag
    if (a.finished) {
      timer_.setLatestWeight(guide_.waterG());
      timer_.setLatestDose(guide_.doseG());
      timer_.setLatestKind(filter_.kind);
    }
    if (syncTimer) scale::timerStop();
    Serial.printf("[filter] %s nach %.0f s, %.0f g Wasser\n", a.finished ? "fertig" : "abgebrochen", timer_.displayMs(nowMs) / 1000.0f, guide_.waterG());
  }
}

void App::loadFilterLocked() {
  filterDirty_ = false;
  filter_ = settings::loadFilter(activeSlot_);
  guide_.setRecipe(filter_.recipe, filter_.kind);
  guide_.reset();
  filterSampleMs_ = millis();
}

void App::saveFilterLocked() {
  if (filterDirty_.exchange(false)) settings::saveFilter(activeSlot_, filter_);
}

bool App::cmdSetKind(uint8_t slot, filter::Kind kind) {
  if (slot >= cfg::kProfileSlots) return false;
  Lock lock(mutex_);
  const auto change = [&](settings::FilterSetup& f) {
    f.kind = kind;
    if (f.on()) f.recipe = filter::defaults(kind);
    settings::saveFilter(slot, f);
    summaries_[slot].kind = kind;
  };
  if (slot != activeSlot_) {
    settings::FilterSetup f = settings::loadFilter(slot);
    if (f.kind != kind) change(f);
    return true;
  }
  if (filter_.kind == kind) return true;
  if (timer_.running() || teach_.engaged()) return false;
  filterDirty_ = false;
  change(filter_);
  // Nichts vom anderen Ablauf mitnehmen
  timer_.reset();
  detector_.reset();
  grind_.clear();
  doseG_ = prevDoseG_ = NAN;
  grinderWasOn_ = grindDiscard_ = false;
  grinderOffMs_ = grinderTareMs_ = weightUntilMs_ = 0;
  shotFromMachine_ = false;
  scale::clearDoseOffset();
  guide_.setRecipe(filter_.recipe, filter_.kind);
  guide_.reset();
  filterSampleMs_ = millis();
  Serial.printf("[profil] Slot %u: %s\n", slot + 1, kind == filter::Kind::Filter ? "Filterkaffee" : kind == filter::Kind::Timed ? "AeroPress" : "Espresso");
  return true;
}

void App::cmdFilterRecipe(uint8_t slot, const filter::Recipe& in) {
  if (slot >= cfg::kProfileSlots) return;
  filter::Recipe r = in;
  filter::clamp(r);
  Lock lock(mutex_);
  if (slot != activeSlot_) {
    settings::FilterSetup f = settings::loadFilter(slot);
    f.recipe = r;
    settings::saveFilter(slot, f);
    return;
  }
  if (filter::same(filter_.recipe, r)) return;
  filter_.recipe = r;
  guide_.setRecipe(r, filter_.kind);
  filterDirty_ = true;
  filterChangedMs_ = millis();
}

bool App::cmdFilterButton(filter::Button expected) {
  Lock lock(mutex_);
  if (!filter_.on()) return false;
  const uint32_t now = millis();
  const float g = filter_.kind == filter::Kind::Timed ? NAN : scale::weight();
  if (filter::button(guide_.phase(), g) != expected) return false;
  filter::Actions a;
  switch (expected) {
    case filter::Button::Tare: a.tare = true; break;
    case filter::Button::TakeDose: guide_.takeDose(g, now, a); break;
    case filter::Button::SkipDose: guide_.skipDose(now, a); break;
    case filter::Button::Start: guide_.start(now, a); break;
    case filter::Button::Finish: guide_.finish(now, a); break;
    case filter::Button::Restart:
      timer_.reset();
      guide_.reset();
      a.tare = true;
      break;
  }
  applyFilter(a, now);
  return true;
}

bool App::cmdTare() {
  Lock lock(mutex_);
  if (filter_.on() && guide_.phase() == filter::Phase::Brewing) return false;
  scale::tare();
  return true;
}

void App::accumulateEvent(const FrameScores& in) {
  // "Noch nicht messbar" (99 dB) würde den Mittelwert verfälschen -> begrenzen.
  FrameScores s = in;
  s.steadiness = fminf(s.steadiness, 20.0f);
  DetectionEvent& e = current_;
  if (e.frames == 0) {
    e.min = s;
  } else {
    e.min.levelRatio = fminf(e.min.levelRatio, s.levelRatio);
    e.min.steadiness = fmaxf(e.min.steadiness, s.steadiness);  // "Min" = ungünstigster Wert
    e.min.clsPump = fminf(e.min.clsPump, s.clsPump);
  }
  e.mean.levelRatio += s.levelRatio;
  e.mean.steadiness += s.steadiness;
  e.mean.clsPump += s.clsPump;
  ++e.frames;
}

void App::countFrames(const classifier::TrainingSet& t, size_t (&perKind)[4]) {
  for (size_t& n : perKind) n = 0;
  for (const classifier::Record& r : t.records) perKind[static_cast<int>(r.kind)] += r.count();
}

namespace {

/// Marke im RAM: übersteht jeden Neustart, auch durch den Watchdog, aber nicht Strom aus.
__NOINIT_ATTR uint32_t bootMarker;
constexpr uint32_t kBooted = 0xC0FFEE71;
/// War das Gerät stromlos? Beim Anlegen der globalen Variablen bestimmt, also noch vor setup().
const bool wasPowerless = [] {
  const bool lost = bootMarker != kBooted;
  bootMarker = kBooted;
  return lost;
}();

/// Letzter Absturz aus dem Core-Dump im Flash (bleibt dort bis zum nächsten Absturz, auch über
/// Updates). Die Adressen übersetzt addr2line mit der firmware.elf desselben Builds.
void addCrash(String& out) {
  std::unique_ptr<esp_core_dump_summary_t> s(new (std::nothrow) esp_core_dump_summary_t);
  if (!s || esp_core_dump_image_check() != ESP_OK || esp_core_dump_get_summary(s.get()) != ESP_OK) return;
  char buf[200];
  snprintf(buf, sizeof(buf), "Letzter Absturz: Task %.15s, Build %.9s, PC %08lx", s->exc_task,
           reinterpret_cast<const char*>(s->app_elf_sha256), (unsigned long)s->exc_pc);
  out += buf;
  if (esp_core_dump_get_panic_reason(buf, sizeof(buf)) == ESP_OK) {
    out += ", ";
    out += buf;
  }
  out += "\n  Aufrufe:";
  int shown = 0;
  const auto address = [&](uint32_t a) {
    snprintf(buf, sizeof(buf), " %08lx", (unsigned long)a);
    out += buf;
    ++shown;
  };
#if CONFIG_IDF_TARGET_ARCH_RISCV
  // Ohne Debug-Daten kein Aufrufverlauf: alles auf dem Stack, was auf Programmcode zeigt
  address(s->ex_info.ra);
  for (uint32_t i = 0; i + 4 <= s->exc_bt_info.dump_size && shown < 40; i += 4) {
    uint32_t w;
    memcpy(&w, s->exc_bt_info.stackdump + i, sizeof(w));
    if (esp_ptr_executable(reinterpret_cast<const void*>(w))) address(w);
  }
#else
  for (uint32_t i = 0; i < s->exc_bt_info.depth && i < 16; ++i) address(s->exc_bt_info.bt[i]);
#endif
  out += '\n';
}

}  // namespace

void App::diagnosticsText(String& out) {
  Lock lock(mutex_);
  char buf[200];
  auto add = [&](const char* fmt, auto... args) {
    snprintf(buf, sizeof(buf), fmt, args...);
    out += buf;
    out += '\n';
  };
  auto scores = [&](const char* label, const FrameScores& s) {
    add("  %-6s Pegel=%.2f Schwankung=%.1fdB KI-Pumpe=%.0f%%", label, s.levelRatio, fminf(s.steadiness, 20.0f),
        s.clsPump * 100.0f);
  };

  out = "=== Coffee Timer Diagnose ===\n";
  add("Slot %u \"%s\"%s, Mikrofon-Verstaerkung %u (Profil gelernt mit %.0f), Uebersteuerung %.2f%%",
      activeSlot_ + 1, slotName_, profile_.isDefault() ? " (Standardprofil)" : "", micGain_,
      profile_.micGain, clipPeak_ * 100.0f);
  add("Firmware %s, Laufzeit %lu min, Frames %lu, als Stoergeraeusch verworfen: %lu",
      cfg::kFirmwareVersion, (unsigned long)(millis() / 60000), (unsigned long)audioFrames_,
      (unsigned long)rejectedFrames_);
  {
    const char* why = "unbekannt";
    switch (esp_reset_reason()) {
      case ESP_RST_POWERON:  why = "Einschalten"; break;
      case ESP_RST_SW:       why = "Neustart durch Software (Update, WLAN, ESP-Hosted)"; break;
      case ESP_RST_PANIC:    why = "ABSTURZ (Panic)"; break;
      case ESP_RST_INT_WDT:
      case ESP_RST_TASK_WDT: why = "ABSTURZ (Watchdog)"; break;
      // Der Tab5 meldet das auch nach dem normalen Einschalten
      case ESP_RST_WDT:      why = wasPowerless ? "Einschalten" : "ABSTURZ (Watchdog)"; break;
      case ESP_RST_BROWNOUT: why = "Spannungseinbruch"; break;
      case ESP_RST_DEEPSLEEP: why = "Aufwachen"; break;
      case ESP_RST_EXT:      why = "Reset-Taste"; break;
      case ESP_RST_USB:
      case ESP_RST_JTAG:     why = "USB (Flashen)"; break;
      case ESP_RST_CPU_LOCKUP: why = "ABSTURZ (CPU)"; break;
      default: break;
    }
    add("Letzter Start: %s (Code %d)", why, static_cast<int>(esp_reset_reason()));
  }
  addCrash(out);
  add("Speicher frei: intern %u kB (min %u kB), DMA %u kB (min %u kB), PSRAM %u kB",
      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
      (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
      (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) / 1024),
      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

  if (battery::voltageMv()) add("Akku: %d %%, %.2f V, %+d mA", battery::level(), battery::voltageMv() / 1000.0f, battery::currentMa());

  const PumpProfile& p = profile_;
  add("Erkennung: gueltig=%d Aufnahmen=%u SchwankungMax=%.1fdB Hintergrund %.1f dB, Pumpe(leise) %.1f dB, Qualitaet %.0f, Stoergeraeusche %u",
      p.valid, p.recordings, p.steadyThreshold, p.bgRmsDb, p.pumpRmsDb, p.quality, noise_.count);
  const DetectorSettings& s = settings_;
  add("Schwellen: Pegel=%.2f KI=%.2f (halten %.2f) Ein=%ums Aus=%ums MinBezug=%.0fs", s.levelThreshold,
      cfg::kClsMinProb, cfg::kClsHoldProb, s.onDelayMs, s.offDelayMs, s.minShotSeconds);
  if (filter_.on()) add("Gefuehrtes Bruehen: Art %d, Phase %d, Dosis %.1f g, Wasser %.0f g", static_cast<int>(filter_.kind), static_cast<int>(guide_.phase()), guide_.doseG(), guide_.waterG());
  if (!lastPumpTeach_.isEmpty()) out += "Teach Pumpe: " + lastPumpTeach_ + "\n";
  if (!lastNoiseTeach_.isEmpty()) out += "Teach Stoer: " + lastNoiseTeach_ + "\n";

  scale::diagnostics(out);
  machine::diagnostics(out);
  {
    const vibration::Status v = vibration::status();
    add("Vibration: Modus %s, Sensor %s, Pegel %.1f dB, Ruhepegel %.1f dB, Schwelle +%.1f dB, Schwankung %.1f dB, aktiv=%d", vibration::modeName(vibration::config().mode),
        v.available ? "ok" : "fehlt", v.levelDb, v.baselineDb, vibration::config().thresholdDb,
        fminf(v.steadiness, 20.0f), v.active);
  }
  {
    String names;
    for (uint8_t i = 0; i < grinders_.count; ++i) {
      const NoiseProfile::Entry& e = grinders_.entries[i];
      char lvl[48];
      snprintf(lvl, sizeof(lvl), " (Pegel %.1f / Hintergrund %.1f dB)", e.levelDb, e.bgRmsDb);
      names += (i ? ", " : "") + String(grinderNameLocked(i)) + lvl;
    }
    add("Muehlen: %u [%s], erkannt %lu x, zuletzt %.1f s gemahlen, Dosier-Tara %s, Dosis %.1f g", grinders_.count,
        names.c_str(), (unsigned long)grinderStarts_, grind_.lastMs() / 1000.0f, scale::doseMode() ? "aktiv" : "aus", doseG_);
    if (detector_.grindReport()[0]) out += String("  Letzter Muehlenlauf: ") + detector_.grindReport() + "\n";
  }

  {
    size_t perKind[4];
    countFrames(training_, perKind);
    add("KI-Erkennung: %s, %u Klassen, Trefferquote an unbekannten Aufnahmen %.0f%% (-100 = nicht pruefbar), Aufnahmen %u, Klangbilder: Pumpe %u, Muehlen %u, Stoer %u, Ruhe %u", classifier_.ready() ? "trainiert" : "nicht trainiert (Standardprofil)",
        (unsigned)classifier_.classCount(), classifier_.accuracy() * 100.0f,
        (unsigned)training_.records.size(), (unsigned)perKind[0], (unsigned)perKind[1], (unsigned)perKind[2],
        (unsigned)perKind[3]);
    if (classifier_.ready()) {
      String rates = "  je Klasse:";
      auto rate = [&](classifier::Kind kind, uint8_t index) {
        const size_t n = training_.count(kind, index);
        if (!n) return;
        const float a = classifier_.accuracy(kind, index);
        char b[64], pct[8] = "-";
        if (a >= 0.0f) snprintf(pct, sizeof(pct), "%.0f%%", a * 100.0f);
        snprintf(b, sizeof(b), " %s %u: %s (%u Aufn.)", classifier::kindName(kind), index + 1, pct, (unsigned)n);
        rates += b;
      };
      rate(classifier::Kind::Pump, 0);
      for (uint8_t i = 0; i < cfg::kMaxGrinders; ++i) rate(classifier::Kind::Grinder, i);
      for (uint8_t i = 0; i < cfg::kMaxNoises; ++i) rate(classifier::Kind::Noise, i);
      add("%s", rates.c_str());
    }
    const FrameScores& sc = detector_.status().scores;
    if (sc.clsActive) {
      add("  live: %s %u (%.0f%%), Pumpe %.0f%%, Abstand zur Muehle %.2f (ab 1 unbekannt)", classifier::kindName(sc.clsKind), sc.clsIndex + 1,
          sc.clsProb * 100.0f, sc.clsPump * 100.0f, sc.clsStrange);
    }
  }

  out += "\nJetzt:\n";
  scores("live", detector_.status().scores);
  add("  Pumpe=%d roh=%d verworfen=%d Pegel=%.1f dBFS, Hintergrund %.1f dBFS%s (umgerechnet auf Profil-Verstaerkung)", detector_.status().pumpOn, detector_.status().rawActive,
      detector_.status().rejected, detector_.status().rmsDb, detector_.status().bgDb,
      profile_.isDefault() ? " automatisch" : "");

  add("\nLetzte Erkennungen (neueste zuerst): %u", (unsigned)eventCount_);
  for (size_t i = eventCount_; i-- > 0;) {
    const DetectionEvent& e = events_[i];
    char when[16] = "-";
    if (e.endEpoch) {
      struct tm t;
      localtime_r(&e.endEpoch, &t);
      strftime(when, sizeof(when), "%H:%M:%S", &t);
    }
    add("#%u %s  Dauer %.1f s  (%u Frames)", (unsigned)(eventCount_ - i), when,
        e.durationMs / 1000.0f, e.frames);
    scores("Mittel", e.mean);
    scores("Min", e.min);
  }
}

void App::snapshot(StatusSnapshot& out) {
  Lock lock(mutex_);
  const uint32_t now = millis();

  out.activeSlot = activeSlot_;
  memcpy(out.profileName, slotName_, sizeof(out.profileName));
  out.setupId = summaries_[activeSlot_].setupId;
  out.profileDefault = profile_.isDefault();
  out.lastSaveOk = lastSaveOk_;
  out.micGain = micGain_;
  out.scaleEnabled = scale::config().enabled;
  out.scaleConnected = scale::connected();
  out.scaleState = scale::stateText();
  out.scaleWeight = scale::weight();
  out.scaleFlow = scale::flowRate(filter_.on() ? scale::kMaxPourFlowGs : scale::kMaxFlowGs);
  out.scaleBattery = scale::battery();
  out.scaleDoseMode = scale::doseMode();
  out.scaleTarePending = scale::tarePending();
  out.doseG = filter_.on() ? guide_.doseG() : doseG_;
  latedose::Weighed filled;
  out.lateDoseG = lateDose(filled, now) == latedose::Use::Ask ? filled.doseG : NAN;
  out.kind = filter_.kind;
  out.filterOn = filter_.on();
  out.filter = guide_.view(now);
  out.filterButton = filter::button(guide_.phase(), filter_.kind == filter::Kind::Timed ? NAN : out.scaleWeight);
  out.filterRecipe = filter_.recipe;
  out.filterSound = filter_.sound;
  out.machineEnabled = machine::config().enabled;
  out.machineConnected = machine::connected();
  out.shotFromMachine = shotFromMachine_;
  out.machine = machine::status();
  out.grinderCount = grinders_.count;
  for (uint8_t i = 0; i < cfg::kMaxGrinders; ++i) strlcpy(out.grinderNames[i], i < grinders_.count ? grinderNameLocked(i) : "", sizeof(out.grinderNames[i]));
  out.grinderActive = detector_.status().grinderIndex;
  out.grinderOn = detector_.status().grinderOn;
  out.grindMs = grind_.pendingMs();
  if (out.grinderOn && !timer_.running()) {
    out.grindMs = grindDiscard_ ? 0 : (grindTopUp_ ? out.grindMs : 0) + detector_.grinderRunMs();
  }
  out.lastGrindMs = grind_.lastMs();
  out.clsReady = classifier_.ready();
  out.clsPumpKnown = classifier_.hasKind(classifier::Kind::Pump);
  out.clsClasses = classifier_.classCount();
  out.clsFrames = classifier_.frameCount();
  out.clsAccuracy = classifier_.accuracy();
  out.clipRatio = clipPeak_;
  {
    const vibration::Status v = vibration::status();
    const vibration::Config vc = vibration::config();
    out.vibMode = static_cast<uint8_t>(vc.mode);
    out.vibAvailable = v.available;
    out.vibActive = v.active;
    out.vibLevelDb = v.levelDb;
    out.vibBaselineDb = v.baselineDb;
    out.vibThresholdDb = vc.thresholdDb;
    out.vibSteadiness = v.steadiness;
  }

  out.profileValid = profile_.valid;
  out.profileBgDb = profile_.bgRmsDb;
  out.profilePumpDb = profile_.pumpRmsDb;
  out.profileQuality = profile_.quality;
  out.profileRecordings = profile_.recordings;
  out.noiseCount = noise_.count;
  out.profileSteadyTh = profile_.isDefault() ? cfg::kDefaultSteadyDb : profile_.steadyThreshold;

  out.detector = detector_.status();
  out.settings = settings_;

  out.pumpRunning = shotFromMachine_ || filter_.on() ? timer_.running() : detector_.status().pumpOn;
  out.timerRunning = timer_.running();
  out.timerMs = timer_.displayMs(now);
  out.historyCount = timer_.historyCount();
  for (size_t i = 0; i < out.historyCount; ++i) out.history[i] = timer_.history(i);

  out.teachPhase = teach_.phase();
  out.teachMode = teach_.mode();
  out.teachProgress = teach_.progress();
  out.teachRecordedMs = teach_.recordedMs();
  out.teachInstruction = teach_.instruction();
  out.teachLiveDb = teach_.liveRmsDb();
  out.teachBgDb = teach_.backgroundRmsDb();
  if (teach_.phase() == TeachPhase::Done) out.teachResult = teach_.result();

  out.audioFrames = audioFrames_;
}

DetectorSettings App::settings() {
  Lock lock(mutex_);
  return settings_;
}

bool App::cmdStartTeach(TeachMode mode) {
  Lock lock(mutex_);
  if (filter_.on()) return false;  // beim Filterkaffee gibt es nichts einzulernen
  // Standardprofil: Bezugsgröße ist der automatisch gemessene Raumpegel,
  // nicht der feste Startwert (vor reset() auslesen).
  PumpProfile ref = profile_;
  if (ref.isDefault()) {
    ref.bgRmsDb = detector_.status().bgDb;
    ref.pumpRmsDb = ref.bgRmsDb + cfg::kDefaultSpanDb;
    ref.steadyThreshold = cfg::kDefaultSteadyDb;
  }
  timer_.reset();
  detector_.reset();
  teach_.start(millis(), mode, settings_, ref, &grinders_, noise_.count, &classifier_, micGain_);
  Serial.println("[teach] gestartet");
  return true;
}

void App::cmdCancelTeach() {
  Lock lock(mutex_);
  teach_.cancel();
  detector_.reset();
  Serial.println("[teach] abgebrochen");
}

void App::cmdFinishTeach() {
  Lock lock(mutex_);
  teach_.finish();
}

bool App::cmdSaveTeach(bool add, String* note) {
  Lock lock(mutex_);
  if (teach_.phase() != TeachPhase::Done || teach_.result().quality == TeachQuality::Error) {
    return false;
  }
  const TeachResult& r = teach_.result();
  String msg;
  uint8_t parts = 0;
  bool firstGrinder = false;
  size_t learned = 0;  // Aufnahmen dieser Pumpe / Mühle nach dem Speichern

  // Kennwerte für den Diagnosebericht merken.
  char info[220];
  if (isNoiseMode(r.mode)) {
    snprintf(info, sizeof(info), "%s: bisher als Pumpe %.0f%% (%.1f s) bg %.1f dB pegel %.1f dB %s",
             r.mode == TeachMode::Grinder ? "Muehle" : "Stoer", r.clsAsPump * 100.0f, r.activeSeconds,
             r.noise.bgRmsDb, r.noise.levelDb, add ? "(ergaenzt)" : "");
    lastNoiseTeach_ = info;
  } else {
    snprintf(info, sizeof(info), "snr=%.1f bgStd=%.1f schwankung(p95)=%.1fdB pause=%.1fs ki-pumpe=%.0f%% %.1fs %s",
             r.snrDb, r.bgStdDb, r.pumpSteadiness, r.longestPauseMs / 1000.0f, r.clsAsPump * 100.0f,
             r.activeSeconds, add ? "(ergaenzt)" : "");
    lastPumpTeach_ = info;
  }

  if (r.mode == TeachMode::Grinder) {
    // Mühle: neue Mühle anlegen oder einer vorhandenen hinzufügen (die von der
    // KI erkannte bzw. die erste, wenn die Liste voll ist)
    GrinderProfile& g = grinders_;
    const bool full = g.count >= cfg::kMaxGrinders;
    if ((add || full) && g.count > 0) {
      const uint8_t target = r.grinderMatch >= 0 && r.grinderMatch < g.count ? r.grinderMatch : 0;
      PumpDetector::mergeNoise(g.entries[target], r.noise);
      learnFromTeachLocked(classifier::Kind::Grinder, target, false);
      learned = training_.count(classifier::Kind::Grinder, target);
      msg = String(grinderNameLocked(target)) + TR(" ergänzt", " extended", " complété", " ampliado", " integrato") + (full && !add ? TR(" – Liste voll", " – list full", " – liste pleine", " – lista llena", " – elenco pieno") : "");
    } else {
      const uint8_t i = g.count++;
      g.entries[i] = r.noise;
      snprintf(g.names[i], GrinderProfile::kNameLen, TR("Mühle %u", "Grinder %u", "Moulin %u", "Molino %u", "Macinino %u"), (unsigned)(i + 1));
      learnFromTeachLocked(classifier::Kind::Grinder, i, false);
      learned = training_.count(classifier::Kind::Grinder, i);
      firstGrinder = i == 0;
      msg = String(firstGrinder && summaries_[activeSlot_].gear.grinderId ? summaries_[activeSlot_].gear.grinder : g.names[i]) + TR(" gespeichert", " saved", " enregistré", " guardado", " salvato");
    }
    parts = settings::kPartGrinders;
  } else if (r.mode == TeachMode::Noise) {
    if (add && noise_.count > 0) {
      // Weitere Aufnahme desselben Geräts: in das von der KI erkannte Störgeräusch übernehmen
      const uint8_t target =
          r.noiseMatch >= 0 && r.noiseMatch < noise_.count ? r.noiseMatch : noise_.count - 1;
      PumpDetector::mergeNoise(noise_.entries[target], r.noise);
      learnFromTeachLocked(classifier::Kind::Noise, target, false);
      msg = TR("Störgeräusch ", "Noise ", "Bruit ", "Ruido ", "Rumore ") + String(target + 1) + TR(" ergänzt", " extended", " complété", " ampliado", " integrato");
    } else {
      // Anhängen; ist die Liste voll, fällt das älteste heraus (wurde vorher angekündigt).
      if (noise_.count >= cfg::kMaxNoises) {
        memmove(&noise_.entries[0], &noise_.entries[1], sizeof(NoiseProfile::Entry) * (cfg::kMaxNoises - 1));
        --noise_.count;
        training_.removeEntry(classifier::Kind::Noise, 0);  // Trainingsdaten mitverschieben
      }
      noise_.entries[noise_.count++] = r.noise;
      learnFromTeachLocked(classifier::Kind::Noise, noise_.count - 1, false);
      msg = TR("Störgeräusch gespeichert (", "Noise saved (", "Bruit enregistré (", "Ruido guardado (", "Rumore salvato (") + String(noise_.count) + TR(" gelernt)", " learned)", " appris)", " aprendidos)", " appresi)");
    }
    parts = settings::kPartNoise;
  } else {
    const uint16_t offBefore = settings_.offDelayMs;
    if (add && profile_.valid && !profile_.isDefault()) {
      // Ergänzen: Pegel so zusammenführen, dass beide Aufnahmen erkannt werden.
      // Die neue Aufnahme vorher auf die Mikrofon-Verstärkung des Profils umrechnen.
      PumpProfile incoming = r.profile;
      const float offset = PumpDetector::gainOffsetDb(profile_.micGain, r.profile.micGain);
      incoming.bgRmsDb += offset;
      incoming.pumpRmsDb += offset;
      PumpDetector::mergeProfile(profile_, incoming);
      learnFromTeachLocked(classifier::Kind::Pump, 0, false);
      msg = TR("Aufnahme ergänzt", "Recording added", "Enregistrement ajouté", "Grabación añadida", "Registrazione aggiunta");
    } else {
      // Ersetzen: Pegel aus der Aufnahme, bisherige Pumpen-Aufnahmen der KI ersetzen.
      profile_ = r.profile;
      learnFromTeachLocked(classifier::Kind::Pump, 0, true);
      msg = TR("Aufnahme gespeichert", "Recording saved", "Enregistrement sauvegardé", "Grabación guardada", "Registrazione salvata");
    }
    learned = training_.count(classifier::Kind::Pump, 0);
    // Ausschaltverzögerung nur verlängern (Pause in der Aufnahme) – und melden.
    if (r.suggestedOffDelayMs > settings_.offDelayMs) settings_.offDelayMs = r.suggestedOffDelayMs;
    settings::clamp(settings_);
    if (settings_.offDelayMs != offBefore) {
      char buf[64];
      snprintf(buf, sizeof(buf), TR(". Ausschaltverz. %.1f → %.1f s", ". Off delay %.1f → %.1f s", ". Délai d’arrêt %.1f → %.1f s", ". Retardo apag. %.1f → %.1f s", ". Ritardo spegn. %.1f → %.1f s"), offBefore / 1000.0f, settings_.offDelayMs / 1000.0f);
      msg += buf;
    }
    detector_.setProfile(profile_);
    detector_.setSettings(settings_);
    parts = settings::kPartPump;
  }

  if (!persistLocked(parts)) msg = TR("FEHLER: konnte nicht gespeichert werden!", "ERROR: could not be saved!", "ERREUR : impossible d’enregistrer !", "ERROR: ¡no se pudo guardar!", "ERRORE: impossibile salvare!");
  if (summaries_[activeSlot_].setupId) {
    // Die erste gelernte Mühle ist die des Setups; Aufnahmen gelten auch in anderen Setups mit diesen Geräten
    if (firstGrinder && summaries_[activeSlot_].gear.grinderId) settings::linkGrinder(activeSlot_, 0);
    loadSlotLocked(activeSlot_);
    refreshSummariesLocked();
  }
  // Zu wenige Aufnahmen? Sonst das Ergebnis der neu trainierten KI anhängen
  if (classifier_.ready()) {
    char buf[96] = "";
    if (learned && learned < cfg::kClsGoodRecords) {
      snprintf(buf, sizeof(buf), TR(" – erst %u von %u Aufnahmen, bitte ergänzen", " – only %u of %u recordings, please add more", " – seulement %u enregistrements sur %u, à compléter", " – solo %u de %u grabaciones, añade más", " – solo %u registrazioni su %u, aggiungine altre"), (unsigned)learned, (unsigned)cfg::kClsGoodRecords);
    } else if (classifier_.accuracy() >= 0.0f) {
      snprintf(buf, sizeof(buf), TR(" – KI neu trainiert (Trefferquote %.0f %%)", " – AI retrained (accuracy %.0f %%)", " – IA réentraînée (précision %.0f %%)", " – IA reentrenada (acierto %.0f %%)", " – IA riaddestrata (precisione %.0f %%)"), classifier_.accuracy() * 100.0f);
    }
    msg += buf;
  }
  detector_.reset();
  teach_.cancel();
  Serial.printf("[teach] %s\n", msg.c_str());
  if (note) *note = msg;
  return true;
}

bool App::cmdDeleteGrinder(uint8_t index) {
  Lock lock(mutex_);
  GrinderProfile& g = grinders_;
  if (index >= g.count) return false;
  const settings::GearLink& link = summaries_[activeSlot_].gear;
  if (index == 0 && link.grinderLinked) {  // Mühle des Setups: gilt überall, wo sie steht
    const bool ok = settings::forgetGrinder(link.grinderId);
    reloadLocked();
    detector_.reset();
    return ok;
  }
  memmove(&g.entries[index], &g.entries[index + 1], sizeof(g.entries[0]) * (g.count - index - 1));
  memmove(g.names[index], g.names[index + 1], sizeof(g.names[0]) * (g.count - index - 1));
  --g.count;
  training_.removeEntry(classifier::Kind::Grinder, index);
  retrainLocked(true);
  detector_.reset();
  Serial.printf("[profil] Mühle %u gelöscht\n", index + 1);
  return persistLocked(settings::kPartGrinders);
}

bool App::cmdRenameGrinder(uint8_t index, const String& name) {
  Lock lock(mutex_);
  String n = name;
  n.trim();
  if (index >= grinders_.count || n.isEmpty()) return false;
  strlcpy(grinders_.names[index], n.c_str(), GrinderProfile::kNameLen);
  return persistLocked(settings::kPartGrinders);
}

void App::cmdClearNoise() {
  Lock lock(mutex_);
  noise_.count = 0;
  training_.removeKind(classifier::Kind::Noise);
  retrainLocked(true);
  persistLocked(settings::kPartNoise);
  Serial.println("[teach] Störgeräusche gelöscht");
}

bool App::cmdDeleteNoise(uint8_t index) {
  Lock lock(mutex_);
  if (index >= noise_.count) return false;
  memmove(&noise_.entries[index], &noise_.entries[index + 1],
          sizeof(NoiseProfile::Entry) * (noise_.count - index - 1));
  --noise_.count;
  training_.removeEntry(classifier::Kind::Noise, index);
  retrainLocked(true);
  Serial.printf("[profil] Störgeräusch %u gelöscht\n", index + 1);
  return persistLocked(settings::kPartNoise);
}

void App::cmdResetTimer(bool withScale) {
  Lock lock(mutex_);
  timer_.reset();
  guide_.reset();
  if (withScale) {
    // Mahlvorgang verwerfen (z. B. Bohnen leer): Mahldauer und Dosis gehören zusammen
    grind_.clear();
    grindDiscard_ = grinderWasOn_;
    grinderOffMs_ = 0;  // der nächste Mühlenstart ist ein neuer Mahlvorgang
    doseG_ = prevDoseG_ = NAN;
    grinderTareMs_ = 0;
  }
  // Alles auf 0: auch Gewicht (Tara, beendet die Dosier-Tara) und Timer der Waage
  if (withScale && scale::connected() && filter_.kind != filter::Kind::Timed) {
    scale::tare();
    scale::timerStop();  // falls er noch läuft
    scale::timerReset();
  }
}

bool App::cmdTarePortafilter(float* storedG, bool* waiting) {
  if (!scale::connected()) return false;
  {
    Lock lock(mutex_);
    if (filter_.on()) return false;  // hier gibt es keinen Siebträger
  }
  // Gewicht des leeren Siebträgers vor der Tara dauerhaft übernehmen (NVS, ohne Sperre)
  const float g = scale::storePortafilterOnScale(5.0f);
  if (storedG) *storedG = g;
  // Gewicht unruhig (z. B. Finger auf der Waage): erst tarieren, wenn es ruhig ist –
  // die Waage ignoriert Tara sonst, und das Siebträgergewicht wird dabei gemessen.
  const bool wait = isnan(g) && scale::portafilterOnScale(5.0f) && !scale::stable();
  if (waiting) *waiting = wait;
  Lock lock(mutex_);
  if (wait) scale::tareWithPortafilterWhenStable();
  else scale::tareWithPortafilter();
  doseG_ = NAN;
  grind_.clear();
  doseTareMs_ = millis();  // Mühlenstart gilt als Nachmahlen -> keine zweite Tara
  return true;
}

void App::cmdClearHistory() {
  Lock lock(mutex_);
  timer_.clearHistory();
}

bool App::cmdDeleteShot(const char* curve) {
  char stamp[20];
  if (recorder::busy() || brewdb::importStatus().running || !shotlog::remove(curve, stamp, sizeof(stamp))) return false;
  Lock lock(mutex_);
  // auch aus der Historie, sonst gälte er dort als noch nicht gespeichert
  for (size_t i = timer_.historyCount(); stamp[0] && i-- > 0;) {
    char s[20];
    shotlog::formatStamp(timer_.history(i).endEpoch, s, sizeof(s));
    if (!strcmp(s, stamp)) timer_.removeHistory(i);
  }
  return true;
}

void App::cmdApplySettings(DetectorSettings s) {
  settings::clamp(s);
  Lock lock(mutex_);
  settings_ = s;
  detector_.setSettings(s);
  settingsDirty_ = true;  // gespeichert wird verzögert in loop()
  settingsChangedMs_ = millis();
}

// ---------------------------------------------------------------------------
// Profil-Slots
// ---------------------------------------------------------------------------

namespace {
/// Arbeitspuffer für Slot-Operationen (~20 kB, nur unter Mutex benutzt),
/// einmalig im PSRAM statt im knappen internen RAM.
ProfileSlot& slotBuf() {
  static ProfileSlot* buf = [] {
    void* mem = heap_caps_malloc(sizeof(ProfileSlot), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return new (mem ? mem : malloc(sizeof(ProfileSlot))) ProfileSlot();
  }();
  return *buf;
}
}  // namespace

void App::summarize(const ProfileSlot& s, bool stored, SlotSummary& out) {
  memcpy(out.name, s.name, sizeof(out.name));
  out.stored = stored;
  out.isDefault = s.pump.isDefault();
  out.recordings = s.pump.recordings;
  out.noiseCount = s.noise.count;
  out.grinderCount = s.grinders.count;
  out.quality = s.pump.quality;
}

void App::loadSlotLocked(uint8_t slot) {
  activeSlot_ = slot < cfg::kProfileSlots ? slot : 0;
  settingsDirty_ = false;  // ungespeicherte Änderungen des alten Stands verwerfen
  settings::loadSlot(activeSlot_, slotBuf());  // leer -> Standardprofil
  profile_ = slotBuf().pump;
  noise_ = slotBuf().noise;
  settings_ = slotBuf().settings;
  grinders_ = slotBuf().grinders;
  memcpy(slotName_, slotBuf().name, sizeof(slotName_));
  detector_.setProfile(profile_);
  detector_.setSettings(settings_);
  settings::loadTraining(activeSlot_, training_);
  retrainLocked(false);
  Serial.printf("[profil] Slot %u aktiv: %s%s\n", activeSlot_ + 1, slotName_,
                profile_.isDefault() ? " (Standardprofil)" : "");
}

bool App::persistLocked(uint8_t parts) {
  if (parts & settings::kPartPump) settingsDirty_ = false;  // Einstellungen liegen in der Pumpen-Datei
  memcpy(slotBuf().name, slotName_, sizeof(slotBuf().name));
  slotBuf().pump = profile_;
  slotBuf().noise = noise_;
  slotBuf().settings = settings_;
  slotBuf().grinders = grinders_;
  lastSaveOk_ = settings::saveSlot(activeSlot_, slotBuf(), parts);  // nur die geänderten Dateien
  summarize(slotBuf(), lastSaveOk_, summaries_[activeSlot_]);
  if (!lastSaveOk_) Serial.println("[profil] FEHLER: Speichern fehlgeschlagen");
  return lastSaveOk_;
}

void App::refreshSummariesLocked() {
  for (uint8_t i = 0; i < cfg::kProfileSlots; ++i) {
    const bool stored = settings::loadSlot(i, slotBuf());
    summarize(slotBuf(), stored, summaries_[i]);
    summaries_[i].gear = settings::loadLink(i);
    summaries_[i].setupId = summaries_[i].gear.setupId;
    summaries_[i].kind = i == activeSlot_ ? filter_.kind : settings::loadFilter(i).kind;
  }
}

void App::slots(SlotSummary (&out)[cfg::kProfileSlots], uint8_t& active) {
  Lock lock(mutex_);
  for (size_t i = 0; i < cfg::kProfileSlots; ++i) out[i] = summaries_[i];
  active = activeSlot_;
}

void App::cmdSelectSlot(uint8_t slot) {
  if (slot >= cfg::kProfileSlots) return;
  Lock lock(mutex_);
  if (settingsDirty_) persistLocked(settings::kPartPump);  // offene Änderungen gehören zum bisherigen Slot
  saveFilterLocked();
  teach_.cancel();
  timer_.reset();
  loadSlotLocked(slot);
  loadFilterLocked();
  applyVibrationLocked();
  settings::saveActiveSlot(activeSlot_);
}

bool App::cmdRenameSlot(uint8_t slot, const String& name) {
  if (slot >= cfg::kProfileSlots) return false;
  Lock lock(mutex_);
  String n = name;
  n.trim();
  if (n.isEmpty()) return false;
  if (slot == activeSlot_) {
    strlcpy(slotName_, n.c_str(), sizeof(slotName_));
    return persistLocked(settings::kPartPump);
  }
  settings::loadSlot(slot, slotBuf());
  strlcpy(slotBuf().name, n.c_str(), sizeof(slotBuf().name));
  const bool ok = settings::saveSlot(slot, slotBuf(), settings::kPartPump);  // Name liegt in der Pumpen-Datei
  summarize(slotBuf(), ok, summaries_[slot]);
  return ok;
}

const char* App::grinderNameLocked(uint8_t index) const {
  const settings::GearLink& link = summaries_[activeSlot_].gear;
  return index == 0 && link.grinderLinked && link.grinder[0] ? link.grinder : grinders_.names[index];
}

void App::reloadLocked() {
  teach_.cancel();
  loadSlotLocked(activeSlot_);
  applyVibrationLocked();
  refreshSummariesLocked();
}

void App::applyVibrationLocked() {
  const vibration::Config now = vibration::config();
  uint8_t mode;
  vibration::Config c;
  if (!settings::loadVibration(activeSlot_, mode, c.thresholdDb)) {
    settings::saveVibration(activeSlot_, static_cast<uint8_t>(now.mode), now.thresholdDb);  // Maschine übernimmt, was bisher galt
    return;
  }
  c.mode = static_cast<vibration::Mode>(mode);
  if (c.mode != now.mode || fabsf(c.thresholdDb - now.thresholdDb) > 0.01f) vibration::setConfig(c);
}

void App::cmdSetVibration(const vibration::Config& c) {
  Lock lock(mutex_);
  vibration::setConfig(c);
  const vibration::Config now = vibration::config();  // begrenzt
  settings::saveVibration(activeSlot_, static_cast<uint8_t>(now.mode), now.thresholdDb);
}

bool App::cmdLinkSlot(uint8_t slot, const settings::GearLink& link, const String& name) {
  if (slot >= cfg::kProfileSlots) return false;
  {
    Lock lock(mutex_);
    const settings::GearLink& g = summaries_[slot].gear;
    if (g.setupId != link.setupId || g.machineId != link.machineId || g.grinderId != link.grinderId ||
        strcmp(g.machine, link.machine) || strcmp(g.grinder, link.grinder)) {
      if (settingsDirty_) persistLocked(settings::kPartPump);
      if (!settings::linkSlot(slot, link)) {
        Serial.printf("[profil] FEHLER: Slot %u nicht zugeordnet\n", slot + 1);
        return false;
      }
      reloadLocked();
    }
  }
  return name.isEmpty() || cmdRenameSlot(slot, name);
}

bool App::cmdLinkGrinder(uint8_t index) {
  Lock lock(mutex_);
  if (settingsDirty_) persistLocked(settings::kPartPump);
  const bool ok = settings::linkGrinder(activeSlot_, index);
  reloadLocked();
  return ok;
}

bool App::cmdForgetGear(uint32_t id, bool grinder) {
  Lock lock(mutex_);
  if (settingsDirty_) persistLocked(settings::kPartPump);
  const bool ok = grinder ? settings::forgetGrinder(id) : settings::forgetMachine(id);
  reloadLocked();
  detector_.reset();
  return ok;
}

bool App::idle() {
  Lock lock(mutex_);
  return !timer_.running() && teach_.phase() == TeachPhase::Idle;
}

bool App::packSound(soundsync::Kind kind, uint32_t id, uint8_t slot, std::vector<uint8_t>& out) {
  Lock lock(mutex_);
  if (timer_.running() || teach_.phase() != TeachPhase::Idle) return false;
  if (settingsDirty_) persistLocked(settings::kPartPump);
  return settings::packSound(kind, id, slot, out);
}

bool App::cmdUnpackSound(soundsync::Kind kind, uint32_t id, uint8_t slot, const std::vector<uint8_t>& in) {
  Lock lock(mutex_);
  if (timer_.running() || teach_.phase() != TeachPhase::Idle) return false;
  if (settingsDirty_) persistLocked(settings::kPartPump);
  const bool ok = settings::unpackSound(kind, id, slot, in);
  reloadLocked();
  return ok;
}

bool App::cmdDeleteSlot(uint8_t slot, bool keepSetup) {
  if (slot >= cfg::kProfileSlots) return false;
  Lock lock(mutex_);
  // Der aktive bleibt bei seinem Setup, nur die Aufnahmen sind weg
  const settings::GearLink keep = keepSetup && slot == activeSlot_ ? summaries_[slot].gear : settings::GearLink{};
  char name[ProfileSlot::kNameLen];
  memcpy(name, summaries_[slot].name, sizeof(name));
  bool ok = settings::deleteSlot(slot);
  if (!keep.setupId) {  // der nächste, der den Platz bekommt, fängt mit Espresso an
    settings::saveFilter(slot, settings::FilterSetup{});
    if (slot == activeSlot_) {
      timer_.reset();
      loadFilterLocked();
    }
  }
  if (slot == activeSlot_) {
    settingsDirty_ = false;
    if (keep.setupId) ok = settings::linkSlot(slot, keep) && ok;
    reloadLocked();
    if (keep.setupId) {
      memcpy(slotName_, name, sizeof(slotName_));
      ok = persistLocked(settings::kPartPump) && ok;
    }
  } else {
    refreshSummariesLocked();
  }
  return ok;
}

ProfileSlot& App::slotLocked(uint8_t slot) {
  ProfileSlot& s = slotBuf();
  if (slot == activeSlot_) {  // aktiver Slot: aktueller Stand (auch ungespeicherte Einstellungen)
    memcpy(s.name, slotName_, sizeof(s.name));
    s.pump = profile_;
    s.noise = noise_;
    s.settings = settings_;
    s.grinders = grinders_;
  } else {
    settings::loadSlot(slot, s);
  }
  return s;
}

bool App::exportSlot(uint8_t slot, String& name, String& pump, String& grinders, String& noise, String& training) {
  if (slot >= cfg::kProfileSlots) return false;
  Lock lock(mutex_);
  const ProfileSlot& s = slotLocked(slot);
  name = s.name;
  // Trainingsdaten: aktiver Slot aus dem Speicher, sonst aus der Datei
  classifier::TrainingSet other;
  if (slot != activeSlot_) settings::loadTraining(slot, other);
  return settings::encodePart(s, settings::kPartPump, pump) &&
         settings::encodePart(s, settings::kPartGrinders, grinders) &&
         settings::encodePart(s, settings::kPartNoise, noise) &&
         settings::encodeTraining(slot == activeSlot_ ? training_ : other, training);
}

bool App::slotText(uint8_t slot, String& out) {
  if (slot >= cfg::kProfileSlots) return false;
  Lock lock(mutex_);
  const ProfileSlot& s = slotLocked(slot);
  // Trainingsdaten: aktiver Slot aus dem Speicher, sonst aus der Datei
  classifier::TrainingSet other;
  if (slot != activeSlot_) settings::loadTraining(slot, other);
  const classifier::TrainingSet& t = slot == activeSlot_ ? training_ : other;
  char buf[220];
  auto add = [&](const char* fmt, auto... args) {
    snprintf(buf, sizeof(buf), fmt, args...);
    out += buf;
    out += '\n';
  };
  // Aufnahmen und Klangbilder der KI je Eintrag
  auto training = [&](classifier::Kind kind, uint8_t index) {
    size_t records = 0, frames = 0;
    for (const classifier::Record& r : t.records) {
      if (r.kind == kind && (kind == classifier::Kind::Pump || kind == classifier::Kind::Background || r.index == index)) {
        ++records;
        frames += r.count();
      }
    }
    char b[64];
    snprintf(b, sizeof(b), "KI: %u Aufnahme(n), %u Klangbilder", (unsigned)records, (unsigned)frames);
    return String(b);
  };
  auto sound = [&](const char* title, const NoiseProfile::Entry& e, classifier::Kind kind, uint8_t index) {
    add("%s: eigener Hintergrund %.1f dBFS, Pegel %.1f dBFS (Abstand %.1f dB), Mikrofon-Verstärkung %.0f – %s",
        title, e.bgRmsDb, e.levelDb, e.levelDb - e.bgRmsDb, e.micGain, training(kind, index).c_str());
  };

  out = "";
  add("Setup %u: %s%s", slot + 1, s.name, slot == activeSlot_ ? "  (aktiv)" : "");
  add("Firmware %s", cfg::kFirmwareVersion);

  const PumpProfile& p = s.pump;
  add("\n== Pumpe ==");
  if (p.isDefault()) {
    add("Standardprofil (noch kein Teach) – erkannt wird jedes gleichmäßige Geräusch über dem Raumpegel.");
  } else {
    add("Aufnahmen %u, Qualität %.0f/100, Mikrofon-Verstärkung %.0f", p.recordings, p.quality, p.micGain);
    add("Hintergrund %.1f dBFS, Pumpe (leiser Teil) %.1f dBFS, Abstand %.1f dB", p.bgRmsDb, p.pumpRmsDb,
        p.pumpRmsDb - p.bgRmsDb);
    add("Max. Pegelschwankung %.1f dB", p.steadyThreshold);
  }
  add("%s", training(classifier::Kind::Pump, 0).c_str());

  const DetectorSettings& st = s.settings;
  add("\n== Einstellungen ==");
  add("Pegel-Schwelle %.2f, KI-Wahrscheinlichkeit Start %.0f %% / Halten %.0f %%", st.levelThreshold,
      cfg::kClsMinProb * 100.0f, cfg::kClsHoldProb * 100.0f);
  add("Einschaltverzögerung %u ms, Ausschaltverzögerung %u ms, Mindestdauer %.0f s", st.onDelayMs,
      st.offDelayMs, st.minShotSeconds);

  add("\n== Mühlen: %u ==", s.grinders.count);
  for (uint8_t i = 0; i < s.grinders.count; ++i) {
    sound((String("\"") + s.grinders.names[i] + "\"").c_str(), s.grinders.entries[i], classifier::Kind::Grinder, i);
  }
  add("\n== Störgeräusche: %u ==", s.noise.count);
  for (uint8_t i = 0; i < s.noise.count; ++i) {
    sound((TR("Störgeräusch ", "Noise ", "Bruit ", "Ruido ", "Rumore ") + String(i + 1)).c_str(), s.noise.entries[i], classifier::Kind::Noise, i);
  }
  add("\n== Ruhe ==");
  add("%s (aus den Hintergrund-Phasen der Teachs)", training(classifier::Kind::Background, 0).c_str());
  return true;
}

bool App::cmdImportSlot(uint8_t slot, uint8_t parts, const String& pump, const String& grinders,
                        const String& noise, const String& training) {
  parts &= settings::kPartAll;
  if (slot >= cfg::kProfileSlots || !parts) return false;
  Lock lock(mutex_);
  // Quelle in einen eigenen (PSRAM-)Puffer lesen
  static ProfileSlot* src = [] {
    void* mem = heap_caps_malloc(sizeof(ProfileSlot), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return new (mem ? mem : malloc(sizeof(ProfileSlot))) ProfileSlot();
  }();
  settings::defaultSlot(slot, *src);
  const struct { uint8_t part; const String& text; } in[] = {
      {settings::kPartPump, pump}, {settings::kPartGrinders, grinders}, {settings::kPartNoise, noise}};
  for (const auto& i : in) {
    if ((parts & i.part) && !settings::decodePart(i.text, i.part, *src)) return false;
  }
  // Ziel: aktueller Stand des Slots, nur die gewählten Teile ersetzen
  if (slot == activeSlot_ && settingsDirty_) persistLocked(settings::kPartPump);
  ProfileSlot& dst = slotLocked(slot);
  if (parts & settings::kPartPump) {
    if (!summaries_[slot].setupId) memcpy(dst.name, src->name, sizeof(dst.name));  // sonst gilt der Name des Setups
    dst.pump = src->pump;
    dst.settings = src->settings;
  }
  if (parts & settings::kPartGrinders) dst.grinders = src->grinders;
  if (parts & settings::kPartNoise) dst.noise = src->noise;
  const bool ok = settings::saveSlot(slot, dst, parts);
  summarize(dst, ok, summaries_[slot]);
  // KI-Trainingsdaten der importierten Teile: aus der Datei übernehmen (falls
  // mitgeliefert und gewählt), sonst verwerfen – passend zu den neuen Einträgen.
  if (ok) {
    classifier::TrainingSet t, imported;
    settings::loadTraining(slot, t);
    const bool withTraining = !training.isEmpty() && settings::decodeTraining(training, imported);
    const struct { uint8_t part; classifier::Kind kind; } map[] = {
        {settings::kPartPump, classifier::Kind::Pump},
        {settings::kPartGrinders, classifier::Kind::Grinder},
        {settings::kPartNoise, classifier::Kind::Noise}};
    for (const auto& m : map) {
      if (!(parts & m.part)) continue;
      t.removeKind(m.kind);
      if (!withTraining) continue;
      for (classifier::Record& r : imported.records) {
        if (r.kind == m.kind) t.records.push_back(r);
      }
    }
    // Ruhe-Klangbilder gehören zur Aufnahme der Pumpe -> mit ihr übernehmen
    if (withTraining && (parts & settings::kPartPump)) {
      t.removeKind(classifier::Kind::Background);
      for (classifier::Record& r : imported.records) {
        if (r.kind == classifier::Kind::Background) t.records.push_back(r);
      }
    }
    settings::saveTraining(slot, t);
  }
  if (ok && slot == activeSlot_) {
    teach_.cancel();
    loadSlotLocked(slot);
  }
  Serial.printf("[profil] Import in Slot %u: %s%s%s%s\n", slot + 1, (parts & settings::kPartPump) ? "Pumpe " : "",
                (parts & settings::kPartGrinders) ? "Mühlen " : "", (parts & settings::kPartNoise) ? "Störgeräusche" : "",
                ok ? "" : " – FEHLER");
  return ok;
}

void App::learnFromTeachLocked(classifier::Kind kind, uint8_t index, bool replaceKind) {
  // Je Klasse 5 Aufnahmen (z. B. 1× Ersetzen + 4× Ergänzen), Ruhe aus den letzten 10
  // Teachs; erst darüber verdrängt eine neue Aufnahme die älteste.
  auto maxPer = [](classifier::Kind k) -> size_t {
    return k == classifier::Kind::Background ? cfg::kClsMaxBackground : cfg::kClsMaxRecords;
  };
  if (replaceKind) training_.removeKind(kind);
  classifier::Record rec;
  rec.kind = kind;
  rec.index = index;
  teach_.trainingFrames(false, rec.frames, classifier::kMaxFramesPerRecord);
  if (rec.count()) training_.add(std::move(rec), maxPer(kind));
  classifier::Record bg;
  bg.kind = classifier::Kind::Background;
  teach_.trainingFrames(true, bg.frames, classifier::kMaxFramesPerRecord);
  if (bg.count()) training_.add(std::move(bg), maxPer(classifier::Kind::Background));
  retrainLocked(true);
}

void App::retrainLocked(bool save) {
  if (save) settings::saveTraining(activeSlot_, training_);
  const uint32_t t0 = millis();
  classifier_.train(training_);
  detector_.reset();
  Serial.printf("[ki] %s: %u Klassen, %u Klangbilder, Trefferquote %.0f %% (%lu ms)\n",
                classifier_.ready() ? "trainiert" : "nicht einsatzbereit", (unsigned)classifier_.classCount(),
                (unsigned)classifier_.frameCount(), classifier_.accuracy() * 100.0f,
                (unsigned long)(millis() - t0));
}

void App::cmdSetMicGain(uint8_t gain) {
  gain = constrain(gain, cfg::kMicGainMin, cfg::kMicGainMax);
  settings::saveMicGain(gain);
  requestedGain_ = gain;  // Audio-Task übernimmt beim nächsten Durchlauf
}
