// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file teach_mode.cpp
 * @brief Implementierung des Teach-Modus und der Qualitätsbewertung.
 */
#include "teach_mode.h"
#include "i18n.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <stdarg.h>

#include <algorithm>
#include <vector>

#include "pump_detector.h"

// ---------------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------------
namespace {

/// Großen Puffer bevorzugt im PSRAM anlegen.
void* allocLarge(size_t bytes) {
  void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : malloc(bytes);
}

/// Perzentil (q = 0..1) einer Werteliste. Verändert die Reihenfolge.
float percentile(std::vector<float>& v, float q) {
  if (v.empty()) return 0.0f;
  const size_t idx = std::min(v.size() - 1, static_cast<size_t>(q * (v.size() - 1) + 0.5f));
  std::nth_element(v.begin(), v.begin() + idx, v.end());
  return v[idx];
}

/// Mittelwert und Standardabweichung der Pegel einer Frame-Liste.
void rmsStats(const AudioFrame* frames, size_t n, float& mean, float& stdDev) {
  if (n == 0) { mean = -90.0f; stdDev = 0.0f; return; }
  double sum = 0.0, sq = 0.0;
  for (size_t i = 0; i < n; ++i) {
    sum += frames[i].rmsDb;
    sq += frames[i].rmsDb * frames[i].rmsDb;
  }
  mean = static_cast<float>(sum / n);
  stdDev = sqrtf(fmaxf(static_cast<float>(sq / n) - mean * mean, 0.0f));
}

/// Mittlerer Übersteuerungsanteil einer Frame-Liste.
float meanClip(const AudioFrame* frames, size_t n) {
  double sum = 0.0;
  for (size_t i = 0; i < n; ++i) sum += frames[i].clipRatio;
  return n ? static_cast<float>(sum / n) : 0.0f;
}

/// Lineare Abbildung von x aus [a,b] auf [0,1], begrenzt.
float ramp(float x, float a, float b) {
  return constrain((x - a) / (b - a), 0.0f, 1.0f);
}

}  // namespace

// ---------------------------------------------------------------------------
// TeachResult
// ---------------------------------------------------------------------------
void TeachResult::addMessage(const char* fmt, ...) {
  if (messageCount >= kMaxMessages) return;
  va_list args;
  va_start(args, fmt);
  vsnprintf(messages[messageCount], kMessageLen, fmt, args);
  va_end(args);
  ++messageCount;
}

// ---------------------------------------------------------------------------
// TeachController
// ---------------------------------------------------------------------------
void TeachController::begin() {
  // Pumpe: bis 60 s ≈ 1900 Frames -> ~330 kB Merkmale.
  bgFrames_ = static_cast<AudioFrame*>(allocLarge(sizeof(AudioFrame) * cfg::kTeachMaxBgFrames));
  pumpFrames_ = static_cast<AudioFrame*>(allocLarge(sizeof(AudioFrame) * cfg::kTeachMaxPumpFrames));
}

void TeachController::start(uint32_t nowMs, TeachMode mode, const DetectorSettings& current,
                            const PumpProfile& profile, const GrinderProfile* grinders, uint8_t noiseCount,
                            const classifier::Classifier* cls, float gain) {
  mode_ = mode;
  grinders_ = grinders;
  noiseCount_ = noiseCount;
  classifier_ = cls;
  gain_ = gain;
  clearResult();
  settings_ = current;
  currentProfile_ = profile;
  pumpCount_ = 0;
  triggerFrames_ = 0;
  recordedMs_ = 0;
  finishRequested_ = false;

  // Jedes Geräusch nimmt seine eigene Ruhe auf -> keine Abhängigkeit vom
  // Hintergrund anderer Aufnahmen oder des Pumpenprofils.
  bgCount_ = 0;
  bgRmsDb_ = -90.0f;
  enterPhase(TeachPhase::Background, nowMs);
  if (!bgFrames_ || !pumpFrames_) {
    fail(TR("Nicht genug Speicher für die Aufnahme (PSRAM).", "Not enough memory for the recording (PSRAM).", "Mémoire insuffisante pour l’enregistrement (PSRAM).", "Memoria insuficiente para la grabación (PSRAM).", "Memoria insufficiente per la registrazione (PSRAM)."));
  }
}

void TeachController::clearResult() {
  resetInPlace(result_);  // ~1,4 kB – kein Temporärobjekt auf dem Stack
  result_.mode = mode_;
}

void TeachController::cancel() {
  phase_ = TeachPhase::Idle;
  progress_ = 0.0f;
}

void TeachController::enterPhase(TeachPhase p, uint32_t nowMs) {
  phase_ = p;
  phaseStartMs_ = nowMs;
  progress_ = 0.0f;
}

const char* TeachController::modeName(TeachMode m) {
  switch (m) {
    case TeachMode::Pump:       return "pump";
    case TeachMode::Noise:      return "noise";
    case TeachMode::Grinder:    return "grinder";
  }
  return "pump";
}

TeachMode TeachController::modeFromName(const char* name) {
  for (TeachMode m : {TeachMode::Noise, TeachMode::Grinder}) {
    if (strcmp(name, modeName(m)) == 0) return m;
  }
  return TeachMode::Pump;
}

const char* TeachController::phaseName(TeachPhase p) {
  switch (p) {
    case TeachPhase::Idle:       return "idle";
    case TeachPhase::Background: return "background";
    case TeachPhase::WaitPump:   return "waitPump";
    case TeachPhase::RecordPump: return "recordPump";
    case TeachPhase::Done:       return "done";
  }
  return "?";
}

