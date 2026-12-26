// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file machine.h
 * @brief Optionale Anbindung einer La-Marzocco-Maschine (Linea Micra, Linea Mini …) über Bluetooth.
 *
 * Ohne Cloud und ohne WLAN: Die Maschine wird direkt per Bluetooth LE
 * angesprochen (Protokoll aus dem Open-Source-Projekt pylamarzocco, das auch
 * Home Assistant verwendet).
 *
 * Anmeldung: Die Maschine verlangt nach dem Verbinden einen Token. Er lässt
 * sich einmalig von der Maschine lesen, solange sie im Pairing-Modus ist
 * (readToken()), von Hand eintragen oder – mit hinterlegtem La-Marzocco-Konto –
 * aus der Cloud holen (lm_cloud). Lehnt die Maschine den Token ab, wird er mit
 * dem Konto automatisch erneuert.
 *
 * Was die Maschine per Bluetooth liefert bzw. annimmt:
 *  - Live-Meldungen zum Bezug (Start, laufende Zeit, Ende, Spülen) – damit
 *    startet/stoppt der Timer exakt mit dem Brühventil statt über Mikrofon/Vibration
 *  - Betriebsart (An / Eco / Standby), Kessel-Temperaturen (Ist und Soll),
 *    Dampfkessel an/aus, Wassertank
 *  - Befehle: Ein/Standby, Dampfkessel an/aus, Kaffee-Temperatur, Dampfstufe
 *    (Micra/Mini R: 1–3), Smart-Standby
 *
 * Ablauf wie bei der Waage: Ein eigener Task sucht die Maschine, verbindet
 * sich, meldet sich an, abonniert die Bezugsmeldungen, liest regelmäßig den
 * Zustand und verbindet sich bei Abbruch neu. Befehle aus anderen Tasks werden
 * nur vorgemerkt – alle Funktionen hier sind threadsicher.
 */
#pragma once

#include <Arduino.h>

#include <vector>

