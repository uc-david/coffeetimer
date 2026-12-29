// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file fw_update.cpp
 * @brief Online-Update über GitHub Releases (siehe fw_update.h).
 */
#include "fw_update.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#include <mbedtls/base64.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>

#include "app.h"
#include "battery.h"
#include "brewdb.h"
#include "fw_manifest.h"
#include "i18n.h"
#include "lm_cloud.h"
#include "machine.h"
#include "net_manager.h"
#include "ui.h"
#include "update_key.h"

/// Hook des Arduino-Cores: Er soll eine neue Firmware nicht schon beim Start für gut erklären.
/// Das macht loop() nach kConfirmMs, vorher führt ein Absturz zurück zur alten Version.
extern "C" bool verifyRollbackLater() { return true; }

namespace {

constexpr const char* kReleases = "https://github.com/opencoffeelab/coffeetimer/releases/";
constexpr uint32_t kFirstCheckMs = 120000;      ///< nach dem Start erst alles andere verbinden lassen
constexpr uint32_t kCheckMs = 24UL * 3600000;   ///< danach einmal am Tag
constexpr uint32_t kCheckRetryMs = 3600000;     ///< nach einem Fehler
constexpr uint32_t kRecheckMs = 60000;          ///< Freigabe auf brewdb: höchstens so oft nachsehen, ob es die Version schon gibt
constexpr uint32_t kConfirmMs = 30000;          ///< so lange muss eine neue Version ohne Absturz laufen
constexpr uint32_t kIdleMs = 10000;             ///< so lange nichts zu tun, dann darf ein freigegebenes Update beginnen
constexpr uint32_t kIdlePollMs = 500;
constexpr uint32_t kRestartMs = 2000;
constexpr uint32_t kStallMs = 20000;            ///< so lange darf beim Laden nichts ankommen
constexpr int kMinBattery = 30;                 ///< Prozent, ohne Ladegerät
constexpr int kMaxManifest = 8192;              ///< Bytes
constexpr int kMaxRedirects = 5;
constexpr size_t kBlock = 16384;                ///< Bytes je Anfrage beim Laden der Firmware
constexpr int kAttempts = 4;                    ///< je Stück, falls das WLAN kurz ausfällt
constexpr uint32_t kStack = 12288;

enum class Phase : uint8_t { Idle, Checking, Installing, Restart };
enum class Note : uint8_t { None, NoRelease, Network, Server, BadData, BadSignature, Flash, NoMemory, Done };

std::atomic<Phase> phase{Phase::Idle};
std::atomic<Note> note{Note::None};  ///< Ergebnis des letzten Schritts
std::atomic<int> percent{0};
std::atomic<bool> checkWanted{false}, installWanted{false};
std::atomic<bool> idle{false};       ///< seit kIdleMs nichts zu tun, Akku reicht
std::atomic<bool> hasNew{false};     ///< manifest ist neuer als die laufende Version

std::mutex mtx;                      ///< schützt die folgenden drei
fwupdate::Manifest manifest;         ///< zuletzt geprüfte Angaben, version leer = keine
char notesDe[600] = {}, notesEn[600] = {};

std::atomic<uint32_t> lastCheckMs{0};  ///< letzte Nachfrage, 0 = noch keine

// nur im loop-Task
uint32_t checkEveryMs = kFirstCheckMs;
uint32_t restartMs = 0;
char tried[12] = {};                 ///< Version des letzten Updates (für die Meldung)
bool rolledBack = false;             ///< tried startete nicht, der Bootloader ist zurückgekehrt
bool confirmed = false;

struct Connection {
  WiFiClientSecure tls;
  HTTPClient http;
};

/// GET mit Weiterleitungen: GitHub liefert Dateien von einem anderen Server aus, url zeigt danach
/// dorthin. Weitere Anfragen an denselben Server nutzen die offene Verbindung.
/// @param range  nur diesen Teil laden, z. B. "bytes=0-99" (leer = alles)
/// @return HTTP-Code (negativ: keine Verbindung)
int get(Connection& c, String& url, const char* range = "") {
  c.tls.useBuiltinCACertBundle();
  c.http.setConnectTimeout(10000);
  c.http.setTimeout(15000);
  c.http.setReuse(true);
  c.http.setUserAgent("CoffeeTimer/1");
  for (int i = 0; i <= kMaxRedirects; ++i) {
    if (!url.startsWith("https://") || !c.http.begin(c.tls, url)) return HTTPC_ERROR_CONNECTION_REFUSED;
    if (range[0]) c.http.addHeader("Range", range);
    const int code = c.http.GET();
    if (code != 301 && code != 302 && code != 303 && code != 307 && code != 308) return code;
    url = c.http.getLocation();
    c.http.end();
    c.tls.stop();
  }
  return HTTPC_ERROR_CONNECTION_REFUSED;
}

/// Ein Stück der Datei vollständig in den Puffer laden.
Note fetchBlock(Connection& c, String& url, uint32_t from, uint8_t* buf, size_t len) {
  char range[40];
  snprintf(range, sizeof(range), "bytes=%lu-%lu", (unsigned long)from, (unsigned long)(from + len - 1));
  const int code = get(c, url, range);
  if (code <= 0) return Note::Network;
  if (code != 206) return Note::Server;
  if (c.http.getSize() != static_cast<int>(len)) return Note::BadData;
  size_t done = 0;
  uint32_t lastMs = millis();
  while (done < len) {
    const int avail = c.tls.available();
    const int n = avail > 0 ? c.tls.read(buf + done, std::min(static_cast<size_t>(avail), len - done)) : 0;
    if (n > 0) {
      done += n;
      lastMs = millis();
    } else if (!c.tls.connected() || millis() - lastMs >= kStallMs) {
      return Note::Network;
    } else {
      vTaskDelay(pdMS_TO_TICKS(5));
    }
  }
  c.http.end();  // Verbindung bleibt für das nächste Stück offen
  return Note::None;
}

bool signatureOk(const fwupdate::Manifest& m, const char* signature) {
  char text[160];
  const size_t len = fwupdate::signedText(m, text, sizeof(text));
  uint8_t sig[MBEDTLS_PK_SIGNATURE_MAX_SIZE], hash[32];
  size_t sigLen = 0;
  if (!len || mbedtls_base64_decode(sig, sizeof(sig), &sigLen, reinterpret_cast<const uint8_t*>(signature), strlen(signature)) != 0) return false;
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  const bool ok = mbedtls_pk_parse_public_key(&pk, reinterpret_cast<const uint8_t*>(kUpdateKey), strlen(kUpdateKey) + 1) == 0 &&
                  mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), reinterpret_cast<const uint8_t*>(text), len, hash) == 0 &&
                  mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig, sigLen) == 0;
  mbedtls_pk_free(&pk);
  return ok;
}