const char* TeachController::instruction() const {
  const bool error = result_.quality == TeachQuality::Error;
  if (isNoiseMode(mode_)) {
    const bool grinder = mode_ == TeachMode::Grinder;
    switch (phase_) {
      case TeachPhase::Background:
        return grinder ? TR("Schritt 1/3: Ruhe bitte! Mühle und Maschine AUS – Hintergrund wird aufgenommen.", "Step 1/3: Quiet please! Grinder and machine OFF – recording background.", "Étape 1/3 : silence ! Moulin et machine ÉTEINTS – enregistrement du fond.", "Paso 1/3: ¡silencio! Molino y máquina APAGADOS – grabando el fondo.", "Passo 1/3: silenzio! Macinino e macchina SPENTI – registrazione del fondo.")
                       : TR("Schritt 1/3: Ruhe bitte! Gerät noch AUS – Hintergrund wird aufgenommen.", "Step 1/3: Quiet please! Device still OFF – recording background.", "Étape 1/3 : silence ! Appareil encore ÉTEINT – enregistrement du fond.", "Paso 1/3: ¡silencio! Aparato aún APAGADO – grabando el fondo.", "Passo 1/3: silenzio! Apparecchio ancora SPENTO – registrazione del fondo.");
      case TeachPhase::WaitPump:
        return grinder ? TR("Schritt 2/3: Jetzt die MÜHLE mahlen lassen.", "Step 2/3: Now let the GRINDER grind.", "Étape 2/3 : faites maintenant moudre le MOULIN.", "Paso 2/3: ahora deja moler el MOLINO.", "Passo 2/3: ora fai macinare il MACININO.")
                       : TR("Schritt 2/3: Jetzt das Störgeräusch einschalten (z. B. Milchaufschäumer).", "Step 2/3: Now switch on the noise source (e.g. milk frother).", "Étape 2/3 : allumez maintenant la source de bruit (p. ex. mousseur à lait).", "Paso 2/3: enciende ahora la fuente de ruido (p. ej. espumador).", "Passo 2/3: ora accendi la fonte di rumore (es. montalatte).");
      case TeachPhase::RecordPump:
        return grinder ? TR("Schritt 3/3: Aufnahme läuft – normal mahlen, danach ausschalten.", "Step 3/3: Recording – grind as usual, then switch off.", "Étape 3/3 : enregistrement – moudre normalement, puis éteindre.", "Paso 3/3: grabando – muele con normalidad y luego apaga.", "Passo 3/3: registrazione – macina normalmente, poi spegni.")
                       : TR("Schritt 3/3: Aufnahme läuft – Gerät normal laufen lassen, danach ausschalten.", "Step 3/3: Recording – let the device run as usual, then switch off.", "Étape 3/3 : enregistrement – laisser fonctionner l’appareil, puis éteindre.", "Paso 3/3: grabando – deja funcionar el aparato y luego apágalo.", "Passo 3/3: registrazione – lascia funzionare l’apparecchio, poi spegni.");
      case TeachPhase::Done:
        return error ? TR("Aufnahme nicht verwendbar – bitte wiederholen.", "Recording not usable – please repeat.", "Enregistrement inutilisable – veuillez recommencer.", "Grabación no utilizable – repítela.", "Registrazione non utilizzabile – ripeti.")
                     : grinder ? TR("Aufnahme fertig – als Mühle speichern oder ergänzen?", "Recording done – save as grinder or add?", "Enregistrement terminé – enregistrer comme moulin ou ajouter ?", "Grabación lista – ¿guardar como molino o añadir?", "Registrazione pronta – salvare come macinino o aggiungere?")
                               : TR("Aufnahme fertig – Störgeräusch speichern oder ergänzen?", "Recording done – save noise or add?", "Enregistrement terminé – enregistrer le bruit ou ajouter ?", "Grabación lista – ¿guardar ruido o añadir?", "Registrazione pronta – salvare il rumore o aggiungere?");
      default:
        break;
    }
  }
  switch (phase_) {
    case TeachPhase::Idle:
      return TR("Teach-Modus nicht aktiv.", "Teach mode not active.", "Mode apprentissage inactif.", "Modo aprendizaje no activo.", "Modalità apprendimento non attiva.");
    case TeachPhase::Background:
      return TR("Schritt 1/3: Ruhe bitte! Pumpe AUS lassen – Hintergrund wird aufgenommen.", "Step 1/3: Quiet please! Keep the pump OFF – recording background.", "Étape 1/3 : silence ! Laisser la pompe ÉTEINTE – enregistrement du fond.", "Paso 1/3: ¡silencio! Deja la bomba APAGADA – grabando el fondo.", "Passo 1/3: silenzio! Lascia la pompa SPENTA – registrazione del fondo.");
    case TeachPhase::WaitPump:
      return TR("Schritt 2/3: Jetzt einen normalen BEZUG starten (am besten mit Kaffee).", "Step 2/3: Now start a normal SHOT (ideally with coffee).", "Étape 2/3 : lancez maintenant une EXTRACTION normale (idéalement avec café).", "Paso 2/3: inicia ahora una EXTRACCIÓN normal (mejor con café).", "Passo 2/3: avvia ora un’EROGAZIONE normale (meglio con caffè).");
    case TeachPhase::RecordPump:
      return TR("Schritt 3/3: Aufnahme läuft – Bezug wie gewohnt beenden. Endet automatisch, wenn die Pumpe aus ist.", "Step 3/3: Recording – end the shot as usual. Stops automatically when the pump is off.", "Étape 3/3 : enregistrement – terminer l’extraction comme d’habitude. S’arrête automatiquement quand la pompe s’arrête.", "Paso 3/3: grabando – termina la extracción como siempre. Se detiene sola al apagarse la bomba.", "Passo 3/3: registrazione – termina l’erogazione come sempre. Si ferma da sola quando la pompa si spegne.");
    case TeachPhase::Done:
      return error ? TR("Aufnahme nicht verwendbar – bitte wiederholen.", "Recording not usable – please repeat.", "Enregistrement inutilisable – veuillez recommencer.", "Grabación no utilizable – repítela.", "Registrazione non utilizzabile – ripeti.")
                   : TR("Aufnahme fertig – bisherige ersetzen oder ergänzen.", "Recording done – replace the previous ones or add to them.", "Enregistrement terminé – remplacer ou compléter les précédents.", "Grabación lista – sustituir o completar las anteriores.", "Registrazione pronta – sostituisci o integra le precedenti.");
  }
  return "";
}

