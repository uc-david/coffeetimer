// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file main.cpp
 * @brief Coffee Timer – Einstiegspunkt.
 *
 * Erkennt am Geräusch, wann die Pumpe einer Siebträger-Kaffeemaschine läuft,
 * und misst die Bezugszeit. Anzeige auf dem M5Stack CoreS3 oder Tab5 und parallel
 * über eine Webseite (http://coffeetimer.local bzw. IP-Adresse am Display).
 *
 * Modulübersicht:
 *   audio_features  FFT-Merkmale je Audio-Frame (Pegel, Bandspektrum)
 *   classifier      KI-Erkennung: auf dem Gerät trainierter Klassifikator
 *   pump_detector   Pegel, Gleichmäßigkeit, KI-Entscheidung, Ein-/Aus-Entprellung
 *   teach_mode      Einlernen von Pumpe, Mühlen, Störgeräuschen inkl. Qualitätsbewertung
 *   shot_timer      Bezugs-Timer und Historie
 *   app             zentrale Logik, Audio-Task, Threadsicherheit
 *   ui              Display und Touch (CoreS3: ui.cpp, Tab5: ui_tab5.cpp)
 *   ui_model        gemeinsame Logik beider Oberflächen (Menü, Energiesparen)
 *   web_server      Webseite und JSON-API
 *   net_manager     WLAN / Access-Point / mDNS / NTP
 *   ota             Firmware-Update über WLAN (PlatformIO / Webseite)
 *   fw_update       Online-Update: neue Firmware von GitHub laden und prüfen
 *   battery         Akkustand für Display und Webseite
 *   vibration       Pumpenerkennung über den Beschleunigungssensor (optional)
 *   datetime        Uhrzeit/Datum, eingebaute RTC (per NTP gestellt)
 *   scale           optionale Bluetooth-Waage (Felicita, Acaia, Bookoo, Decent)
 *   machine         optionale La-Marzocco-Maschine über Bluetooth (Bezug, Status, Steuerung)
 *   ble_bus         gemeinsamer Bluetooth-Stack für Waage und Maschine
 *   shot_recorder   Brühkurve und Angaben des laufenden Bezugs
 *   brewdb          Bezüge an opencoffeelab.com senden (optional)
 *   settings        Persistenz (Profile im LittleFS, kleine Werte im NVS)
 */
#include <M5Unified.h>
#include <esp_ota_ops.h>

#include "app.h"
#include "battery.h"
#include "brewdb.h"
#include "datetime.h"
#include "flash_setup.h"
#include "fw_update.h"
#include "machine.h"
#include "net_manager.h"
#include "ota.h"
#include "scale.h"
#include "settings.h"
#include "i18n.h"
#include "shot_log.h"
#include "ui.h"
#include "vibration.h"
#include "web_server.h"

#ifdef COFFEE_TAB5
// M5GFX legt beim Zeichnen geglätteter Schriften (VLWfont::drawChar) einen Puffer
// von Breite x Höhe des Zeichens auf den Stack. Die größte Ziffer der Tab5-Schrift
// (huge.vlw, 210x248) braucht dafür ~51 KB – mit den 8 KB Standard-Stack des
// loopTask stürzt das Gerät sofort ab (Stack protection fault, Neustart-Schleife).
SET_LOOP_TASK_STACK_SIZE(80 * 1024);
#endif

/// Beim Flashen über die Webseite mitgegebene Zugangsdaten übernehmen und an der Ablage löschen (flash_setup.h).
void takeFlashSetup() {
  flashsetup::Data d;
  const esp_partition_t* slot = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
  if (!slot || slot == esp_ota_get_running_partition()) return;
  static uint8_t buf[flashsetup::kMaxLen];
  if (esp_partition_read(slot, 0, buf, sizeof(buf)) != ESP_OK || !flashsetup::present(buf, sizeof(buf))) return;
  if (!flashsetup::parse(buf, sizeof(buf), d)) Serial.println("[setup] mitgeflashte Einstellungen beschädigt, verworfen");
  memset(buf, 0, sizeof(buf));
  if (d.ssid[0]) settings::saveNetwork({d.ssid, d.password});
  if (brewdb::validKey(d.key)) {
    brewdb::Config c;
    c.enabled = true;
    strlcpy(c.key, d.key, sizeof(c.key));
    brewdb::saveConfig(c);
  }
  // Erst speichern, dann löschen: Fällt dazwischen der Strom aus, klappt es beim nächsten Start
  if (esp_partition_erase_range(slot, 0, slot->erase_size) != ESP_OK) Serial.println("[setup] Ablage nicht gelöscht");
  Serial.printf("[setup] mitgeflasht:%s%s\n", d.ssid[0] ? " WLAN" : "", d.key[0] ? " Geräteschlüssel" : "");
}

void setup() {
  auto m5cfg = M5.config();
  m5cfg.serial_baudrate = 115200;
  m5cfg.internal_mic = true;
  m5cfg.internal_spk = true;  // nur die Anschlüsse eintragen: Signaltöne schaltet App::guidedLoop() ein (teilt I2S mit Mikrofon)
  M5.begin(m5cfg);

  Serial.println("\n=== Coffee Timer ===");

  datetime::begin();  // Zeitzone, RTC-Zeit wurde von M5.begin() übernommen
  settings::begin();
  takeFlashSetup();
  i18n::begin();
  shotlog::begin();  // microSD (Tab5): Bezüge mit Brühkurve speichern
  ui::begin();
  app().begin();
  vibration::begin();  // Beschleunigungssensor (nur aktiv, wenn als Quelle gewählt)
  scale::begin();  // optionale Waage (Bluetooth nur, wenn eingeschaltet)
  machine::begin();  // optionale La-Marzocco-Maschine (ebenfalls Bluetooth)

  net::begin(settings::loadNetworks());
  brewdb::begin();
  web::begin();
  ota::begin();
  fwupdate::begin();
}

void loop() {
  M5.update();  // Touch einlesen
  battery::loop();
  vibration::loop();
  datetime::loop();
  app().loop();  // verzögertes Speichern der Einstellungen
  ui::loop();
  net::loop();
  brewdb::loop();
  web::loop();
  ota::loop();
  fwupdate::loop();
  delay(5);
}