/// Angaben zur neuesten Version holen und prüfen.
Note fetchManifest() {
  Connection c;
  String url = String(kReleases) + "latest/download/" + cfg::kBoard + ".json";
  const int code = get(c, url);
  if (code <= 0) return Note::Network;
  if (code == 404) return Note::NoRelease;
  if (code != 200) return Note::Server;
  if (c.http.getSize() <= 0 || c.http.getSize() > kMaxManifest) return Note::BadData;
  JsonDocument doc;
  if (deserializeJson(doc, c.http.getString())) return Note::BadData;
  fwupdate::Manifest m;
  const auto copy = [&](const char* key, char* out, size_t n) { return strlcpy(out, doc[key] | "", n) < n; };
  if (!copy("board", m.board, sizeof(m.board)) || !copy("version", m.version, sizeof(m.version)) || !copy("sha256", m.sha256, sizeof(m.sha256))) return Note::BadData;
  m.size = doc["size"] | 0u;
  const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
  if (!slot || !fwupdate::plausible(m, cfg::kBoard, slot->size)) return Note::BadData;
  if (!signatureOk(m, doc["sig"] | "")) return Note::BadSignature;
  std::lock_guard<std::mutex> lock(mtx);
  manifest = m;
  strlcpy(notesDe, doc["notes"]["de"] | "", sizeof(notesDe));
  strlcpy(notesEn, doc["notes"]["en"] | "", sizeof(notesEn));
  hasNew = fwupdate::newer(m.version, cfg::kVersion);
  return Note::None;
}