void TeachController::process(const AudioFrame& f) {
  if (!recording()) return;

  liveRmsDb_ = f.rmsDb;
  const uint32_t elapsed = f.timestampMs - phaseStartMs_;

  switch (phase_) {
    case TeachPhase::Background: {
      // Erste Millisekunden verwerfen: Geräusch der Touch-Berührung o. ä.
      if (elapsed >= cfg::kTeachBackgroundSkipMs && bgCount_ < cfg::kTeachMaxBgFrames) {
        bgFrames_[bgCount_++] = f;
      }
      progress_ = constrain(static_cast<float>(elapsed) / cfg::kTeachBackgroundMs, 0.0f, 1.0f);
      if (elapsed >= cfg::kTeachBackgroundMs) {
        finishBackground();
        if (phase_ == TeachPhase::Background) enterPhase(TeachPhase::WaitPump, f.timestampMs);
      }
      break;
    }

    case TeachPhase::WaitPump: {
      // Pumpe gilt als eingeschaltet, wenn der Pegel einige Frames in Folge
      // deutlich über dem Hintergrund liegt.
      if (f.rmsDb >= bgRmsDb_ + cfg::kTeachPumpTriggerDb) {
        if (++triggerFrames_ >= cfg::kTeachPumpTriggerFrames) {
          enterPhase(TeachPhase::RecordPump, f.timestampMs);
          lastLoudMs_ = f.timestampMs;
          lastLoudIndex_ = 0;
          break;
        }
      } else {
        triggerFrames_ = 0;
      }
      progress_ = constrain(static_cast<float>(elapsed) / cfg::kTeachWaitPumpTimeoutMs, 0.0f, 1.0f);
      if (elapsed >= cfg::kTeachWaitPumpTimeoutMs) {
        fail(TR("Nichts gehört: Der Pegel stieg in %u s nicht um mindestens %.0f dB über den Hintergrund (%.1f dBFS).", "Nothing heard: in %u s the level did not rise at least %.0f dB above the background (%.1f dBFS).", "Rien entendu : en %u s le niveau n’a pas dépassé le fond d’au moins %.0f dB (%.1f dBFS).", "No se oyó nada: en %u s el nivel no superó el fondo en al menos %.0f dB (%.1f dBFS).", "Nessun suono: in %u s il livello non ha superato il fondo di almeno %.0f dB (%.1f dBFS)."),
             (unsigned)(cfg::kTeachWaitPumpTimeoutMs / 1000), cfg::kTeachPumpTriggerDb, bgRmsDb_);
        result_.addMessage(!isNoiseMode(mode_)
            ? TR("Tipp: Gerät näher an die Maschine stellen (Pumpe sitzt meist unten/hinten) und die Pumpe während Schritt 2 einschalten.", "Tip: place the device closer to the machine (the pump is usually at the bottom/back) and switch the pump on during step 2.", "Astuce : rapprocher l’appareil de la machine (la pompe est souvent en bas/derrière) et lancer la pompe pendant l’étape 2.", "Consejo: acerca el aparato a la máquina (la bomba suele estar abajo/detrás) y enciende la bomba en el paso 2.", "Suggerimento: avvicina l’apparecchio alla macchina (la pompa è di solito in basso/dietro) e accendi la pompa nel passo 2.")
            : TR("Tipp: Das Geräusch während Schritt 2 einschalten. Ist es sehr leise, stört es die Erkennung ohnehin nicht.", "Tip: switch the noise on during step 2. If it is very quiet, it will not disturb detection anyway.", "Astuce : lancer le bruit pendant l’étape 2. S’il est très faible, il ne gêne de toute façon pas la détection.", "Consejo: enciende el ruido en el paso 2. Si es muy débil, no molesta a la detección.", "Suggerimento: accendi il rumore nel passo 2. Se è molto debole non disturba comunque il rilevamento."));
      }
      break;
    }

    case TeachPhase::RecordPump: {
      recordedMs_ = elapsed;
      if (elapsed >= cfg::kTeachPumpSkipMs && pumpCount_ < cfg::kTeachMaxPumpFrames) {
        pumpFrames_[pumpCount_++] = f;
      }
      // Ende erkennen: Pumpe lange genug still (Pausen der Pre-Infusion
      // werden überbrückt), Puffer voll oder Maximaldauer erreicht.
      if (f.rmsDb >= bgRmsDb_ + cfg::kTeachActiveDb) {
        lastLoudMs_ = f.timestampMs;
        lastLoudIndex_ = pumpCount_;
      }
      // Störgeräusche (Mühle) haben keine Pre-Infusion -> kürzere Stille genügt.
      const bool noise = isNoiseMode(mode_);
      const uint32_t silenceMs = noise ? cfg::kTeachNoiseStopSilenceMs : cfg::kTeachStopSilenceMs;
      const uint32_t maxMs = noise ? cfg::kTeachNoiseMaxMs : cfg::kTeachPumpMaxMs;
      progress_ = constrain(static_cast<float>(elapsed) / maxMs, 0.0f, 1.0f);
      if (finishRequested_ || f.timestampMs - lastLoudMs_ >= silenceMs || elapsed >= maxMs ||
          pumpCount_ >= cfg::kTeachMaxPumpFrames) {
        if (noise) {
          analyzeNoise();
        } else {
          analyzePump();
        }
      }
      break;
    }

    default:
      break;
  }
}

void TeachController::trainingFrames(bool background, std::vector<int8_t>& out, size_t maxFrames) const {
  out.clear();
  const AudioFrame* frames = background ? bgFrames_ : pumpFrames_;
  const size_t n = background ? bgCount_ : pumpCount_;
  if (!frames || !n || !maxFrames) return;
  // Hörbare Frames der Aufnahme (wie in der Auswertung); Ruhe: alle
  std::vector<size_t> use;
  use.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    if (background || frames[i].rmsDb >= bgRmsDb_ + cfg::kTeachActiveDb) use.push_back(i);
  }
  const size_t take = use.size() < maxFrames ? use.size() : maxFrames;
  out.resize(take * cfg::kNumBands);
  for (size_t k = 0; k < take; ++k) {
    const size_t i = use[k * use.size() / take];  // gleichmäßig verteilt
    classifier::quantizeShape(frames[i].bandDb, &out[k * cfg::kNumBands]);
  }
}

void TeachController::fail(const char* fmt, ...) {
  clearResult();
  result_.quality = TeachQuality::Error;
  result_.score = 0;
  va_list args;
  va_start(args, fmt);
  vsnprintf(result_.messages[0], TeachResult::kMessageLen, fmt, args);
  va_end(args);
  result_.messageCount = 1;
  phase_ = TeachPhase::Done;
  progress_ = 1.0f;
}

