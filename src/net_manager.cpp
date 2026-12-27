// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file net_manager.cpp
 * @brief Implementierung der WLAN-Verwaltung.
 */
#include "net_manager.h"

#include <ESPmDNS.h>
#include <WiFi.h>
#include <time.h>

#include <algorithm>

#include "config.h"
#include "wifi_pick.h"

namespace {

enum class State { Idle, Searching, Connecting, Connected, AccessPoint };

State state = State::Idle;
uint32_t connectStartMs = 0;
int staRssi = 0;                   ///< letzte Messung in dBm, 0 = noch keine
uint32_t rssiMs = 0;
bool mdnsStarted = false;
bool ntpStarted = false;
String apName;

std::vector<WifiSettings> known;   ///< gespeicherte WLANs
uint8_t tryOrder[cfg::kMaxNetworks] = {};
size_t tryPos = 0;                 ///< Position in tryOrder
uint32_t searchMs = 0;             ///< Beginn der Suche nach den eigenen WLANs
uint32_t lostMs = 0;               ///< Verbindung weg seit (0 = steht)
bool apOn = false;

bool scanRunning = false;
std::vector<net::ScanResult> scanList;

/// Ergebnis einer fertigen Suche übernehmen.
void collectScan() {
  if (!scanRunning) return;
  const int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return;
  scanRunning = false;
  scanList.clear();
  for (int i = 0; i < n; ++i) {
    const String ssid = WiFi.SSID(i);
    if (ssid.isEmpty()) continue;  // verstecktes Netz
    auto same = std::find_if(scanList.begin(), scanList.end(),
                             [&](const net::ScanResult& r) { return r.ssid == ssid; });
    const int rssi = WiFi.RSSI(i);
    if (same != scanList.end()) {
      same->rssi = std::max(same->rssi, rssi);
      continue;
    }
    net::ScanResult r;
    r.ssid = ssid;
    r.rssi = rssi;
    r.open = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
    scanList.push_back(r);
  }
  std::sort(scanList.begin(), scanList.end(),
            [](const net::ScanResult& a, const net::ScanResult& b) { return a.rssi > b.rssi; });
  WiFi.scanDelete();
  Serial.printf("[wifi] Suche: %u Netze\n", (unsigned)scanList.size());
}

/// Startet mDNS (einmalig), sobald irgendein Netz verfügbar ist.
void startMdns() {
  if (mdnsStarted) return;
  if (MDNS.begin(cfg::kHostname)) {
    MDNS.addService("http", "tcp", 80);
    mdnsStarted = true;
  }
}

/// Startet den eigenen Access-Point; das zuletzt versuchte WLAN läuft parallel weiter, bei mehreren sucht loop() erneut.
void startAccessPoint() {
  connectStartMs = millis();
  if (apOn) {
    state = State::AccessPoint;
    return;
  }
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char name[32];
  snprintf(name, sizeof(name), "%s%02X%02X", cfg::kApSsidPrefix, mac[4], mac[5]);
  apName = name;

  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apName.c_str());
  apOn = true;
  state = State::AccessPoint;
  startMdns();
  Serial.printf("[wifi] Access-Point '%s' aktiv, IP %s\n", apName.c_str(),
                WiFi.softAPIP().toString().c_str());
}

void connectTo(const WifiSettings& w) {
  if (!apOn) WiFi.mode(WIFI_STA);
  WiFi.begin(w.ssid.c_str(), w.password.c_str());
  state = State::Connecting;
  connectStartMs = millis();
  Serial.printf("[wifi] verbinde mit '%s' …\n", w.ssid.c_str());
}

/// Welche der gespeicherten WLANs sind da? Weiter geht es in loop().
void searchKnown() {
  WiFi.disconnect();  // sucht sonst nicht, solange ein Verbindungsversuch läuft
  if (!apOn) WiFi.mode(WIFI_STA);
  net::startScan();
  state = State::Searching;
  searchMs = millis();
}

/// Suche fertig (oder abgelaufen): Reihenfolge festlegen und das erste versuchen.
void startTrying() {
  bool seen[cfg::kMaxNetworks] = {};
  for (size_t i = 0; i < known.size(); ++i) {
    for (const net::ScanResult& r : scanList) seen[i] |= r.ssid == known[i].ssid;
  }
  wifipick::order(seen, known.size(), tryOrder);
  tryPos = 0;
  connectTo(known[tryOrder[0]]);
}

}  // namespace