/// Firmware in den freien App-Slot laden. Aktiv wird sie erst, wenn Größe und Prüfsumme stimmen.
Note download() {
  fwupdate::Manifest m;
  {
    std::lock_guard<std::mutex> lock(mtx);
    m = manifest;
  }
  std::unique_ptr<uint8_t, decltype(&free)> buf(static_cast<uint8_t*>(ps_malloc(kBlock)), &free);
  if (!buf) return Note::NoMemory;
  Connection c;
  String url = String(kReleases) + "download/v" + m.version + "/" + m.board + "-" + m.version + ".bin";
  if (!Update.begin(m.size, U_FLASH) || !Update.setSHA256(m.sha256)) {
    Update.abort();
    return Note::Flash;
  }
  // Stück für Stück anfordern und erst schreiben, wenn es ganz da ist: Beim Löschen und Schreiben
  // steht der Prozessor. Käme die Datei dabei weiter herein, liefe am Tab5 der Speicher des
  // WLAN-Treibers (ESP-Hosted) voll und das Gerät stürzte ab.
  for (uint32_t done = 0; done < m.size;) {
    const size_t len = std::min<size_t>(kBlock, m.size - done);
    Note r = Note::Network;
    for (int attempt = 0; attempt < kAttempts && r == Note::Network; ++attempt) {
      if (attempt) {
        c.http.end();
        c.tls.stop();
        vTaskDelay(pdMS_TO_TICKS(1000));
      }
      r = fetchBlock(c, url, done, buf.get(), len);
    }
    if (r == Note::None && Update.write(buf.get(), len) != len) {
      Serial.printf("[update] Schreibfehler: %s\n", Update.errorString());
      r = Note::Flash;
    }
    if (r != Note::None) {
      Update.abort();
      return r;
    }
    done += len;
    percent = static_cast<int>(static_cast<uint64_t>(done) * 100 / m.size);
  }
  if (!Update.end()) {
    Serial.printf("[update] Prüfung fehlgeschlagen: %s\n", Update.errorString());
    Update.abort();
    return Note::BadData;
  }
  return Note::None;
}

/// Text zum Ergebnis des letzten Schritts.
String noteText(Note n) {
  switch (n) {
    case Note::None: break;
    case Note::NoRelease: return TR("noch keine Version veröffentlicht", "no version published yet", "aucune version publiée", "aún no hay versión publicada", "nessuna versione pubblicata");
    case Note::Network: return TR("GitHub nicht erreichbar oder Verbindung abgebrochen", "GitHub not reachable or connection lost", "GitHub injoignable ou connexion interrompue", "GitHub no accesible o conexión interrumpida", "GitHub non raggiungibile o connessione interrotta");
    case Note::Server: return TR("Fehler bei GitHub", "GitHub error", "Erreur GitHub", "Error de GitHub", "Errore di GitHub");
    case Note::BadData: return TR("Update fehlerhaft, nicht installiert", "Update damaged, not installed", "Mise à jour défectueuse, non installée", "Actualización dañada, no instalada", "Aggiornamento difettoso, non installato");
    case Note::BadSignature: return TR("Signatur ungültig, nicht installiert", "Signature invalid, not installed", "Signature invalide, non installée", "Firma no válida, no instalada", "Firma non valida, non installato");
    case Note::Flash: return TR("Schreibfehler im Flash", "Flash write error", "Erreur d’écriture en flash", "Error de escritura en flash", "Errore di scrittura nella flash");
    case Note::NoMemory: return TR("Zu wenig Speicher", "Not enough memory", "Mémoire insuffisante", "Memoria insuficiente", "Memoria insufficiente");
    case Note::Done: return String(TR("Update installiert: ", "Update installed: ", "Mise à jour installée : ", "Actualización instalada: ", "Aggiornamento installato: ")) + tried;
  }
  return "ok";
}

void task(void*) {
  lmcloud::tlsInPsram();
  const bool installing = phase == Phase::Installing;
  const Note r = installing ? download() : fetchManifest();
  note = r;
  Serial.printf("[update] %s: %s\n", installing ? "Installation" : "Nachfrage", noteText(r).c_str());
  phase = installing && r == Note::None ? Phase::Restart : Phase::Idle;
  vTaskDelete(nullptr);
}