void TeachController::finishBackground() {
  float stdDev;
  rmsStats(bgFrames_, bgCount_, bgRmsDb_, stdDev);

  // Bereits hier abbrechen, wenn der Hintergrund unbrauchbar ist – sonst würde
  // der Benutzer unnötig auf die Pumpe warten.
  if (bgCount_ < 10) {
    fail(TR("Hintergrundaufnahme fehlgeschlagen (zu wenige Audiodaten). Mikrofon prüfen.", "Background recording failed (too little audio data). Check the microphone.", "Échec de l’enregistrement du fond (trop peu de données audio). Vérifier le micro.", "Error al grabar el fondo (pocos datos de audio). Revisa el micrófono.", "Registrazione del fondo non riuscita (pochi dati audio). Controlla il microfono."));
    return;
  }
  const float clip = meanClip(bgFrames_, bgCount_);
  if (clip > cfg::kQualMaxClipRatio) {
    fail(TR("Hintergrund übersteuert (%.1f %% der Samples) – lautes Störgeräusch während Schritt 1. Alles aus? Bitte in Ruhe wiederholen.", "Background clipping (%.1f %% of samples) – loud noise during step 1. Everything off? Please repeat in silence.", "Fond saturé (%.1f %% des échantillons) – bruit fort pendant l’étape 1. Tout est éteint ? Recommencer au calme.", "Fondo saturado (%.1f %% de las muestras) – ruido fuerte en el paso 1. ¿Todo apagado? Repite en silencio.", "Fondo saturato (%.1f %% dei campioni) – rumore forte nel passo 1. Tutto spento? Ripeti in silenzio."), clip * 100.0f);
  }
}

void TeachController::classifyRecording(const std::vector<size_t>& active) {
  TeachResult& r = result_;
  const classifier::Classifier* cls = classifier_;
  r.clsReady = cls && cls->ready() && !active.empty();
  if (!r.clsReady) return;

  // Welche Mühle / welches Störgeräusch hört die KI am häufigsten?
  size_t grinderHits[cfg::kMaxGrinders] = {}, noiseHits[cfg::kMaxNoises] = {}, pumpHits = 0, quietHits = 0;
  for (size_t i : active) {
    const classifier::Result c = cls->classify(pumpFrames_[i].bandDb);
    if (c.kind == classifier::Kind::Pump) ++pumpHits;
    if (c.kind == classifier::Kind::Background) ++quietHits;
    if (c.kind == classifier::Kind::Grinder && c.known() && c.index < cfg::kMaxGrinders) ++grinderHits[c.index];
    if (c.kind == classifier::Kind::Noise && c.index < cfg::kMaxNoises) ++noiseHits[c.index];
  }
  auto best = [&](const size_t* hits, size_t count, int8_t& match, float& share) {
    for (size_t k = 0; k < count; ++k) {
      const float sh = static_cast<float>(hits[k]) / active.size();
      if (sh > share) {
        share = sh;
        match = static_cast<int8_t>(k);
      }
    }
    // Eindeutig nur ab 20 % der Klangbilder; mit genau einem Eintrag ist es dieser.
    if (share < 0.2f) match = count == 1 ? 0 : -1;
  };
  best(grinderHits, grinders_ ? grinders_->count : 0, r.grinderMatch, r.grinderMatchShare);
  best(noiseHits, noiseCount_, r.noiseMatch, r.noiseMatchShare);

  // Und was anderer Art als diese Aufnahme?
  auto other = [&](classifier::Kind kind, uint8_t index, size_t hits) {
    const float share = static_cast<float>(hits) / active.size();
    if (share <= r.otherShare) return;
    r.otherKind = kind;
    r.otherIndex = index;
    r.otherShare = share;
  };
  other(classifier::Kind::Background, 0, quietHits);
  if (mode_ != TeachMode::Pump) other(classifier::Kind::Pump, 0, pumpHits);
  if (mode_ != TeachMode::Grinder) {
    for (uint8_t k = 0; k < cfg::kMaxGrinders; ++k) other(classifier::Kind::Grinder, k, grinderHits[k]);
  }
  if (mode_ != TeachMode::Noise) {
    for (uint8_t k = 0; k < cfg::kMaxNoises; ++k) other(classifier::Kind::Noise, k, noiseHits[k]);
  }
}

bool TeachController::warnSimilar() {
  TeachResult& r = result_;
  if (!r.clsReady || r.otherShare < cfg::kTeachSimilarShare) return false;
  const float share = r.otherShare * 100.0f;
  switch (r.otherKind) {
    case classifier::Kind::Background:
      r.addMessage(TR("Klingt zu %.0f %% wie Ruhe – das Geräusch hebt sich kaum ab. Näher herangehen und wiederholen.", "Sounds %.0f %% like silence – the sound barely stands out. Move closer and repeat.", "Ressemble à %.0f %% au silence – le bruit ressort à peine. Se rapprocher et recommencer.", "Suena al %.0f %% como silencio – apenas destaca. Acércate y repite.", "Suona al %.0f %% come silenzio – si distingue appena. Avvicinati e ripeti."), share);
      break;
    case classifier::Kind::Pump:
      r.addMessage(TR("Klingt zu %.0f %% wie die Pumpe – nur speichern, wenn sie gerade sicher nicht lief.", "Sounds %.0f %% like the pump – only save if it was definitely not running.", "Ressemble à %.0f %% à la pompe – n’enregistrer que si elle ne tournait vraiment pas.", "Suena al %.0f %% como la bomba – guarda solo si seguro que no funcionaba.", "Suona al %.0f %% come la pompa – salva solo se di sicuro non era in funzione."), share);
      break;
    case classifier::Kind::Grinder:
      r.addMessage(TR("Klingt zu %.0f %% wie „%s“ – nur speichern, wenn die Mühle gerade sicher nicht lief.", "Sounds %.0f %% like “%s” – only save if the grinder was definitely not running.", "Ressemble à %.0f %% à « %s » – n’enregistrer que si le moulin ne tournait vraiment pas.", "Suena al %.0f %% como «%s» – guarda solo si seguro que el molino no funcionaba.", "Suona al %.0f %% come «%s» – salva solo se il macinino di sicuro non era in funzione."), share,
                   grinders_ && r.otherIndex < grinders_->count ? grinders_->names[r.otherIndex] : "?");
      break;
    case classifier::Kind::Noise:
      r.addMessage(TR("Klingt zu %.0f %% wie Störgeräusch %d – ist das falsch eingelernt, besser löschen.", "Sounds %.0f %% like noise %d – if that was taught wrongly, better delete it.", "Ressemble à %.0f %% au bruit %d – s’il a été mal appris, mieux vaut le supprimer.", "Suena al %.0f %% como el ruido %d – si se aprendió mal, mejor bórralo.", "Suona al %.0f %% come il rumore %d – se appreso male, meglio eliminarlo."), share, r.otherIndex + 1);
      break;
  }
  return true;
}