namespace net {

void begin(const std::vector<WifiSettings>& networks) {
  WiFi.persistent(false);  // Zugangsdaten verwalten wir selbst (settings.cpp)
  WiFi.setHostname(cfg::kHostname);
  WiFi.setAutoReconnect(true);

  known = networks;
  if (known.size() > cfg::kMaxNetworks) known.resize(cfg::kMaxNetworks);
  if (known.empty()) {
    Serial.println("[wifi] kein WLAN konfiguriert");
    startAccessPoint();
    return;
  }
  if (known.size() > 1) searchKnown();
  else connectTo(known[0]);
}

void loop() {
  collectScan();
  const bool staUp = WiFi.status() == WL_CONNECTED;

  switch (state) {
    case State::Searching:
      if (!scanRunning || millis() - searchMs > cfg::kWifiScanTimeoutMs) startTrying();
      break;

    case State::Connecting:
      if (staUp) {
        if (apOn) {
          WiFi.softAPdisconnect(true);
          WiFi.mode(WIFI_STA);
          apOn = false;
        }
        state = State::Connected;
      } else if (millis() - connectStartMs > cfg::kWifiConnectTimeoutMs) {
        if (++tryPos < known.size()) {
          WiFi.disconnect();
          connectTo(known[tryOrder[tryPos]]);
          break;
        }
        Serial.println("[wifi] Verbindung fehlgeschlagen -> Access-Point");
        startAccessPoint();
      }
      break;

    case State::AccessPoint:
      // Heim-WLAN doch noch erreichbar geworden -> AP abschalten.
      if (staUp) {
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
        apOn = false;
        state = State::Connected;
      } else if (known.size() > 1 && !scanRunning && !WiFi.softAPgetStationNum() && millis() - connectStartMs > cfg::kWifiRetryMs) {
        searchKnown();  // nicht, solange jemand über den Access-Point auf der Webseite ist
      }
      break;

    case State::Connected:
      // Kurze Ausfälle behebt das automatische Neuverbinden
      if (staUp) lostMs = 0;
      else if (!lostMs) lostMs = millis() | 1;
      else if (known.size() > 1 && !scanRunning && millis() - lostMs > cfg::kWifiLostMs) {
        lostMs = 0;
        searchKnown();
      }
      break;

    default:
      break;
  }

  // Nicht bei jedem Bild messen: Beim Tab5 geht jede Abfrage über den Funk-Koprozessor
  if (!staUp) {
    staRssi = 0;
    rssiMs = 0;
  } else if (!rssiMs || millis() - rssiMs >= cfg::kWifiRssiMs) {
    rssiMs = millis() | 1;
    const int v = WiFi.RSSI();
    if (v) staRssi = v;  // 0 = Abfrage fehlgeschlagen
  }

  // Einmalige Dienste nach erfolgreicher Verbindung zum Heimnetz.
  if (state == State::Connected && staUp && !ntpStarted) {
    Serial.printf("[wifi] verbunden, IP %s\n", WiFi.localIP().toString().c_str());
    configTzTime(cfg::kTimezone, "pool.ntp.org", "time.google.com");
    ntpStarted = true;
    startMdns();
  }
}

bool connected() { return WiFi.status() == WL_CONNECTED; }

bool apActive() { return apOn; }

int rssi() { return staRssi; }

String ip() {
  if (connected()) return WiFi.localIP().toString();
  if (apActive()) return WiFi.softAPIP().toString();
  return "-";
}

String networkName() {
  if (connected()) return WiFi.SSID();
  if (apActive()) return apName;
  return "";
}

void startScan() {
  if (scanRunning) return;
  // Suchen geht nur mit aktiver Station (im AP-Modus läuft sie bereits mit)
  if (!(WiFi.getMode() & WIFI_STA)) WiFi.mode(WIFI_AP_STA);
  WiFi.scanDelete();
  scanRunning = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING;
  if (!scanRunning) Serial.println("[wifi] Suche konnte nicht gestartet werden");
}

bool scanning() {
  collectScan();
  return scanRunning;
}

std::vector<ScanResult> scanResults() { return scanList; }

std::vector<String> knownNetworks() {
  std::vector<String> names;
  for (const WifiSettings& w : known) names.push_back(w.ssid);
  return names;
}

bool preferNetwork(const String& ssid) {
  for (const WifiSettings& w : known) {
    if (w.ssid != ssid) continue;
    settings::saveNetwork(w);
    return true;
  }
  return false;
}

void forgetNetwork(const String& ssid) {
  settings::forgetNetwork(ssid);
  // Während der Suche und der Versuche zeigen Nummern in die Liste: danach gilt sie neu
  if (state == State::Searching || state == State::Connecting) {
    WiFi.disconnect();
    startAccessPoint();
  }
  known = settings::loadNetworks();
}

}  // namespace net