void start(Phase p) {
  percent = 0;
  phase = p;
  if (xTaskCreatePinnedToCore(task, "fwupdate", kStack, nullptr, 1, nullptr, 0) != pdPASS) {
    note = Note::NoMemory;
    phase = Phase::Idle;
  }
}

/// Darf das Gerät jetzt neu starten? @return nullptr oder der Grund dagegen. Nur im loop-Task.
const char* blocked() {
  static StatusSnapshot snap;
  app().snapshot(snap);
  if (snap.timerRunning || snap.pumpRunning || snap.grinderOn || snap.machine.brewing) {
    return TR("Erst den Bezug beenden", "Finish the shot first", "Termine d’abord l’extraction", "Termina primero la extracción", "Prima termina l’erogazione");
  }
  if (snap.teachPhase != TeachPhase::Idle) return TR("Erst das Einlernen beenden", "Finish teaching first", "Termine d’abord l’apprentissage", "Termina primero el aprendizaje", "Prima termina l’apprendimento");
  if (snap.machine.backflush || machine::startingBackflush() || machine::fetchingCloudToken() || brewdb::importStatus().running) {
    return TR("Das Gerät ist gerade beschäftigt", "The device is busy", "L’appareil est occupé", "El dispositivo está ocupado", "Il dispositivo è occupato");
  }
  if (battery::level() >= 0 && battery::level() < kMinBattery && !battery::charging()) {
    return TR("Akku schwach, bitte Ladegerät anschließen", "Battery too low, please connect the charger", "Batterie trop faible, branche le chargeur", "Batería baja, conecta el cargador", "Batteria scarica, collega il caricatore");
  }
  return nullptr;
}

/// Zertifikate lassen sich nur mit gültiger Uhrzeit prüfen.
bool online() { return net::connected() && time(nullptr) >= cfg::kValidEpoch; }

void saveTried(const char* version) {
  Preferences p;
  p.begin("fwupdate", false);
  if (version[0]) p.putString("try", version);
  else p.remove("try");
  p.end();
}

/// Neue Version läuft stabil: Bootloader soll bei ihr bleiben.
void confirm() {
  confirmed = true;
  esp_ota_img_states_t state;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
    esp_ota_mark_app_valid_cancel_rollback();
    Serial.println("[update] Neue Version läuft stabil");
  }
  if (tried[0] && !rolledBack) saveTried("");
}

}  // namespace

