// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file battery.cpp
 * @brief Implementierung der Akkuabfrage.
 */
#include "battery.h"

#include <M5Unified.h>
#include <Preferences.h>

#include "battery_gauge.h"

namespace {

constexpr uint32_t kIntervalMs = 2000;  ///< Abfrageintervall

int cachedLevel = -1;
bool cachedCharging = false;
uint32_t lastReadMs = 0;
bool firstRead = true;
int cachedMv = 0, cachedMa = 0;

#ifdef COFFEE_TAB5
constexpr uint32_t kSaveMs = 600000;  ///< Stand höchstens alle 10 min sichern (schont den Flash)
BatteryGauge gauge;

/// Tab5: Der Ladechip meldet keinen Ladestand, also aus Spannung und Strom schätzen (zwei Zellen).
void readTab5(uint32_t now, uint32_t dtMs) {
  static int saved = -1;
  static uint32_t savedMs = 0;
  if (firstRead) {
    Preferences p;
    if (p.begin("battery", true)) {
      saved = p.getInt("pct", -1);
      p.end();
    }
  }
  cachedMv = M5.Power.getBatteryVoltage();
  cachedMa = M5.Power.getBatteryCurrent();
  gauge.update(cachedMv / 2.0f, cachedMa, dtMs, saved);
  cachedLevel = gauge.percent();
  cachedCharging = cachedMa > BatteryGauge::kIdleMa;
  if (cachedLevel >= 0 && cachedLevel != saved && (!savedMs || now - savedMs >= kSaveMs) && now > 60000) {
    Preferences p;
    p.begin("battery", false);
    p.putInt("pct", cachedLevel);
    p.end();
    saved = cachedLevel;
    savedMs = now;
  }
}
#endif

}  // namespace

namespace battery {

void loop() {
  const uint32_t now = millis();
  if (!firstRead && now - lastReadMs < kIntervalMs) return;
  const uint32_t dtMs = firstRead ? 0 : now - lastReadMs;
  lastReadMs = now;
#ifdef COFFEE_TAB5
  readTab5(now, dtMs);
  firstRead = false;
#else
  (void)dtMs;
  firstRead = false;
  const int32_t lvl = M5.Power.getBatteryLevel();
  cachedLevel = (lvl >= 0 && lvl <= 100) ? lvl : -1;
  cachedCharging = M5.Power.isCharging() == m5::Power_Class::is_charging;
#endif
}

int level() { return cachedLevel; }

int voltageMv() { return cachedMv; }
int currentMa() { return cachedMa; }

bool charging() { return cachedCharging; }

}  // namespace battery