namespace {
/// Anteil der Frames, die mit Profil p wie im Betrieb als Pumpe erkannt würden
/// (Pegel, Gleichmäßigkeit in zeitlicher Reihenfolge, KI).
float shareAsPump(const AudioFrame* frames, size_t n, const std::vector<size_t>& active, const PumpProfile& p,
                  const DetectorSettings& st, float gain, const classifier::Classifier* cls) {
  if (active.empty()) return 0.0f;
  const float off = PumpDetector::gainOffsetDb(p.micGain, gain);
  std::vector<float> steady(n);
  SteadinessTracker tr;
  for (size_t i = 0; i < n; ++i) {
    steady[i] = tr.update(frames[i].rmsDb + off, PumpDetector::isLoud(frames[i].rmsDb + off, p, st, false));
  }
  size_t hits = 0;
  for (size_t i : active) {
    const FrameScores s = PumpDetector::score(frames[i].bandDb, frames[i].rmsDb, steady[i], p, gain, cls);
    hits += PumpDetector::matches(s, p, st, false);
  }
  return static_cast<float>(hits) / active.size();
}
}  // namespace

void TeachController::analyzePump() {
  TeachResult& r = result_;
  clearResult();
  PumpProfile& p = r.profile;
  p.micGain = gain_;  // Frames kommen unverändert mit der aktuellen Verstärkung

  // Stille am Ende (Pumpe bereits aus) abschneiden.
  pumpCount_ = std::min(pumpCount_, lastLoudIndex_);

  // --- Hintergrund ------------------------------------------------------------
  rmsStats(bgFrames_, bgCount_, p.bgRmsDb, r.bgStdDb);

  // --- Hörbare Pumpen-Frames bestimmen, Pausen messen -------------------------
  const float activeLimit = p.bgRmsDb + cfg::kTeachActiveDb;
  std::vector<size_t> active;
  active.reserve(pumpCount_);
  size_t gap = 0, longestGap = 0;
  for (size_t i = 0; i < pumpCount_; ++i) {
    if (pumpFrames_[i].rmsDb >= activeLimit) {
      if (!active.empty()) longestGap = std::max(longestGap, gap);
      gap = 0;
      active.push_back(i);
    } else {
      ++gap;
    }
  }
  r.activeSeconds = active.size() * cfg::kFrameSize / static_cast<float>(cfg::kSampleRate);
  r.longestPauseMs = static_cast<uint32_t>(longestGap * cfg::kFrameSize * 1000 / cfg::kSampleRate);
  r.clipRatio = meanClip(pumpFrames_, pumpCount_);
  r.trainFrames = static_cast<uint16_t>(std::min(active.size(), classifier::kMaxFramesPerRecord));

  if (active.size() * cfg::kFrameSize * 1000 / cfg::kSampleRate < cfg::kTeachPumpMinActiveMs) {
    fail(TR("Pumpe nur %.1f s hörbar (mind. %.0f s nötig). Bezug länger laufen lassen bzw. Gerät näher an die Pumpe stellen.", "Pump audible for only %.1f s (at least %.0f s needed). Let the shot run longer or move the device closer to the pump.", "Pompe audible seulement %.1f s (au moins %.0f s requis). Prolonger l’extraction ou rapprocher l’appareil de la pompe.", "Bomba audible solo %.1f s (mín. %.0f s). Deja correr más la extracción o acerca el aparato a la bomba.", "Pompa udibile solo %.1f s (min. %.0f s). Prolunga l’erogazione o avvicina l’apparecchio alla pompa."),
         r.activeSeconds, cfg::kTeachPumpMinActiveMs / 1000.0f);
    return;
  }

  // --- Pegel: Referenz = leiser Teil der Pumpe ---------------------------------
  {
    std::vector<float> levels;
    levels.reserve(active.size());
    for (size_t i : active) levels.push_back(pumpFrames_[i].rmsDb);
    p.pumpRmsDb = percentile(levels, 0.10f);
  }
  r.snrDb = p.pumpRmsDb - p.bgRmsDb;
  p.valid = true;
  p.recordings = 1;

  // --- Gleichmäßigkeit je Frame (in zeitlicher Reihenfolge, wie im Betrieb) ----
  {
    SteadinessTracker tr;
    std::vector<float> valid;
    for (size_t i = 0, a = 0; i < pumpCount_; ++i) {
      const float st = tr.update(pumpFrames_[i].rmsDb, PumpDetector::isLoud(pumpFrames_[i].rmsDb, p, settings_, false));
      const bool isActive = a < active.size() && active[a] == i;
      if (isActive) ++a;
      if (isActive && st < SteadinessTracker::kUnsteady) valid.push_back(st);
    }
    // Schwelle: deutlich über der Schwankung der Pumpe (95 %), mind. 1,5 dB.
    r.pumpSteadiness = valid.size() >= 10 ? percentile(valid, 0.95f) : 4.0f;
    p.steadyThreshold = constrain(r.pumpSteadiness * 1.5f + 0.5f, 1.5f, 6.0f);
  }

  // Ausschaltverzögerung muss die längste Pause (Pre-Infusion) überbrücken.
  r.suggestedOffDelayMs = settings_.offDelayMs;
  if (r.longestPauseMs + 400 > settings_.offDelayMs) {
    r.suggestedOffDelayMs = static_cast<uint16_t>(std::min<uint32_t>(r.longestPauseMs + 400, 5000));
  }

  // --- Was hört die bisherige KI? (mit den neuen Pegeln) ------------------------
  classifyRecording(active);
  const bool pumpKnown = r.clsReady && classifier_->hasKind(classifier::Kind::Pump);
  if (pumpKnown) r.clsAsPump = shareAsPump(pumpFrames_, pumpCount_, active, p, settings_, gain_, classifier_);

  // --- Bewertung ------------------------------------------------------------------
  bool error = false, warning = false;
  if (r.clipRatio > cfg::kQualMaxClipRatio) {
    error = true;
    r.addMessage(TR("Übersteuert: %.1f %% der Samples am Anschlag. Gerät weiter von der Pumpe entfernt aufstellen bzw. Mikrofon-Verstärkung verringern.", "Clipping: %.1f %% of samples at full scale. Place the device further from the pump or reduce the microphone gain.", "Saturation : %.1f %% des échantillons au maximum. Éloigner l’appareil de la pompe ou réduire le gain du micro.", "Saturación: %.1f %% de las muestras al máximo. Aleja el aparato de la bomba o reduce la ganancia del micrófono.", "Saturazione: %.1f %% dei campioni al massimo. Allontana l’apparecchio dalla pompa o riduci il guadagno del microfono."), r.clipRatio * 100.0f);
  }
  if (r.snrDb < cfg::kQualMinSnrDb) {
    error = true;
    r.addMessage(TR("Pumpe im leisen Teil nur %.1f dB über dem Hintergrund (mind. %.0f dB). Näher an die Pumpe oder Störquellen (Radio, Mühle, Gespräche) abstellen.", "Pump only %.1f dB above background in its quiet part (at least %.0f dB). Move closer to the pump or switch off noise sources (radio, grinder, talking).", "Pompe seulement %.1f dB au-dessus du fond dans sa partie faible (au moins %.0f dB). Se rapprocher de la pompe ou couper les bruits (radio, moulin, conversations).", "Bomba solo %.1f dB sobre el fondo en su parte suave (mín. %.0f dB). Acércate a la bomba o apaga fuentes de ruido (radio, molino, conversaciones).", "Pompa solo %.1f dB sopra il fondo nella parte debole (min. %.0f dB). Avvicinati alla pompa o elimina i rumori (radio, macinino, conversazioni)."),
                 r.snrDb, cfg::kQualMinSnrDb);
  }
  if (!error && r.snrDb < cfg::kQualGoodSnrDb) {
    warning = true;
    r.addMessage(TR("Geringer Pegelabstand im leisen Teil (%.1f dB). Erkennung kann bei Nebengeräuschen unzuverlässig sein.", "Small level margin in the quiet part (%.1f dB). Detection may be unreliable with background noise.", "Faible écart de niveau dans la partie faible (%.1f dB). La détection peut être peu fiable avec du bruit.", "Poco margen de nivel en la parte suave (%.1f dB). La detección puede fallar con ruido de fondo.", "Margine di livello ridotto nella parte debole (%.1f dB). Il rilevamento può essere inaffidabile con rumori."), r.snrDb);
  }
  if (r.bgStdDb > cfg::kQualBgStdWarnDb) {
    warning = true;
    r.addMessage(TR("Hintergrund war unruhig (±%.1f dB). Teach am besten in ruhiger Umgebung wiederholen.", "Background was unsteady (±%.1f dB). Best repeat the teach in a quiet place.", "Le fond était instable (±%.1f dB). Recommencer de préférence au calme.", "El fondo era inestable (±%.1f dB). Mejor repetir en un lugar tranquilo.", "Il fondo era instabile (±%.1f dB). Meglio ripetere in un ambiente tranquillo."), r.bgStdDb);
  }
  if (!error && warnSimilar()) warning = true;
  if (!error) {
    r.addMessage(TR("Pumpe läuft gleichmäßig (±%.1f dB) – unruhigere Geräusche über ±%.1f dB (Niesen, Sprechen, Klappern) werden ignoriert.", "Pump runs steadily (±%.1f dB) – less steady sounds above ±%.1f dB (sneezing, talking, clattering) are ignored.", "La pompe est régulière (±%.1f dB) – les bruits plus irréguliers au-delà de ±%.1f dB (éternuements, paroles, cliquetis) sont ignorés.", "La bomba es estable (±%.1f dB) – los ruidos más irregulares de ±%.1f dB (estornudos, voces, golpes) se ignoran.", "La pompa è costante (±%.1f dB) – i rumori più irregolari oltre ±%.1f dB (starnuti, voci, rumori) vengono ignorati."), r.pumpSteadiness, p.steadyThreshold);
    if (pumpKnown) {
      r.addMessage(TR("Die bisherige KI erkennt %.0f %% dieser Aufnahme als Pumpe%s", "The current AI recognises %.0f %% of this recording as pump%s", "L’IA actuelle reconnaît %.0f %% de cet enregistrement comme pompe%s", "La IA actual reconoce el %.0f %% de esta grabación como bomba%s", "L’IA attuale riconosce il %.0f %% di questa registrazione come pompa%s"), r.clsAsPump * 100.0f,
                   r.clsAsPump < 0.8f ? TR(" – „Ergänzen“ bringt ihr diese Variante bei.", " – “Add” teaches it this variant.", " – « Ajouter » lui apprend cette variante.", " – «Añadir» le enseña esta variante.", " – «Aggiungi» le insegna questa variante.") : ".");
    }
    r.addMessage(TR("%u Klangbilder aus %.1f s Pumpenlauf für die KI.", "%u sound frames from %.1f s of pumping for the AI.", "%u empreintes issues de %.1f s de pompage pour l’IA.", "%u muestras de %.1f s de bombeo para la IA.", "%u campioni da %.1f s di pompaggio per l’IA."), (unsigned)r.trainFrames, r.activeSeconds);
  }
  if (r.suggestedOffDelayMs > settings_.offDelayMs) {
    r.addMessage(TR("Pause von %.1f s erkannt (Pre-Infusion?) – Ausschaltverzögerung wird auf %.1f s gesetzt.", "Pause of %.1f s detected (pre-infusion?) – off delay is set to %.1f s.", "Pause de %.1f s détectée (pré-infusion ?) – délai d’arrêt réglé sur %.1f s.", "Pausa de %.1f s detectada (¿preinfusión?) – retardo de apagado fijado en %.1f s.", "Pausa di %.1f s rilevata (preinfusione?) – ritardo di spegnimento impostato a %.1f s."), r.longestPauseMs / 1000.0f, r.suggestedOffDelayMs / 1000.0f);
  }

  // --- Gesamtnote 0..100 ---
  float score = 50.0f * ramp(r.snrDb, cfg::kQualMinSnrDb, 20.0f) +
                25.0f * (1.0f - ramp(r.bgStdDb, 1.0f, 6.0f)) +
                15.0f * ramp(r.activeSeconds, 3.0f, 15.0f) +
                10.0f * (r.clipRatio <= cfg::kQualMaxClipRatio ? 1.0f : 0.0f);
  if (error) score = fminf(score, 30.0f);
  r.score = static_cast<int>(lroundf(score));
  p.quality = static_cast<float>(r.score);

  r.quality = error ? TeachQuality::Error : (warning ? TeachQuality::Warning : TeachQuality::Ok);
  if (r.quality == TeachQuality::Ok) {
    // Positive Zusammenfassung an den Anfang stellen.
    char summary[TeachResult::kMessageLen];
    snprintf(summary, sizeof(summary), TR("Aufnahme gut: Pumpe %.1f dB über Hintergrund, %.1f s hörbar.", "Good recording: pump %.1f dB above background, audible for %.1f s.", "Bon enregistrement : pompe %.1f dB au-dessus du fond, audible %.1f s.", "Buena grabación: bomba %.1f dB sobre el fondo, audible %.1f s.", "Buona registrazione: pompa %.1f dB sopra il fondo, udibile %.1f s."), r.snrDb,
             r.activeSeconds);
    if (r.messageCount < TeachResult::kMaxMessages) {
      memmove(r.messages[1], r.messages[0], TeachResult::kMessageLen * r.messageCount);
      ++r.messageCount;
    }
    strncpy(r.messages[0], summary, TeachResult::kMessageLen);
  }

  Serial.printf("[teach] snr=%.1f bgStd=%.1f aktiv=%.1fs pause=%lums steady(p95)=%.2f steadyTh=%.2f kiPumpe=%.2f klangbilder=%u score=%d\n",
                r.snrDb, r.bgStdDb, r.activeSeconds, (unsigned long)r.longestPauseMs, r.pumpSteadiness,
                p.steadyThreshold, r.clsAsPump, (unsigned)r.trainFrames, r.score);

  phase_ = TeachPhase::Done;
  progress_ = 1.0f;
}