namespace fwupdate {

void begin() {
  Preferences p;
  if (p.begin("fwupdate", true)) {
    p.getString("try", tried, sizeof(tried));
    p.end();
  }
  if (!tried[0]) return;
  if (strcmp(tried, cfg::kVersion) == 0) {
    note = Note::Done;  // gelöscht wird der Eintrag erst in confirm(), sonst fehlte er nach einem Absturz
  } else {
    rolledBack = newer(tried, cfg::kVersion);
    saveTried("");
  }
  Serial.printf("[update] %s\n", stateText().c_str());
}

void loop() {
  const uint32_t now = millis();
  if (!confirmed && now >= kConfirmMs) confirm();

  if (phase == Phase::Installing) {
    const char* title = TR("Firmware-Update", "Firmware update", "Mise à jour du firmware", "Actualización de firmware", "Aggiornamento firmware");
    while (phase == Phase::Installing) {
      ui::showUpdateProgress(std::min(percent.load(), 99), title);
      delay(50);
    }
    if (phase == Phase::Restart) {
      ui::showUpdateProgress(100, TR("Update fertig – Neustart …", "Update done – restarting …", "Mise à jour terminée – redémarrage …", "Actualización lista – reiniciando …", "Aggiornamento completato – riavvio …"));
      restartMs = millis();
      saveTried(latest().c_str());
    } else {
      ui::showUpdateProgress(-1, TR("Update fehlgeschlagen", "Update failed", "Échec de la mise à jour", "Error en la actualización", "Aggiornamento non riuscito"));
    }
    return;
  }

  static uint32_t lastIdlePollMs = 0, busyMs = 0;
  static bool mayRestart = false;
  if (now - lastIdlePollMs >= kIdlePollMs) {
    lastIdlePollMs = now;
    mayRestart = !blocked();
    if (!mayRestart) busyMs = now;
    idle = now - busyMs >= kIdleMs;
  }
  if (phase == Phase::Restart) {
    // Hat während des Ladens ein Bezug begonnen, erst dessen Ende abwarten
    if (now - restartMs >= kRestartMs && mayRestart) {
      app().flushSettings();
      ESP.restart();
    }
    return;
  }
  // Nicht neben anderen TLS-Verbindungen, das wird eng im Speicher
  if (phase != Phase::Idle || !online() || brewdb::busy() || machine::fetchingCloudToken() || machine::startingBackflush()) return;
  if (installWanted) {
    if (!mayRestart) return;
    installWanted = false;
    start(Phase::Installing);
    return;
  }
  static bool checking = false;
  if (checking) {
    checking = false;
    const Note n = note;
    checkEveryMs = n == Note::None || n == Note::NoRelease ? kCheckMs : kCheckRetryMs;
  }
  if (checkWanted.exchange(false) || now - lastCheckMs >= checkEveryMs) {
    lastCheckMs = now;
    checking = true;
    start(Phase::Checking);
  }
}

bool check() {
  if (!online()) return false;
  checkWanted = true;
  return true;
}

const char* install() {
  if (!available()) return TR("Keine neue Version bekannt", "No new version known", "Aucune nouvelle version connue", "No hay versión nueva", "Nessuna nuova versione nota");
  if (!online()) return TR("Kein WLAN", "No Wi-Fi", "Pas de Wi-Fi", "Sin Wi-Fi", "Nessun Wi-Fi");
  if (const char* reason = blocked()) return reason;
  installWanted = true;
  return nullptr;
}

bool available() { return hasNew; }

String latest() {
  std::lock_guard<std::mutex> lock(mtx);
  return manifest.version;
}

String notes() {
  std::lock_guard<std::mutex> lock(mtx);
  return i18n::lang() == i18n::Lang::De && notesDe[0] ? notesDe : notesEn;
}

String stateText() {
  if (installWanted) return TR("Installation beginnt gleich …", "Installation starts shortly …", "L’installation va commencer …", "La instalación empieza enseguida …", "L’installazione inizia a breve …");
  switch (phase.load()) {
    case Phase::Idle: break;
    case Phase::Checking: return TR("fragt nach …", "checking …", "vérification …", "comprobando …", "verifica …");
    case Phase::Installing: return TR("wird installiert …", "installing …", "installation …", "instalando …", "installazione …");
    case Phase::Restart: return TR("startet neu …", "restarting …", "redémarrage …", "reiniciando …", "riavvio …");
  }
  if (checkWanted) return TR("fragt nach …", "checking …", "vérification …", "comprobando …", "verifica …");
  if (rolledBack && (!hasNew || latest() == tried)) {
    return String(tried) + TR(" startete nicht, bisherige Version läuft weiter", " did not start, still running the previous version", " n’a pas démarré, version précédente conservée", " no arrancó, sigue la versión anterior", " non si è avviata, resta la versione precedente");
  }
  if (note != Note::None) return noteText(note);
  if (hasNew) return String(TR("Neue Version: ", "New version: ", "Nouvelle version : ", "Nueva versión: ", "Nuova versione: ")) + latest();
  if (latest().length()) return TR("aktuell", "up to date", "à jour", "al día", "aggiornato");
  return TR("fragt einmal am Tag bei GitHub nach", "asks GitHub once a day", "interroge GitHub une fois par jour", "consulta GitHub una vez al día", "chiede a GitHub una volta al giorno");
}

bool active() { return phase != Phase::Idle; }

bool busy() { return phase != Phase::Idle || checkWanted || installWanted; }

bool readyFor(const char* version) {
  if (busy()) return false;
  if (!available() || latest() != version) {
    if (!lastCheckMs || millis() - lastCheckMs >= kRecheckMs) checkWanted = true;
    return false;
  }
  return idle;
}

void installApproved() { installWanted = true; }

}  // namespace fwupdate
