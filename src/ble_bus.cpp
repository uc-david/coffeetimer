// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file ble_bus.cpp
 * @brief Gemeinsamer Bluetooth-Stack für Waage und Kaffeemaschine.
 */
#include "ble_bus.h"

#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {

SemaphoreHandle_t mutex() {
  static SemaphoreHandle_t m = xSemaphoreCreateRecursiveMutex();  // statisch: threadsicher angelegt
  return m;
}

bool started = false;  ///< nur unter der Sperre gelesen/geschrieben

}  // namespace

namespace blebus {

void init() {
  Guard lock;
  if (started) return;
  NimBLEDevice::init("CoffeeTimer");
  started = true;
}

Guard::Guard() { xSemaphoreTakeRecursive(mutex(), portMAX_DELAY); }
Guard::~Guard() { xSemaphoreGiveRecursive(mutex()); }

}  // namespace blebus