namespace machine {

constexpr size_t kAddrLen = 18;   ///< "aa:bb:cc:dd:ee:ff" + '\0'
constexpr size_t kNameLen = 24;
constexpr size_t kTokenLen = 160;  ///< Länge ist nicht dokumentiert -> großzügig
constexpr size_t kCloudLen = 64;   ///< E-Mail bzw. Passwort des La-Marzocco-Kontos

/// Einstellungen (im NVS gespeichert, gelten für alle Profile).
struct Config {
  bool enabled = false;     ///< Anbindung aktiv (Bluetooth an)
  /// Bezugszeit von der Maschine statt über Mikrofon/Vibration (solange verbunden).
  bool shotSource = true;
  /// Gekoppelte Maschine: nur mit dieser Adresse verbinden. Leer = erste passende Maschine.
  char boundAddr[kAddrLen] = "";
  char boundName[kNameLen] = "";
  char token[kTokenLen] = "";  ///< Bluetooth-Token der Maschine
  /// La-Marzocco-Konto: damit wird ein abgelehnter Token automatisch erneuert. Leer = aus.
  char cloudUser[kCloudLen] = "";
  char cloudPass[kCloudLen] = "";
};

/// Bei der Suche gefundene Maschine.
struct Found {
  char name[kNameLen] = "";
  char addr[kAddrLen] = "";
  int rssi = 0;  ///< Signalstärke in dBm; 0 = gerade verbunden
};

enum class State : uint8_t { Off, NoToken, Scanning, Connecting, Connected, AuthFailed };
enum class Mode : uint8_t { Unknown, On, Eco, Standby };

/// Zustand der Maschine (threadsicher kopiert). NAN / -1 = noch unbekannt.
struct Status {
  State state = State::Off;
  Mode mode = Mode::Unknown;
  char name[kNameLen] = "";    ///< Bluetooth-Name, z. B. "MICRA_MR012345"
  char addr[kAddrLen] = "";
  char model[16] = "";         ///< Modellfamilie laut Maschine, z. B. "MICRA"
  float coffeeTemp = NAN;      ///< Kaffeekessel Ist in °C
  float coffeeTarget = NAN;    ///< Kaffeekessel Soll
  float steamTemp = NAN;       ///< Dampfkessel Ist
  float steamTarget = NAN;     ///< Dampfkessel Soll (Micra: 126 / 128 / 131 = Stufe 1 / 2 / 3)
  int8_t steamEnabled = -1;    ///< Dampfkessel an (1) / aus (0)
  int8_t waterOk = -1;         ///< Wasser vorhanden (Tank voll oder Festwasser)
  bool brewing = false;        ///< Bezug läuft laut Maschine
  bool backflush = false;      ///< Rückspülen läuft
  float lastShotS = NAN;       ///< Dauer des letzten Bezugs laut Maschine
  int8_t standbyEnabled = -1;  ///< Smart-Standby
  uint16_t standbyMinutes = 0;
  bool standbyAfterBrew = true;  ///< Standby-Zeit zählt ab letztem Bezug (sonst ab Einschalten)
};

/// Bezugs-Ereignis der Maschine für den Timer.
struct Event {
  bool started = false;  ///< true = Bezug beginnt, false = endet
  uint32_t atMs = 0;     ///< Zeitpunkt in millis() (Start rückdatiert, Ende laut Maschine)
  bool flush = false;    ///< Ende eines Spülvorgangs/Rückspülens -> nicht in die Historie
};

/// Lädt die Einstellungen und startet den Maschinen-Task.
void begin();

Config config();
/// Übernimmt und speichert neue Einstellungen.
void setConfig(const Config& c);

Status status();
const char* stateText();   ///< Klartext für Anzeige
const char* modeText(Mode m);
bool connected();          ///< verbunden und angemeldet
/// Timer folgt der Maschine (eingeschaltet, Option aktiv, Bezugsmeldungen abonniert).
bool shotSourceActive();
/// Nächstes Bezugs-Ereignis abholen. false = keins.
bool pollEvent(Event& e);

// Suche und Kopplung
void startSearch();
bool searching();
std::vector<Found> found();
void bind(const char* addr, const char* name);
void unbind();
/**
 * Maschine vergessen: trennt die Verbindung, löscht Kopplung, Token und Konto und
 * schaltet die Anbindung aus. Danach wird sie wie beim ersten Mal eingerichtet.
 */
void forget();
/// Ist etwas gespeichert, das forget() löschen würde?
bool remembered();
/**
 * Liest den Token von der Maschine (sie muss dazu im Pairing-Modus sein) und
 * speichert ihn. Läuft im Maschinen-Task; Ergebnis über lastResult().
 */
void readToken();
bool readingToken();
/**
 * Holt den Token mit dem hinterlegten Konto aus der La-Marzocco-Cloud (WLAN nötig)
 * und meldet sich damit neu an. Passiert auch automatisch, wenn die Maschine den
 * Token ablehnt. Ergebnis über lastResult().
 */
void fetchCloudToken();
bool fetchingCloudToken();
/// Die Cloud hat E-Mail/Passwort abgelehnt (bis sie geändert werden kein automatischer Versuch).
bool cloudLoginRejected();
/**
 * Startet das Rückspül-Programm über die La-Marzocco-Cloud (Konto und WLAN nötig,
 * die Maschine muss mit der Cloud verbunden sein). Danach Blindsieb mit Reiniger
 * einsetzen und den Hebel betätigen. Ergebnis über lastResult().
 */
void startBackflush();
bool startingBackflush();

// Befehle (werden vom Maschinen-Task gesendet, Rückmeldung über lastResult())
void setPower(bool on);
void setSteam(bool on);
void setCoffeeTemp(float celsius);
void setSteamLevel(uint8_t level);  ///< 1–3 (Micra / Mini R)
void setStandby(bool enabled, uint16_t minutes, bool afterBrew);
/// Rückmeldung des letzten Befehls bzw. der Token-Abfrage (Klartext).
String lastResult();

/// Grenzen der Kaffee-Temperatur in °C.
constexpr float kCoffeeTempMin = 80.0f;
constexpr float kCoffeeTempMax = 100.0f;

/// Diagnose: Zustand, Meldungen, letzte Rohdaten.
void diagnostics(String& out);

}  // namespace machine