void TeachController::analyzeNoise() {
  TeachResult& r = result_;
  clearResult();
  NoiseProfile::Entry& e = r.noise;
  const bool grinder = mode_ == TeachMode::Grinder;
  const char* what = grinder ? TR("Mühle", "Grinder", "Moulin", "Molino", "Macinino") : TR("Störgeräusch", "Noise", "Bruit", "Ruido", "Rumore");

  // Eigener Hintergrund (Schritt 1) und eigene Verstärkung des Geräuschs.
  e.micGain = gain_;
  rmsStats(bgFrames_, bgCount_, e.bgRmsDb, r.bgStdDb);

  // Stille am Ende abschneiden, hörbare Frames bestimmen.
  pumpCount_ = std::min(pumpCount_, lastLoudIndex_);
  const float activeLimit = e.bgRmsDb + cfg::kTeachActiveDb;
  std::vector<size_t> active;
  for (size_t i = 0; i < pumpCount_; ++i) {
    if (pumpFrames_[i].rmsDb >= activeLimit) active.push_back(i);
  }
  r.activeSeconds = active.size() * cfg::kFrameSize / static_cast<float>(cfg::kSampleRate);
  r.clipRatio = meanClip(pumpFrames_, pumpCount_);
  r.trainFrames = static_cast<uint16_t>(std::min(active.size(), classifier::kMaxFramesPerRecord));
  if (r.activeSeconds * 1000.0f < cfg::kTeachNoiseMinActiveMs) {
    fail(TR("%s nur %.1f s hörbar (mind. %.0f s nötig). Länger laufen lassen.", "%s audible for only %.1f s (at least %.0f s needed). Let it run longer.", "%s audible seulement %.1f s (au moins %.0f s requis). Laisser tourner plus longtemps.", "%s audible solo %.1f s (mín. %.0f s). Déjalo funcionar más tiempo.", "%s udibile solo %.1f s (min. %.0f s). Lascialo funzionare più a lungo."), what,
         r.activeSeconds, cfg::kTeachNoiseMinActiveMs / 1000.0f);
    return;
  }

  // Eigener Pegel: leiser Teil des Geräuschs (10 %-Perzentil)
  {
    std::vector<float> levels;
    levels.reserve(active.size());
    for (size_t i : active) levels.push_back(pumpFrames_[i].rmsDb);
    e.levelDb = percentile(levels, 0.10f);
  }
  r.snrDb = e.levelDb - e.bgRmsDb;

  // --- Was hört die bisherige KI? ----------------------------------------------
  classifyRecording(active);
  const bool pumpKnown = r.clsReady && classifier_->hasKind(classifier::Kind::Pump);
  // Wie oft würde es bisher als Pumpe erkannt (Pegel des Pumpenprofils, KI)?
  r.clsAsPump = shareAsPump(pumpFrames_, pumpCount_, active, currentProfile_, settings_, gain_,
                            r.clsReady ? classifier_ : nullptr);

  // --- Bewertung -------------------------------------------------------------
  bool error = false, warning = false;
  if (r.clipRatio > cfg::kQualMaxClipRatio) {
    error = true;
    r.addMessage(TR("Übersteuert (%.1f %% der Samples) – Gerät weiter entfernt aufnehmen.", "Clipping (%.1f %% of samples) – record from further away.", "Saturation (%.1f %% des échantillons) – enregistrer plus loin.", "Saturación (%.1f %% de las muestras) – graba desde más lejos.", "Saturazione (%.1f %% dei campioni) – registra da più lontano."),
                 r.clipRatio * 100.0f);
  }
  if (r.bgStdDb > cfg::kQualBgStdWarnDb) {
    warning = true;
    r.addMessage(TR("Hintergrund war unruhig (±%.1f dB) – Schritt 1 am besten in Ruhe wiederholen.", "Background was unsteady (±%.1f dB) – best repeat step 1 in silence.", "Le fond était instable (±%.1f dB) – refaire l’étape 1 au calme.", "El fondo era inestable (±%.1f dB) – mejor repetir el paso 1 en silencio.", "Il fondo era instabile (±%.1f dB) – meglio ripetere il passo 1 in silenzio."), r.bgStdDb);
  }
  if (!error && r.snrDb < cfg::kQualGoodSnrDb) {
    warning = true;
    r.addMessage(TR("Nur %.1f dB über dem Hintergrund – so leise lernt die KI eher Ruhe. Näher herangehen oder nicht speichern.", "Only %.1f dB above background – this quiet, the AI rather learns silence. Move closer or do not save.", "Seulement %.1f dB au-dessus du fond – l’IA apprend plutôt le silence. Se rapprocher ou ne pas enregistrer.", "Solo %.1f dB sobre el fondo – así la IA aprende más bien silencio. Acércate o no lo guardes.", "Solo %.1f dB sopra il fondo – così l’IA impara piuttosto il silenzio. Avvicinati o non salvare."), r.snrDb);
  }
  if (!error && warnSimilar()) warning = true;
  if (!error) {
    r.addMessage(TR("Bisher zu %.0f %% als Pumpe erkannt%s", "So far recognised as pump at %.0f %%%s", "Jusqu’ici reconnu comme pompe à %.0f %%%s", "Hasta ahora reconocido como bomba al %.0f %%%s", "Finora riconosciuto come pompa al %.0f %%%s"), r.clsAsPump * 100.0f,
                 !pumpKnown ? TR(" (Pumpe noch nicht eingelernt).", " (pump not learned yet).", " (pompe pas encore apprise).", " (bomba aún no aprendida).", " (pompa non ancora appresa).") : ".");
    if (!grinder && r.clsAsPump < 0.02f) {
      r.addMessage(TR("Wurde ohnehin nicht als Pumpe erkannt – Speichern schadet nicht und schärft die KI.", "Was not recognised as pump anyway – saving does no harm and sharpens the AI.", "N’était de toute façon pas reconnu comme pompe – l’enregistrer ne nuit pas et affine l’IA.", "No se reconocía como bomba – guardarlo no perjudica y mejora la IA.", "Non era comunque riconosciuto come pompa – salvarlo non nuoce e affina l’IA."));
    }
  }
  // Ergänzen-Vorschlag: was die KI in der Aufnahme hört
  if (grinder && grinders_ && r.grinderMatch >= 0) {
    if (r.grinderMatchShare >= 0.2f) {
      r.addMessage(TR("Die KI hört zu %.0f %% „%s“ – „Ergänzen“, wenn es dieselbe Mühle ist, sonst als neue Mühle speichern.", "The AI hears %.0f %% “%s” – “Add” if it is the same grinder, otherwise save as a new grinder.", "L’IA entend à %.0f %% « %s » – « Ajouter » s’il s’agit du même moulin, sinon enregistrer un nouveau moulin.", "La IA oye al %.0f %% «%s» – «Añadir» si es el mismo molino; si no, guardar como molino nuevo.", "L’IA sente al %.0f %% «%s» – «Aggiungi» se è lo stesso macinino, altrimenti salva come nuovo macinino."), r.grinderMatchShare * 100.0f, grinders_->names[r.grinderMatch]);
    } else {
      r.addMessage(TR("„Ergänzen“ fügt die Aufnahme „%s“ hinzu – bei einer anderen Mühle als neue Mühle speichern.", "“Add” adds the recording to “%s” – for a different grinder save as a new grinder.", "« Ajouter » ajoute l’enregistrement à « %s » – pour un autre moulin, enregistrer un nouveau moulin.", "«Añadir» añade la grabación a «%s» – para otro molino, guárdalo como molino nuevo.", "«Aggiungi» aggiunge la registrazione a «%s» – per un altro macinino salvalo come nuovo."),
                   grinders_->names[r.grinderMatch]);
    }
  }
  if (!grinder && r.noiseMatch >= 0) {
    if (r.noiseMatchShare >= 0.2f) {
      r.addMessage(TR("Die KI hört zu %.0f %% Störgeräusch %d – „Ergänzen“, wenn es dasselbe Gerät ist.", "The AI hears %.0f %% noise %d – “Add” if it is the same device.", "L’IA entend à %.0f %% le bruit %d – « Ajouter » s’il s’agit du même appareil.", "La IA oye al %.0f %% el ruido %d – «Añadir» si es el mismo aparato.", "L’IA sente al %.0f %% il rumore %d – «Aggiungi» se è lo stesso apparecchio."),
                   r.noiseMatchShare * 100.0f, r.noiseMatch + 1);
    } else {
      r.addMessage(TR("„Ergänzen“ fügt die Aufnahme Störgeräusch %d hinzu.", "“Add” adds the recording to noise %d.", "« Ajouter » ajoute l’enregistrement au bruit %d.", "«Añadir» añade la grabación al ruido %d.", "«Aggiungi» aggiunge la registrazione al rumore %d."), r.noiseMatch + 1);
    }
  }
  // Liste voll: Beim Speichern als neuer Eintrag fällt das älteste weg – vorher sagen.
  if (!grinder && noiseCount_ >= cfg::kMaxNoises) {
    warning = true;
    r.addMessage(TR("Liste voll (%u Störgeräusche): Als neues Störgeräusch gespeichert, wird Störgeräusch 1 (das älteste) gelöscht – „Ergänzen“ vermeidet das.", "List full (%u noises): saving as a new noise deletes noise 1 (the oldest) – “Add” avoids that.", "Liste pleine (%u bruits) : enregistrer un nouveau bruit supprime le bruit 1 (le plus ancien) – « Ajouter » l’évite.", "Lista llena (%u ruidos): guardar uno nuevo borra el ruido 1 (el más antiguo) – «Añadir» lo evita.", "Elenco pieno (%u rumori): salvarne uno nuovo elimina il rumore 1 (il più vecchio) – «Aggiungi» lo evita."), (unsigned)cfg::kMaxNoises);
  }
  if (grinder && grinders_ && grinders_->count >= cfg::kMaxGrinders) {
    r.addMessage(TR("Mühlen-Liste voll (%u): Die Aufnahme kann nur einer vorhandenen Mühle hinzugefügt werden.", "Grinder list full (%u): the recording can only be added to an existing grinder.", "Liste des moulins pleine (%u) : l’enregistrement ne peut être ajouté qu’à un moulin existant.", "Lista de molinos llena (%u): la grabación solo puede añadirse a un molino existente.", "Elenco macinini pieno (%u): la registrazione può essere aggiunta solo a un macinino esistente."),
                 (unsigned)cfg::kMaxGrinders);
  }
  r.addMessage(TR("%.1f s aufgenommen (%.1f dB über dem Hintergrund), %u Klangbilder für die KI.", "%.1f s recorded (%.1f dB above background), %u sound frames for the AI.", "%.1f s enregistrées (%.1f dB au-dessus du fond), %u empreintes pour l’IA.", "%.1f s grabados (%.1f dB sobre el fondo), %u muestras para la IA.", "%.1f s registrati (%.1f dB sopra il fondo), %u campioni per l’IA."), r.activeSeconds,
               r.snrDb, (unsigned)r.trainFrames);

  float score = 60.0f * ramp(r.snrDb, cfg::kTeachPumpTriggerDb, 20.0f) +
                20.0f * (1.0f - ramp(r.bgStdDb, 1.0f, 6.0f)) +
                20.0f * ramp(r.activeSeconds, 2.0f, 10.0f);
  if (error) score = fminf(score, 30.0f);
  r.score = constrain(static_cast<int>(lroundf(score)), 0, 100);
  r.quality = error ? TeachQuality::Error : (warning ? TeachQuality::Warning : TeachQuality::Ok);

  Serial.printf("[teach-noise] aktiv=%.1fs snr=%.1f alsPumpe=%.2f muehle=%d(%.2f) stoer=%d(%.2f)\n",
                r.activeSeconds, r.snrDb, r.clsAsPump, r.grinderMatch, r.grinderMatchShare, r.noiseMatch,
                r.noiseMatchShare);

  phase_ = TeachPhase::Done;
  progress_ = 1.0f;
}
