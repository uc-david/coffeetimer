// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file ble_bus.cpp
 * @brief Gemeinsamer Bluetooth-Stack für Waage und Kaffeemaschine.
 */
#include "ble_bus.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#if defined(CONFIG_ESP_HOSTED_ENABLE_BT_NIMBLE)
#include <esp32-hal-hosted.h>
#endif
#include <atomic>

#include <esp_attr.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {

SemaphoreHandle_t mutex() {
  static SemaphoreHandle_t m = xSemaphoreCreateRecursiveMutex();  // statisch: threadsicher angelegt
  return m;
}

bool started = false;  ///< nur unter der Sperre gelesen/geschrieben
/// Start hat zuletzt einen Absturz ausgelöst -> bis zum Neustart aus (ohne Sperre lesbar)
std::atomic<bool> blocked{false};

/// Absturz-Sperre: Steht diese Marke nach einem Neustart noch, ist der
/// Bluetooth-Start abgestürzt (die Bibliothek bricht bei Fehlern hart ab). Ohne
/// Sperre startet das Gerät sonst endlos neu, weil Waage/Maschine eingeschaltet
/// gespeichert sind. Der Speicher übersteht einen Software-Neustart, nicht aber
/// Strom aus.
__NOINIT_ATTR uint32_t initMarker;
constexpr uint32_t kInitRunning = 0xB1E5747A;

/// Beendet die Suche, sobald das gekoppelte Gerät gefunden ist.
class StopWhenFound : public NimBLEScanCallbacks {
 public:
  String addr;
  void onResult(const NimBLEAdvertisedDevice* dev) override {
    if (addr.equalsIgnoreCase(dev->getAddress().toString().c_str())) NimBLEDevice::getScan()->stop();
  }
} stopWhenFound;

}  // namespace

namespace blebus {

bool init() {
  Guard lock;
  if (started) return true;
  if (blocked) return false;
#if defined(CONFIG_ESP_HOSTED_ENABLE_BT_NIMBLE)
  // Erst nach dem WLAN-Start: Der baut die SDIO-Verbindung zum C6 auf. Starten WLAN
  // (Hauptprogramm) und Bluetooth (Waagen-/Maschinen-Task) sie gleichzeitig, stören
  // sie sich ("card init failed") und das Gerät startet neu. Ohne WLAN-Start
  // übernimmt Bluetooth das nach 20 s selbst.
  if (!hostedIsInitialized() && millis() < 20000) return false;
#endif
  if (initMarker == kInitRunning) {
    initMarker = 0;
    // Neustart mitten im Bluetooth-Start (Absturz oder Neustart durch ESP-Hosted)
    if (esp_reset_reason() != ESP_RST_POWERON) {
      blocked = true;
      Serial.println("[ble] Bluetooth-Start ist zuletzt abgestürzt – Bluetooth bleibt bis zum Neustart aus");
      return false;
    }
  }
  initMarker = kInitRunning;
#if defined(CONFIG_ESP_HOSTED_ENABLE_BT_NIMBLE)
  // Tab5: Bluetooth läuft auf dem ESP32-C6. Wie die BLE-Bibliothek des Arduino-Cores
  // dessen Controller über ESP-Hosted einschalten, bevor der NimBLE-Host startet –
  // esp-nimble-cpp macht das nicht selbst.
  if (!hostedInitBLE()) {
    initMarker = 0;
    Serial.println("[ble] Bluetooth-Koprozessor (ESP32-C6) nicht bereit");
    return false;
  }
#endif
  NimBLEDevice::init("CoffeeTimer");
  initMarker = 0;
  started = true;
  Serial.println("[ble] Bluetooth gestartet");
  return true;
}

NimBLEScanResults scan(NimBLEScan* s, uint32_t seconds, const char* stopAt) {
  if (stopAt[0]) {
    stopWhenFound.addr = stopAt;
    s->setScanCallbacks(&stopWhenFound);
  }
  NimBLEScanResults results = s->getResults(seconds * 1000, false);
  s->setScanCallbacks(nullptr);
  return results;
}

bool blockedAfterCrash() { return blocked.load(); }

Guard::Guard() { xSemaphoreTakeRecursive(mutex(), portMAX_DELAY); }
Guard::~Guard() { xSemaphoreGiveRecursive(mutex()); }

}  // namespace blebus
