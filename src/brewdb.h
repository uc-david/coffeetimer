// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file brewdb.h
 * @brief Bezüge automatisch ins Tagebuch auf opencoffeelab.com laden (optional).
 *
 * Das Gerät meldet sich mit einem Schlüssel an, den man auf opencoffeelab.com unter
 * Geräte erzeugt. Das Passwort des Kontos kennt es nie.
 *
 * Kaffee, Brühprofil und Mahlgrad lassen sich am Gerät oder auf brewdb wählen. brewdb
 * merkt sie sich je Erkennungsprofil (Platz): Ein Wechsel des Profils stellt alles um.
 *
 * Jeder Bezug landet zuerst als Datei im Flash (/brewdb) und wird erst nach der
 * Bestätigung des Servers gelöscht: Ohne WLAN oder nach einem Neustart geht nichts
 * verloren. Eine eindeutige Kennung verhindert doppelte Einträge.
 */
#pragma once

#include <Arduino.h>

#include <vector>

#include "filter_guide.h"
#include "shot_log.h"
#include "sound_sync.h"

namespace brewdb {

struct Config {
  bool enabled = false;
  char key[68] = {};  ///< verlässt das Gerät nur in Richtung opencoffeelab.com
};

/// Einstellungen laden, wartende Bezüge zählen (nach settings::begin()).
void begin();
/// Zyklisch aus loop(): startet den Versand, wenn etwas wartet und kein Bezug läuft.
void loop();

Config config();
/// Speichert die Einstellungen; ein neuer Schlüssel löst sofort einen Versuch aus.
void setConfig(const Config& c);
/// Nur dauerhaft speichern, gilt ab begin().
void saveConfig(const Config& c);
/// Sieht der Text wie ein Schlüssel von brewdb aus?
bool validKey(const char* key);

/// Fertigen Bezug in die Warteschlange stellen (nichts, wenn ausgeschaltet).
void add(const ShotRecord& rec, const shotlog::ShotInfo& info, const shotlog::Point* pts, size_t n);

/// Angaben zum Gießen in Brühprofilen für Filterkaffee und AeroPress. Unbekannte Zahlen: NAN.
struct Pour {
  float bloomG = NAN, bloomS = NAN;
  float pours = NAN;   ///< Güsse nach dem Blooming
  float pressS = NAN;  ///< nur AeroPress
  float rateGs = NAN;  ///< Gießgeschwindigkeit in g/s, nur Filterkaffee
};

/// Brühprofil oder Kaffee zur Auswahl. Unbekannte Zahlen: NAN.
struct Choice {
  uint32_t id = 0;
  String title;    ///< Name des Brühprofils bzw. Kaffees
  String sub;      ///< Rösterei
  float doseG = NAN, yieldG = NAN, timeS = NAN;  ///< yieldG: bei Filterkaffee und AeroPress das Wasser
  Pour pour;
  // nur Brühprofile:
  uint32_t coffeeId = 0;
  String coffee, grind;
  String basket;         ///< Sieb, beim eigenen Siebträger mit dessen Namen davor
  float grindTimeS = NAN;
  bool mine = false;
  uint32_t setupId = 0;  ///< Setup des eigenen Brühprofils (0 = unbekannt)
};

/// Neues Brühprofil, das am Gerät angelegt wird. Unbekannte Zahlen: NAN.
struct Draft {
  uint32_t copyOf = 0;    ///< Vorlage (0 = ohne)
  uint32_t coffeeId = 0;
  String title, coffee, grind;
  filter::Kind kind = filter::Kind::Espresso;
  float doseG = NAN, yieldG = NAN, timeS = NAN, grindTimeS = NAN;  ///< yieldG: wie bei Choice
  Pour pour;
};

/// Setup auf brewdb: Maschine + Mühle.
struct Gear {
  uint32_t id = 0;
  String name;
  String sub;  ///< Maschine und Mühle
  bool kindKnown = false;  ///< nennt brewdb die Zubereitungsart?
  filter::Kind kind = filter::Kind::Espresso;
  uint32_t machineId = 0, grinderId = 0;
  String machine, grinder;
  /// Stand des Eingelernten auf brewdb (0 = keins). hasSounds: brewdb kennt das überhaupt.
  bool hasSounds = false;
  uint32_t setupRev = 0, machineRev = 0, grinderRev = 0;
};

/// Was auf brewdb für das aktive Erkennungsprofil eingestellt ist.
struct Setup {
  bool known = false;   ///< schon vom Server gelesen?
  uint32_t coffeeId = 0;
  String coffee, roaster;
  uint32_t setupId = 0; ///< Maschine und Mühle ("Setup"), 0 = keins
  String setupName, setupSub;
  bool kindKnown = false;     ///< die Zubereitungsart kommt von brewdb und gilt
  filter::Kind kind = filter::Kind::Espresso;
  bool guided = false;        ///< das Brühprofil liefert das Rezept zum geführten Brühen
  filter::Recipe guide;
  Pour pour;
  uint32_t recipeId = 0;
  String recipe;        ///< Name des Brühprofils ("" = keins)
  String recipeBasket;  ///< Sieb des Brühprofils ("" = unbekannt)
  String portafilter;   ///< eigener Siebträger des Brühprofils mit Sieb, zur Anzeige ("" = keiner eingetragen)
  float doseG = NAN, yieldG = NAN, timeS = NAN;  ///< Ziel aus dem Brühprofil, yieldG wie bei Choice
  String grinder, grind;
  float grindTimeS = NAN;        ///< an der Mühle eingestellte Mahldauer
  float recipeGrindTimeS = NAN;  ///< Mahldauer im Brühprofil
  String recipeGrind;       ///< Mahlgrad im Brühprofil (weicht evtl. vom eingestellten ab)
  bool recipeMine = false;  ///< eigenes Brühprofil, darf geändert werden
  bool recipeElsewhere = false;  ///< eigenes Brühprofil, gehört aber zu einem anderen Setup
  uint32_t recipeSetupId = 0;    ///< Setup des eigenen Brühprofils
  float portafilterG = NAN;      ///< leerer Siebträger mit Sieb laut eigenem Brühprofil
  String slotCoffee[cfg::kProfileSlots];  ///< Kaffee je Erkennungsprofil
  uint32_t slotSetup[cfg::kProfileSlots] = {};  ///< Setup je Erkennungsprofil laut brewdb (am Gerät zählt SlotSummary::setupId)
  std::vector<Gear> setups;   ///< alle eigenen Setups (leer: brewdb kennt keine oder ist noch alt)
};
Setup setup();
/// Einstellung neu lesen, falls sie älter als eine Minute ist (auf brewdb geändert?).
void refresh();
/// Verbindung bereithalten, solange jemand eine Auswahl offen hat (laufend aufrufen).
/// Der Aufbau dauert rund 4 s, eine Anfrage über die offene Verbindung nur Bruchteile davon.
void keepWarm();

/// Auswahlliste, die loadRecipes() bzw. searchCoffees() füllt.
enum class ListKind : uint8_t { Recipes, Coffees };
struct ChoiceList {
  ListKind kind = ListKind::Recipes;
  bool loading = false;
  uint32_t seq = 0;     ///< ändert sich mit jeder neuen Liste
  std::vector<Choice> items;
};
ChoiceList choices();
/// Nur Art, Ladezustand und Zähler (ohne die Einträge zu kopieren).
void choicesState(ListKind& kind, bool& loading, uint32_t& seq);

/// Aufträge an brewdb. @return false ohne Schlüssel, ohne WLAN oder wenn noch einer läuft
bool loadRecipes();
bool searchCoffees(const String& text);  ///< leer = zuletzt verwendete
bool chooseRecipe(uint32_t id);
bool chooseCoffee(uint32_t id);
enum class SetupChoice : uint8_t { Switched, Assigning, Full, Busy };
/// Setup wählen: wechselt auf seinen Platz oder belegt einen freien. Assigning: brewdb wird gefragt,
/// das Gerät wechselt erst nach der Bestätigung. Full: kein Platz frei.
/// Liegt auf brewdb Eingelerntes dazu, lädt das Gerät es danach. @param into Platz (ab 0), der dafür frei gemacht wird; -1 = automatisch
SetupChoice chooseSetup(uint32_t id, int into = -1);
/// Ist das Eingelernte eines Platzes auf brewdb gesichert?
soundsync::State soundState(uint8_t slot);
/// Eingelerntes zum Setup von brewdb holen (ersetzt das am Gerät) bzw. dort das andere ersetzen.
/// @return false ohne Verbindung, während eines Bezugs oder wenn noch ein Auftrag läuft
bool loadSounds(uint32_t setupId);
bool saveSounds(uint32_t setupId);
bool setGrind(const String& grind);
bool setGrindTime(float seconds);  ///< NAN = keine
/// "4.6" -> "4,6": Eingabe mit Punkt oder Komma, gespeichert und gezeigt wird das Komma. "2.5.1" bleibt.
String commaGrind(const String& grind);
bool saveGrind();  ///< Mahlgrad und Mahldauer ins eigene Brühprofil übernehmen
/// Bezug von der SD-Karte (Zeitpunkt wie shotlog::Entry::stamp) ins eigene Brühprofil übernehmen,
/// mit dem er gebrüht wurde: Kurve, Dosis, Ertrag, Zeit und Mahlgrad. Er muss schon auf brewdb sein.
bool saveShot(const char* stamp);
/// Legt ein privates Brühprofil auf brewdb an und wählt es aus.
bool createRecipe(const Draft& d);
/// Hat der letzte Auftrag geklappt?
bool lastOk();
/// Läuft gerade ein Auftrag?
bool working();
/// Meldung zum letzten Auftrag; seq ändert sich bei jeder neuen.
String result(uint32_t& seq);

/// Stand beim Hochladen der Bezüge von der SD-Karte.
struct Import {
  bool running = false;
  size_t done = 0;     ///< bearbeitet (gesendet oder übersprungen)
  size_t total = 0;
  size_t skipped = 0;  ///< ohne Uhrzeit oder unlesbar
};
/**
 * Alle Bezüge der SD-Karte hochladen, der älteste zuerst (nur Tab5). Läuft nebenbei
 * und nach einem Neustart weiter. Schon hochgeladene erkennt brewdb an der Kennung.
 * @return Anzahl der Bezüge (0 = keine Karte, keine Bezüge oder brewdb ausgeschaltet)
 */
size_t startImport();
void stopImport();
Import importStatus();

/// Verbindung prüfen und Wartendes sofort senden.
void test();

bool busy();
size_t pending();
/// Lesbarer Zustand für Webseite und Display.
String stateText();

}  // namespace brewdb
