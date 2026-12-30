# Coffee Timer für Siebträgermaschinen (M5Stack CoreS3 und Tab5)

Ein Shot-Timer, der **ohne Eingriff in die Maschine** erkennt, wann die Pumpe läuft – am Geräusch und optional
an der Vibration. Er misst die Bezugszeit, arbeitet mit gängigen **Bluetooth-Kaffeewaagen** zusammen und wiegt
beim Mahlen automatisch den **gemahlenen Kaffee** ab. Bedienung am Touch-Display und parallel über eine Webseite.

## Funktionen

- **Automatischer Shot-Timer:** startet und stoppt mit der Pumpe – erkannt über das Mikrofon, den
  Beschleunigungssensor (Gerät steht auf der Maschine) oder beides zusammen.
- **Einlernen statt Einstellen:** Pumpe, Mühlen und Störgeräusche (z. B. Milchaufschäumer) werden jeweils
  einmal aufgenommen. Jede Aufnahme ist eigenständig – die Reihenfolge ist egal.
- **Bluetooth-Waagen:** Felicita (Arc, Incline, Parallel), Acaia (Lunar, Pearl, Pyxis, Cinco …),
  Bookoo Themis, Decent Scale. Gewicht und Durchfluss live, Endgewicht in der Historie.
- **Mühlen-Tara:** Läuft eine eingelernte Mühle, wird die Waage tariert, so dass sie den gemahlenen Kaffee zeigt –
  egal ob der leere Siebträger schon auf der Waage liegt oder erst gefüllt aufgelegt wird. Der Kaffee steht groß auf
  dem Display, die Dosis wird dem nächsten Bezug zugeordnet (Historie: `18,0 g → 36,2 g (1:2,0)`). Am Tab5 erscheint
  dazu eine Taste **SIEBTRÄGER TARIEREN**, sobald der leere Siebträger auf der Waage liegt.
- **La Marzocco (Linea Micra u. a.) per Bluetooth – ohne Cloud und ohne WLAN:** Die Maschine meldet Start und
  Ende des Bezugs selbst (Timer exakt mit dem Brühventil), zeigt Betriebsart, Kessel-Temperaturen und Wassertank
  und lässt sich schalten: Ein/Standby, Dampfkessel, Kaffee-Temperatur, Dampfstufe, Smart-Standby; Rückspülen über
  die La-Marzocco-Cloud.
- **Geführtes Brühen** für Filterkaffee (mit der Waage) und AeroPress (nur nach Zeit): Blooming, Güsse, Warten und
  Pressen Schritt für Schritt nach Rezept, mit Signaltönen.
- **Bis zu 3 Mühlen** und 3 Störgeräusche je Setup, **5 Setups** (z. B. verschiedene Maschinen).
- **Bezüge auf der SD-Karte (Tab5):** jeder Bezug mit Brühkurve, ansehen am Display und auf der Webseite.
- **Sprachen:** Deutsch, English, Français, Español, Italiano – Display, Webseite und Meldungen.
- **Uhrzeit** per NTP, gespeichert in der eingebauten RTC (läuft auch ohne WLAN weiter).
- **Webseite** mit allen Einstellungen, Historie, Sicherung der Setups als Datei, Diagnosebericht und Firmware-Update.
- **Online-Update:** neue Versionen direkt am Gerät, auf seiner Webseite oder über opencoffeelab.com installieren.
- **Akkuanzeige** (am Tab5 aus Spannung und Strom geschätzt, auch beim Laden), Firmware-Update über WLAN, Access-Point zur Ersteinrichtung.

## Hardware

- **M5Stack CoreS3** (ESP32-S3, Touch-Display, Mikrofon, Beschleunigungssensor, RTC, Akku) **oder**
- **M5Stack Tab5** (ESP32-P4, 5-Zoll-Display 1280×720, Mikrofon, Beschleunigungssensor, RTC, Akku; WLAN und
  Bluetooth über den eingebauten ESP32-C6) – gleiche Funktionen, eigene Oberfläche für das große Display
  (siehe [Bedienung am Tab5](#bedienung-am-tab5))
- optional eine der oben genannten Bluetooth-Waagen
- optional eine La-Marzocco-Maschine mit Bluetooth (Linea Micra; Linea Mini (R) und GS3 nutzen dasselbe Protokoll)

## Installation

Am einfachsten geht es beim Tab5 ohne weitere Programme auf [opencoffeelab.com/flash](https://opencoffeelab.com/flash) (Chrome oder Edge am Computer).
WLAN und Geräteschlüssel lassen sich dort gleich mitgeben. Selbst bauen:

1. [PlatformIO](https://platformio.org/) installieren (z. B. als Erweiterung für VS Code).
2. Repository klonen und das Gerät per USB anschließen.
3. Bauen und flashen:
   - CoreS3: `pio run -e m5stack-cores3 -t upload`
     (klappt die Verbindung nicht: Reset-Taste ca. 2 s halten, bis die grüne LED leuchtet → Download-Modus)
   - Tab5: `pio run -e m5stack-tab5 -t upload`
4. Ohne WLAN-Daten öffnet das Gerät den Access-Point **CoffeeTimer-XXXX** (offen). Damit verbinden,
   `http://192.168.4.1` öffnen, unter *WLAN* die Zugangsdaten eintragen → das Gerät startet neu.
5. Danach ist die Webseite unter `http://coffeetimer.local` bzw. der IP erreichbar (CoreS3: oben im Display, Tab5: *Menü → Übersicht*).

Nur 2,4-GHz-WLAN. Ist keins der gemerkten Netze erreichbar, öffnet das Gerät nach 15 s je Netz wieder den Access-Point und
versucht die Verbindung im Hintergrund weiter.

## Erste Schritte

1. Gerät nah an die Maschine stellen (die Pumpe sitzt meist unten/hinten) – für die Vibrationserkennung
   **auf** die Maschine, z. B. auf die Tassenablage.
2. **TEACH → PUMPE:** einen normalen Bezug einlernen, danach weitere Varianten **ergänzen** (siehe
   [Einlernen](#einlernen-teach)).
3. **TEACH → MÜHLE:** jede Mühle mahlen lassen (für die Mühlen-Tara und damit sie nicht als Pumpe gilt).
4. Optional **TEACH → STÖRGER.** für weitere Geräusche wie den Milchaufschäumer.

   Am Tab5 heißt **TEACH** *Menü → Teach-in → EINLERNEN*.
5. Optional Waage einschalten, Siebträger wiegen und *Mühlen-Tara* aktivieren (siehe [Waage](#waage)).

Ohne Teach arbeitet ein **Standardprofil**: Es erkennt jedes gleichmäßige Geräusch deutlich über dem
automatisch gemessenen Raumpegel. Das ist nur eine Notlösung – zuverlässig wird es mit dem Teach (KI).

## Bedienung am Display

**Hauptbildschirm**

- Statuszeile: *Bereit*, *Pumpe läuft*, *<Mühle> läuft*; rechts das aktive Setup. Erkannte Störgeräusche ändern
  die Anzeige nicht.
- Große Zahl: der Timer – beim Mahlen automatisch der gemahlene Kaffee. **Antippen** schaltet zwischen Timer und
  Gewicht um; beginnt oder endet das Mahlen bzw. ein Bezug, gilt wieder die Automatik.
- Waagenzeile mit Gewicht bzw. Zeit und Durchfluss.
- Messbalken der Erkennung (Pegel, KI „klingt nach Pumpe“, ggf. Vibration).
- **TEACH** · **RESET** · **INFO**
- **RESET** ohne Waage: Bezugszeit, Mahldauer und Dosis auf 0. Mit verbundener Waage öffnet sich eine Auswahl: **ALLES AUF 0**
  oder einzeln **BEZUGSZEIT** (Zeit am Display), **GEWICHT** (Waage tarieren) und **WAAGEN-ZEIT** (Timer an der
  Waage).

**INFO** zeigt WLAN, Adresse, Setup, KI-Trainingsstand und Kennwerte; **EMPF − / +** ändert die Empfindlichkeit.
**EINST.** enthält alle Einstellungen: Zeile antippen, mit **− / +** ändern, unten auf „< Seite >“ blättern.
Lösch-Aktionen erst nach zweitem Tippen („SICHER?“). Änderungen wirken sofort und werden kurz danach gespeichert.

**Sprache:** *EINST. → Sprache* (CoreS3), *Menü → Gerät → Sprache* (Tab5) oder die Auswahl **DE / EN / FR / ES / IT**
oben auf der Webseite. Die Einstellung gilt für Display, Webseite und Meldungen und bleibt nach einem Neustart
erhalten. Diagnosebericht, serielles Log und die Dateien auf der SD-Karte bleiben deutsch.

**Energiesparen:** Nach der unter *EINST. → Display dimmen* bzw. auf der Webseite unter *Display* gewählten Zeit ohne Aktivität (Standard 5 min, „nie“
schaltet es ab) wird das Display gedimmt und 30 s später ausgeschaltet. Erkennung, WLAN und Bluetooth laufen weiter.
Berühren, ein Bezug, die Mühle, Teach oder eine Gewichtsänderung an der Waage wecken es; die weckende Berührung
löst keinen Button aus.

## Bedienung am Tab5

Gleiche Funktionen wie am CoreS3, aufgeteilt für das große Display (quer, 1280×720):

- **Hauptseite:** oben neben der Uhrzeit das Setup (hochkant bei Maschine und Mühle) und rechts das WLAN (Balken = Empfang, grün = Heimnetz, orange = eigener Access-Point), links Status, die Zubereitungsart, Kaffee mit Mahlgrad und Ziel, Maschine, Mühle und Sieb, darunter die große Zahl (Timer bzw. beim Mahlen das Gewicht,
  **antippen** zum Umschalten), während und nach dem Bezug die **Brühkurve**. Rechts Karten für die **Maschine**
  (Betriebsart, Kaffee- und Dampftemperatur, Wassertank, Schalter **Ein / Standby**), die **Waage** (Gewicht,
  Durchfluss, Dosis, ggf. Taste **SIEBTRÄGER TARIEREN**), die **Erkennung** (Messbalken) und die **letzten Bezüge**
  mit Uhrzeit bzw. Datum, Gewicht und Verhältnis. Steckt eine SD-Karte, kommen sie von dort (auch nach einem
  Neustart), antippen öffnet alle. Unten **KAFFEE** (Setup, Kaffee und Brühprofil
  wählen) · **RESET** · **MENÜ**.
- **MENÜ:** links die Bereiche *Übersicht* (WLAN, Webseite, Setup, KI-Stand, Waage, Maschine, SD-Karte,
  Firmware), *Kaffee* (was gerade zubereitet wird: Setup, Kaffee, Brühprofil; *Setup → WECHSELN* öffnet die Setups zum Wählen,
  Einlernen, Ansehen und Löschen), *Waage* (inkl. „verbundene
  Waage merken“), *Maschine* (inkl. Smart-Standby und La-Marzocco-Konto), *Teach-in* (Pumpe, Mühle oder Störgeräusch **einlernen**, *Teach-Parameter* wie Empfindlichkeit und Verzögerung, Mühlen umbenennen/löschen,
  Störgeräusche einzeln oder alle löschen, KI-Stand, Pumpe zurücksetzen) und *Gerät* (Sprache, Display dimmen,
  Historie (nur ohne SD-Karte), WLAN einrichten, Diagnosebericht, SD-Karte, Ausrichtung, Farbschema). Jede Zeile hat ihre eigenen
  Bedienelemente: Schalter, **− / +** oder eine Aktion (*SUCHEN*, *KOPPELN*, *LÖSCHEN* …). Lange Listen mit dem
  Finger verschieben. Lösch-Aktionen erst nach zweitem Tippen („SICHER?“).
- **Schalter**, die die Maschine umstellen (Ein/Standby, Dampfkessel …), zeigen „schaltet …“, bis die Maschine
  den neuen Zustand meldet (danach wird sie einige Sekunden lang jede Sekunde abgefragt). Meldet sie ihn nicht
  innerhalb von 12 s, erscheint ein Hinweis. Antippen geht auf der ganzen Zeile; gedrückte Flächen werden
  umrandet.
- **Texte** (Setup- und Mühlennamen, WLAN, La-Marzocco-Konto) über eine Bildschirmtastatur (QWERTZ mit
  Umlauten, **?123** für Sonderzeichen). **WLAN einrichten** sucht die Netze in der Nähe; nach dem Speichern
  startet der Tab5 neu.
- Damit geht am Tab5 alles, was auch die Webseite kann – außer **Dateien**: Firmware hochladen und
  Setups sichern/einspielen gehen nur über die Webseite.
- Die **Webseite** ist gleich aufgebaut: *Bezug* zeigt Setup, Kaffee, Brühwerte und Geräte über der Zeit, *SETUP* und
  *Kaffee → Setup → WECHSELN* öffnen die Setups. Eingelernt wird unter *Teach-in* oder direkt am Setup.
- **Ausschalten** (Menü → Übersicht) nimmt den Tab5 nach zweitem Tippen ganz vom Strom. Während eines Bezugs, beim Einlernen
  und beim Update ist es gesperrt. Einschalten mit der Taste am Gehäuse.
- **Display drehen** (Menü → Gerät) dreht die Anzeige um 180°, falls der Tab5 andersherum steht.

### Geführtes Brühen (Filterkaffee und AeroPress)

Jedes Setup hat eine **Zubereitung**: *Espresso*, *Filterkaffee* oder *AeroPress*. Einstellen unter *Kaffee* (Tab5 und
Webseite; am CoreS3 über die Webseite). Kommt das Setup von Open Coffee Lab, gilt die Zubereitung von dort. Bei Filterkaffee und
AeroPress ist die Erkennung aus, es gibt nichts einzulernen.

**Filterkaffee** läuft über die Waage:

1. Leeres Gefäß tarieren, Kaffeemehl wiegen, **DOSIS OK**. Das Gerät tariert. Weicht die Dosis vom Rezept ab, wird das
   Wasser im gleichen Verhältnis angepasst.
2. Aufsetzen und angießen. Die Zeit startet mit dem ersten Wasser von selbst.
3. Das Display sagt, was zu tun ist: *Blooming: bis 40 g gießen*, *Nächster Guss in 0:12*, *Gießen bis 213 g*,
   *Durchlaufen lassen*.
4. Filter abnehmen oder **FERTIG** beendet. Kurz anheben oder schwenken beendet nicht.

Ohne Waage führt das Gerät nach Zeit: mit **START** beginnen.

**AeroPress** läuft nur nach Zeit, die Waage wird dabei nicht benutzt. **Nicht auf der Waage pressen**, der Druck kann sie
beschädigen. **START** beim Aufgießen, dann *Ziehen lassen*, *Langsam pressen*, **FERTIG**.

- **Rezept:** Kaffee, Wasser, Blooming, Güsse, Gesamtzeit und Pressen kommen vom gewählten Brühprofil auf Open Coffee Lab. Ohne
  Brühprofil lassen sie sich unter *Kaffee* einstellen.
- **Gießgeschwindigkeit:** Beim Gießen zeigt das Gerät g/s mit einem grünen Zielbereich und *schneller gießen*, *gut so* oder
  *langsamer gießen*, danach den Mittelwert des Gusses. Das Ziel steht im Brühprofil (üblich für die V60: 4–8 g/s), ohne Ziel gibt es
  nur den Messwert.
- **Signaltöne** je Setup *aus*, *leise* oder *laut*: zwei kurze Töne beim Erreichen der Wassermenge, ein langer nach
  Ablauf einer Zeit, drei am Ende.
- **RESET** während des Brühens verwirft den Kaffee, am Display erst nach dem zweiten Tippen.
- In Historie und Tagebuch steht statt des Ertrags das aufgegossene **Wasser**.

### Bezüge automatisch an opencoffeelab.com senden

Der Coffee Timer kann jeden Bezug in dein Tagebuch auf [opencoffeelab.com](https://opencoffeelab.com) laden: Zeit, Dosis,
Gewicht in der Tasse, eingestellte Temperatur, Maschine, gemessene Mahldauer und mit Waage die Brühkurve.

1. Auf opencoffeelab.com anmelden, *Geräte* öffnen und einen Schlüssel erzeugen.
2. Auf der Webseite des Geräts unter *Verbindung zu opencoffeelab.com* den Schlüssel eintragen und **Übernehmen**.
   Am Tab5 geht das auch direkt: *Menü → Kaffee → SCHLÜSSEL*.
3. Auf opencoffeelab.com unter *Geräte* Maschine und Mühle anlegen und daraus ein **Setup** zusammenstellen.
   Alles baut darauf auf: **Setup** (Maschine + Mühle) → **Brühprofil** (Kaffee + Setup + Sieb + Brühwerte) → **Bezug**.
   Ein anderes Sieb braucht andere Werte und ist deshalb ein eigenes Brühprofil. Es wechselt mit dem Brühprofil, geändert wird es auf opencoffeelab.com.
4. Unter *Kaffee → Setup → WECHSELN* (Tab5: Taste *KAFFEE* auf der Hauptseite; Webseite auch mit *SETUP* auf der Titelseite) das Setup **wählen**. Danach Pumpe und Mühle **einlernen**. Die Erkennung
   hängt an den Geräten: Pumpengeräusch, Empfindlichkeit und Vibration an der Maschine, das Mahlgeräusch an der Mühle,
   Störgeräusche am Setup. Eine Maschine oder Mühle, die in mehreren Setups steckt, lernst du nur einmal ein. Alles
   wechselt mit dem Setup, auch ohne WLAN. Aufnahmen ohne Setup bekommt das erste gewählte. Sind dabei mehrere Mühlen
   eingelernt, unter *Teach-in* mit *ZUORDNEN* die richtige wählen, die übrigen bleiben.
   Bisherige Aufnahmen teilt das Gerät beim ersten Kontakt mit Open Coffee Lab selbst auf, die alten Dateien bleiben im Ordner
   `/sicherung` seines Speichers. Ein Gerät merkt sich bis zu fünf Setups. Für weitere zuerst eins löschen: Das entfernt
   nur Aufnahmen am Gerät, die kein anderes Setup braucht, auf Open Coffee Lab bleibt alles. Sind alle Plätze belegt und du wählst ein
   weiteres, fragt das Gerät, welches dafür weg soll. Bekommt das Gerät auf Open Coffee Lab ein
   anderes Setup, wechselt es von selbst dorthin.
5. Unter *Kaffee* einstellen, was du gerade zubereitest:
   1. **Kaffee** aus der Datenbank von Open Coffee Lab. Er bringt dein Brühprofil zu diesem Kaffee mit, falls es eines gibt.
   2. **Brühprofil** (eigene und gemerkte): Es bringt Mahlgrad und Ziel mit. Der Tab5 zeigt nur die des gewählten
      Kaffees, *ALLE* auch die übrigen. Bei fremden Profilen bleiben deine Maschine und Mühle eingetragen.
      Gehört ein eigenes zu einem anderen Setup, steht das dabei; *KOPIEREN* legt eins für dieses an.
   3. **Mahlgrad** nachstellen. Weicht er vom Brühprofil ab, steht das dabei; *INS PROFIL* übernimmt ihn dorthin.
      Punkt und Komma gehen beide, gespeichert wird das Komma.
   4. **Mahldauer**, die an der Mühle eingestellt ist. *MESSWERT* übernimmt die zuletzt gemessene Zeit, *INS PROFIL*
      schreibt Mahlgrad und Mahldauer ins Brühprofil.

   **Neues Brühprofil am Tab5:** *Brühprofil → WÄHLEN*, dann bei einem vorhandenen *KOPIEREN* oder unten *NEU*. Name,
   Kaffee, Dosis, Ertrag, Zeit, Mahlgrad und Mahldauer anpassen und *ANLEGEN*. Kopien gelten für den gerade gewählten Kaffee.
   Das Profil ist auf Open Coffee Lab zunächst privat und sofort ausgewählt. Die Vorlage bleibt unverändert.

### Gerät mitnehmen oder tauschen

- **WLAN:** Das Gerät merkt sich bis zu fünf WLANs und verbindet sich mit dem, das da ist, auch wenn es eingeschaltet den Ort
  wechselt. Sind mehrere da, gewinnt das zuletzt gewählte. Tab5: *Menü → Gerät → WLAN → ÄNDERN*, dort auch *VERGESSEN*.
- **Eingelerntes:** Pumpe mit Einstellungen und Vibration (je Maschine), Mahlgeräusch (je Mühle), Störgeräusche und Ruhe (je Setup)
  samt KI-Trainingsdaten sichert das Gerät etwa 10 s nach der letzten Änderung auf Open Coffee Lab. Das sind Klangbilder, keine Tonaufnahmen.
- **Setup holen:** *Setups → WÄHLEN* legt ein Setup von Open Coffee Lab auf einen Platz und lädt, was dazu eingelernt ist. Das Setup
  wechselt nie von selbst mit dem WLAN.
- **Woanders neu eingelernt:** Dann steht beim Setup *neuere Aufnahmen auf Open Coffee Lab*, *LADEN* holt sie. Wurde an zwei Geräten
  Verschiedenes eingelernt, entscheidest du: *LADEN* nimmt die von Open Coffee Lab, *SICHERN* die vom Gerät.
- **Einstellungen:** Waage (Kopplung, Auto-Tara, Timer, Mühlen-Tara), Maschine (Bluetooth, Kopplung, Bezug von der Maschine) und Gerät
  (Sprache, Display dimmen, Mikrofon-Verstärkung) sichert das Gerät einige Sekunden nach jeder Änderung, für jedes Gerät getrennt. Wurde beim
  Flashen alles gelöscht, holt es sie zurück, sobald WLAN und Geräteschlüssel da sind. Der Schlüssel muss zum selben Gerät auf Open Coffee Lab
  gehören. Was du davor schon eingestellt hast, bleibt. Sonst gilt immer der Stand am Gerät, *Geräte → Gerät* zeigt ihn nur an.
- **Nur am Gerät** bleiben WLAN-Passwörter und der Zugang zur La Marzocco (Konto und Token).

Änderst du etwas auf Open Coffee Lab, übernimmt es der Tab5 innerhalb einer Minute, solange das Display an ist, sonst kurz nach
dem Aufwecken. Während eines Bezugs oder beim Mahlen fragt er nicht nach.

Die Auswahl gilt für alle neuen Bezüge. Jedes Setup merkt sich seine eigene: Wer es wechselt,
wechselt damit Erkennung, Kaffee und Brühprofil. Ohne Open Coffee Lab zeigt *Setups* die fünf Plätze mit frei wählbaren Namen. Gibt es zu einem Kaffee kein Brühprofil, kommt der
Mahlgrad vom letzten Bezug mit diesem Kaffee. Neue Setups entstehen
nur auf Open Coffee Lab.

Die Bezüge sind dort privat, bis du einen als Brühprofil veröffentlichst. Ohne WLAN warten bis zu 50 Bezüge im
Gerät und werden nachgereicht, auch nach einem Neustart. Das Gerät kennt nur den Schlüssel, nie dein Passwort. Er lässt
sich auf Open Coffee Lab jederzeit ersetzen (*Geräte → Gerät → Neuer Schlüssel*), Einstellungen und Bezüge bleiben dabei am Gerät. Spülen und zu kurze Läufe werden nicht gesendet.

**Ausschalten:** *Verbindung zu Open Coffee Lab* unter *Gerät* oder *Kaffee* (Webseite: *Kaffee*). Das Gerät sendet und holt dann dort
nichts, auch keine freigegebenen Updates. Der Schlüssel bleibt gespeichert. Erkennung, Timer, Waage und der Wechsel der Setups
laufen weiter. Neue Bezüge stehen nur auf der SD-Karte und lassen sich nach dem Einschalten so nachholen:

**Vergangene Bezüge (Tab5):** *Vergangene Bezüge hochladen* sendet alle Bezüge der SD-Karte samt Brühkurve, der
älteste zuerst. Das läuft nebenbei und nach einem Neustart weiter. Mehrfaches Hochladen legt nichts doppelt an. Jeder
bekommt Kaffee, Setup und Mahlgrad, die zu seiner Zeit auf Open Coffee Lab eingestellt waren, das gilt auch für nachgereichte
Bezüge. Was älter ist als die Aufzeichnung dort, bekommt Kaffee und Setup von jetzt und keinen Mahlgrad; beides lässt sich
am Bezug auf Open Coffee Lab ändern. Bezüge ohne Uhrzeit werden übersprungen.

### Bezüge auf der SD-Karte (Tab5)

Steckt eine microSD-Karte (FAT32) im Tab5, wird jeder Bezug gespeichert, sobald das Endgewicht feststeht
(ca. 5 s nach dem Pumpenstopp). Läufe unter der Mindestdauer (z. B. Spülen) zählen nicht.

- `/coffeetimer/kurven/NNNN_JJJJ-MM-TT_hh-mm-ss.csv`: oben die Daten des Bezugs als `#`-Zeilen
  (Bezugszeit, Dosis, Ertrag, Verhältnis, Mahldauer, Setup, Maschine, Kesseltemperatur), darunter die Brühkurve
  `zeit_s,gewicht_g,durchfluss_g_s` (mit Waage)
- `/coffeetimer/bezuege.csv`: eine Zeile je Bezug, z. B. zum Auswerten in einer Tabellenkalkulation.
  Die gemessene Mahldauer steht hinten. Eine ältere Datei bekommt die Spalte beim nächsten Bezug, ihre
  Kessel-Spalten heißen dann `kessel_c` und `kessel_soll_c`

Die Karte darf im Betrieb gesteckt, gezogen und gewechselt werden, das Tab5 erkennt es nach etwa zwei Sekunden
(nicht während eines Bezugs). *Menü → Gerät → SD-Karte → PRÜFEN* prüft sofort.

**Ansehen:**

- **Tab5:** Karte *Letzte Bezüge* auf der Hauptseite antippen oder *Menü → Gerät → SD-Karte → BEZÜGE*. Die Liste
  (neueste zuerst) zeigt Datum, Setup, Dosis → Ertrag mit Verhältnis und Bezugszeit; beim Verschieben werden
  ältere Einträge nachgeladen. Ein Bezug zeigt Bezugszeit, Dosis, Ertrag, Verhältnis, Kesseltemperatur, Setup,
  Maschine und die Brühkurve; **« NEUER** / **ÄLTER »** blättert.
- **Gelungenen Bezug ins Brühprofil (Tab5, mit Open Coffee Lab):** Bezug öffnen, *INS PROFIL* zweimal tippen. Kurve, Dosis,
  Ertrag, Zeit, Mahlgrad und eingestellte Mahldauer ersetzen die im eigenen Brühprofil, mit dem er gebrüht wurde. Titel,
  Notizen, Temperatur und Ausrüstung bleiben. Der Bezug muss eine Brühkurve haben, schon auf Open Coffee Lab sein und dort noch zu
  Kaffee und Setup des Profils passen. Auf Open Coffee Lab geht dasselbe im Tagebuch.
- **Webseite:** Bereich *Letzte Bezüge*. Mit Karte kommt die Liste von dort, sonst zeigt er die Bezüge seit dem
  Start. Klick zeigt Angaben und Brühkurve,
  *Kurve als CSV* bzw. *Alle als CSV* lädt die Dateien herunter.
- **Löschen:** Einen Fehlbezug öffnen, dann *LÖSCHEN* (Tab5, zweimal tippen) bzw. *Bezug löschen* (Webseite).
  Das entfernt seine Zeile aus `bezuege.csv` und die Kurvendatei. Ein schon gesendeter Bezug bleibt auf
  opencoffeelab.com und wird dort im Tagebuch gelöscht. Während eines Bezugs geht es nicht.
- **API:** `POST /api/sd/delete` mit `{"file": "kurven/….csv"}` löscht einen Bezug, `GET /api/sd/shots?first=0&count=30` (Liste als JSON), `GET /api/sd/file?name=bezuege.csv` bzw.
  `?name=kurven/….csv` (`&dl=1` zum Herunterladen). Andere Pfade werden abgelehnt.

## Einlernen (Teach)

Jede Aufnahme beginnt mit **3 s Ruhe** – dabei wird der Hintergrund gemessen. Jedes Geräusch speichert seinen
eigenen Hintergrund, Pegel und die Mikrofon-Verstärkung; spätere Aufnahmen anderer Geräusche ändern daran nichts.
Die Klangbilder der Aufnahme (bis zu 200) und ihrer Ruhe-Phase bekommt die KI als Trainingsdaten.

| Modus | Ablauf | Ergebnis |
|---|---|---|
| **Pumpe** | Ruhe → Bezug starten → endet automatisch, wenn die Pumpe 4 s still ist (oder **FERTIG**) | **Ersetzen** oder **Ergänzen** |
| **Mühle** | Ruhe → mahlen lassen → ausschalten | **Neue Mühle** oder **Ergänzen** der Mühle, die die KI darin hört |
| **Störgeräusch** | Ruhe → Gerät einschalten → ausschalten | **Speichern** oder **Ergänzen**; wird künftig ignoriert |

Die Auswertung bewertet jede Aufnahme (0–100 Punkte, OK / Warnung / Fehler) mit Begründung und Tipps – etwa
bei Übersteuerung, zu leiser Pumpe oder unruhigem Hintergrund. Sie zeigt außerdem, was die bisherige KI in der
Aufnahme hört (z. B. „erkennt 64 % als Pumpe“ – dann lohnt „Ergänzen“). Eine Pause in der Aufnahme
(Pre-Infusion) verlängert die Ausschaltverzögerung – das wird gemeldet.

So lernt die KI am besten – **je Geräusch 4–5 Aufnahmen**; sie behält je Pumpe, Mühle und Störgeräusch die
letzten 5 (Ruhe: 10), erst die sechste verdrängt die älteste:

| Geräusch | 1. Aufnahme | 2.–5. Aufnahme |
|---|---|---|
| Pumpe | **Ersetzen** (verwirft alte Pumpen-Aufnahmen) | **Ergänzen** – z. B. normaler Bezug, Leerbezug, Rückspülen |
| Mühle | **Mühle speichern** | **Ergänzen** – z. B. anderer Mahlgrad, leer gelaufen |
| Störgeräusch | **Speichern** | **Ergänzen** |

Die KI lernt nur aus diesen Teach-Aufnahmen, nicht aus dem laufenden Betrieb – so kann sie keine eigenen
Fehlentscheidungen „mitlernen“.

## Erkennung

Einstellbar unter *EINST. → Erkennung* (CoreS3), *Menü → Teach-in → Teach-Parameter* (Tab5) bzw. auf der Webseite:

| Modus | Funktionsweise |
|---|---|
| **Mikrofon** | Pegel, Gleichmäßigkeit und KI |
| **Vibration** | Beschleunigungssensor, 400 Messungen/s; CoreS3 muss fest auf der Maschine stehen |
| **Mikrofon + Vibration** | Start nur, wenn beides passt; läuft die Pumpe, genügt eines (unter Druck wird sie oft leiser) – am zuverlässigsten |

**Mikrofon:** Alle 32 ms wird ein 64-ms-Fenster per FFT ausgewertet (40 Frequenzbänder, 80 Hz–7 kHz):

- **Pegel** – mindestens zwischen Hintergrund und leisem Teil der Pumpe (Pegel-Schwelle, *EMPF − / +*).
- **Gleichmäßigkeit** – Niesen, Sprechen und Klappern schwanken stärker als eine Pumpe (Grenze aus dem Teach).
- **KI-Erkennung** – ein kleiner Klassifikator (lineare Diskriminanzanalyse), der direkt auf dem Gerät trainiert
  wird. Er lernt aus allen Teach-Aufnahmen eines Setups gemeinsam, *worin* sich Pumpe, Mühlen, Störgeräusche und
  Ruhe in der Klangfarbe unterscheiden, und entscheidet damit, was gerade zu hören ist (Start ab 60 %
  Wahrscheinlichkeit, halten ab 45 %). Hört sie eine **Mühle** oder ein **Störgeräusch**, wird es ignoriert.
  Trainiert wird automatisch nach jedem Teach; die Webseite zeigt Trainingsstand, Trefferquote und live die
  erkannte Klasse. Die Trefferquote gilt für Aufnahmen, die die KI nicht kennt (jede wird einmal weggelassen und
  mit dem Rest beurteilt), und erscheint ab zwei Aufnahmen der Pumpe oder einer Mühle.
- **Unbekannte Geräusche** – weicht ein Klang im Mittel mehr als 7 dB von den Aufnahmen der Mühle ab (bei stark
  schwankenden Aufnahmen bis 10 dB), gilt er als unbekannt und nicht als Mühle.
- Ist die Pumpe noch nicht eingelernt, genügt ein lautes, gleichmäßiges Geräusch – außer die KI erkennt darin eine
  gelernte Mühle bzw. ein Störgeräusch.
- **Mühle** – gilt als laufend, wenn die KI sie erkennt (ab 60 %, halten ab 45 %), sie mindestens halb so laut wie
  in ihrer Aufnahme ist und das 1 s anhält (Lücken bis 0,3 s); nie während die Pumpe läuft. Ein eingelerntes
  Störgeräusch zählt weder als Pumpe noch als Mühle: Wird etwas fälschlich als Mühle erkannt, dieses Geräusch als
  **Störgeräusch** einlernen. Klingt der Pumpenstart wie die Mühle, die Pumpe mit dem Bezugsanfang neu einlernen.

**Vibration:** Gemessen wird die Vibrationsstärke über einem automatisch nachgeführten Ruhepegel. Kurze Stöße
(Tasse abstellen) zählen nicht. Die Schwelle lässt sich auf der Webseite anhand eines Live-Balkens einstellen.
Hinweis: Bei Zweikreisern vibriert auch die Nachfüllpumpe – dann besser *Mikrofon + Vibration*.

Der Timer-Start wird auf den Beginn des Geräuschs zurückdatiert. Als Sicherung stoppt der Timer nach 60 s
(Standardprofil) bzw. 120 s (eingelernt).

## Waage

Einschalten auf der Webseite (*Waage*) oder am Display (*EINST. → Waage +*). Die Waage wird über Bluetooth
automatisch gefunden und bei Abbruch neu verbunden. Ausgeschaltet wird Bluetooth gar nicht gestartet.

- **Auto-Tara:** beim Pumpenstart wird tariert. Ignoriert die Waage den Befehl, wird er höchstens in den ersten
  2 s wiederholt – danach läuft schon Kaffee, und eine späte Tara würde ihn aus dem Ertrag nehmen.
- **Waagen-Timer:** startet/stoppt mit der Pumpe; beim Mahlen wird er auf 0 gesetzt.
- **Mühlen-Tara:**
  1. Leeren Siebträger auflegen → *Jetzt wiegen* (Webseite) bzw. *EINST. → Siebträger → WIEGEN*.
  2. *Mühlen-Tara* einschalten.
  3. Mahlen – beim Start der Mühle wird tariert:
     - **Leerer Siebträger liegt auf der Waage:** Tara auf 0, der Kaffee fällt direkt auf die Waage.
     - **Waage leer** (Siebträger in der Mühle): Tara auf −Siebträgergewicht; gefüllten Siebträger auflegen → der
       gemahlene Kaffee steht groß im Display.

     Nachmahlen tariert nicht erneut – solange die Waage plausibel Kaffeemehl zeigt (0–40 g). Zeigt sie etwas
     anderes (z. B. den Siebträger, −Siebträger, nach Reset oder Tara an der Waage), wird beim Mühlenstart
     wieder ganz normal tariert. Ausnahme: Wurde in den letzten 15 min mit aufgelegtem Siebträger tariert, zeigt
     die Waage ohne ihn schon −Siebträger. Diese Tara bleibt, denn sie enthält das eben gewogene statt des
     gespeicherten Gewichts. Schwingt die Waage noch, weil der Siebträger gerade erst abgenommen wurde, wird
     bis zu 3 s auf Ruhe gewartet. Startet die Mühle innerhalb von 10 s nach ihrem Stopp erneut, gilt das als
     derselbe Mahlvorgang (keine neue Tara). Während eines Bezugs wird nie wegen der Mühle tariert.
     Als Dosis gilt der letzte ruhige Wert zwischen 3 und 40 g, frühestens 2 s nach der Tara; sie gehört zum
     nächsten Bezug, wenn der innerhalb von 15 min folgt. Wird die Mühle weniger als 5 s vor einem Bezugsstart
     erkannt, war das der Pumpenstart (klingt kurz wie die Mühle) – die Dosis von vorher bleibt dem Bezug.
     Bis die Waage eine Dosier-Tara ausgeführt hat, steht groß „tariere …“ statt des Gewichts.
- **Dosis nachträglich wiegen:** War die Waage beim Mahlen aus, einfach einschalten und den vollen Siebträger auflegen.
  Lag er beim Einschalten schon darauf, zählt das Gewicht beim Abnehmen; die Waage muss danach kurz ruhig und leer stehen.
  Dosis = Gewicht minus gespeicherter Siebträger, gültig von 5,5 bis 40 g. Hat das Gerät in den letzten 15 min davor die Mühle gehört,
  übernimmt es sie von selbst, sonst bietet der Tab5 sie auf der Karte *Waage* als Taste an. Eine beim Mahlen gewogene Dosis bleibt.
- **Siebträger je Brühprofil:** Einer-, Zweiersieb und bodenloser Siebträger wiegen verschieden. Das Gewicht steht deshalb im eigenen
  Brühprofil auf opencoffeelab.com (*Siebträger leer, mit Sieb*) und gilt am Gerät, sobald das Profil gewählt ist. Wiegen oder Verstellen am
  Gerät ändert es auch dort. Ohne Verbindung wird es nachgereicht. Nennt das Profil keins, gilt das am Gerät gespeicherte, bis man wiegt.
- **Mahldauer messen** (auch ohne Waage, mit eingelernter Mühle): Das Gerät stoppt, wie lange die Mühle zu hören ist,
  ab etwa 1 s Laufzeit. Die Zeit läuft in der Statuszeile mit und gehört wie die Dosis zum nächsten Bezug innerhalb von
  15 min. Sie steht dann bei den Bezügen, auf der SD-Karte und auf opencoffeelab.com. Nachmahlen wird addiert:
  immer bis 60 s nach dem letzten Lauf (auch wenn dabei neu tariert wird), mit Mühlen-Tara auch später, solange die
  Waage Kaffeemehl zeigt. Zwei Portionen innerhalb von 60 s ohne Bezug dazwischen werden deshalb zusammengezählt;
  *SIEBTRÄGER TARIEREN* dazwischen beginnt neu. *RESET* (*ALLES AUF 0*) verwirft Mahldauer und Dosis, z. B. wenn die Bohnen
  ausgegangen sind; läuft die Mühle dabei noch, zählt auch dieser Lauf nicht. Mahlen während eines laufenden Bezugs wird nicht gemessen.
  Die Zeit kommt vom Geräusch und kann von der Anzeige der Mühle leicht abweichen.
- **Siebträger erkennen:** Der leere Siebträger gilt als aufgelegt, wenn die Waage sein gespeichertes Gewicht
  ±5 g zeigt – oder wenn das Gewicht beim Auflegen um so viel springt. Das klappt auch, wenn die Waage beim
  letzten Bezug mit der Tasse tariert wurde und ohne Tasse im Minus steht. Dafür zuerst die Tasse abnehmen, dann
  den Siebträger auflegen.
- **SIEBTRÄGER TARIEREN (Tab5):** Die Taste erscheint auf der Hauptseite, solange der leere Siebträger erkannt
  ist – auch im Dosier-Modus, wenn statt Kaffeemehl der Siebträger angezeigt wird. Sie tariert auf 0. Weicht
  das gemessene Gewicht höchstens 1,5 g vom gespeicherten ab, wird es dabei übernommen (größere Abweichungen,
  z. B. Kaffeereste im Sieb, ändern den gespeicherten Wert nicht). Schwankt das Gewicht (Finger auf der Waage),
  wird bis zu 3 s auf Ruhe gewartet; wird es nicht ruhig oder der Siebträger vorher abgenommen, wird nicht
  tariert. Startet die Mühle in dieser Zeit und liegt er noch auf der Waage,
  wird sofort mit Siebträger auf 0 tariert. Der folgende Mühlenstart tariert nicht noch einmal. Ohne
  Tastendruck übernimmt das die Mühlen-Tara.
- **Tara-Prüfung:** Nach jeder Tara wird geprüft (sobald das Gewicht ruhig ist), ob die Waage sie ausgeführt
  hat, und der Befehl bis zu 5× wiederholt. Hilft das nicht, zieht der Coffee Timer das Gewicht rechnerisch ab
  („Waage hat nicht tariert – Gewicht wird abgezogen“). War die Waage aus und zeigt danach einen anderen
  Nullpunkt, wird die Dosier-Tara beendet. Eine Tara direkt an der Waage bekommt der Coffee Timer nicht sofort
  mit (die Waage meldet sie nicht). Wurde dort mit aufgelegtem Siebträger tariert, steht nach dem Abnehmen kurz
  etwa −2 × Siebträger; sobald das Gewicht ruhig ist, wird der Siebträger nicht mehr doppelt abgezogen
  („Tara an der Waage erkannt“, Anzeige dann −Siebträger). Sonst wird es spätestens beim nächsten Mühlenstart
  wieder richtig. Besser am Coffee Timer tarieren. Der Diagnosebericht zeigt die letzten 8 Taras.
- **Historie:** Endgewicht je Bezug (inkl. 4 s Nachtropfen), Dosis und Verhältnis.

Die Waagen selbst zeigen das Rohgewicht – den Siebträger zieht der Coffee Timer rechnerisch ab, da die Waagen
per Bluetooth nur „auf 0 tarieren“ kennen. Der Diagnosebericht zeigt das erkannte Waagenmodell, die gesendeten
Befehle und das letzte Rohpaket (hilfreich, um weitere Waagen zu unterstützen).

## Kaffeemaschine (La Marzocco)

Die Maschine wird direkt per Bluetooth angesprochen – ohne La-Marzocco-Cloud und ohne WLAN. Waage und Maschine
können gleichzeitig verbunden sein.

1. Auf der Webseite unter *Kaffeemaschine* „Maschine verwenden“ anhaken und *Übernehmen* (oder am Display
   *EINST. → Maschine +*).
2. **Token:** Die Maschine verlangt beim Verbinden einen Token. Er wird nur im Gerät gespeichert und nie über
   die Webseite ausgegeben.
   - **Mit La-Marzocco-Konto (Regelfall):** unter *Kaffeemaschine → La-Marzocco-Konto* E-Mail und Passwort der
     La-Marzocco-App eintragen und *Token aus der Cloud holen*. Lehnt die Maschine die Anmeldung später ab, holt
     sich der Coffee Timer automatisch den aktuellen Token (höchstens alle 15 min, nur mit WLAN). Ablauf wie Home
     Assistant: einmalige Registrierung des Geräts mit eigenem Schlüssel, Anmeldung, Geräteliste → `bleAuthToken`.
     Die Verbindung geht nur an `lion.lamarzocco.io` mit geprüftem Zertifikat. Werden E-Mail/Passwort abgelehnt,
     wird erst nach einer Änderung wieder versucht. Verlangt die Cloud eine neue Datenschutzerklärung, diese einmal
     in der App bestätigen.
     **Wichtig:** Es funktioniert nur ein Konto mit E-Mail und Passwort. Die Anmeldung über Google oder Apple
     geht nicht, denn dabei gibt es kein Passwort. Lehnt die Cloud die Anmeldung ab („E-Mail oder Passwort
     falsch“), in der La-Marzocco-App über *Passwort vergessen* ein Passwort setzen, sich in der App direkt mit
     E-Mail und Passwort anmelden und dieselben Daten im Coffee Timer eintragen.
   - **Ohne Konto:** Maschine in den Pairing-Modus bringen (Micra / Mini: aus, Brühhebel nach links, einschalten,
     5 s warten, Hebel zurück nach rechts), dann am Display *EINST. → Token → HOLEN*. Bei Maschinen, die schon mit
     einem Konto verbunden waren, liefert die Maschine hier keinen Token.
   - Lehnt die Maschine die Anmeldung ab, obwohl der Token stimmt (z. B. kurz nach dem Einschalten), versucht der
     Coffee Timer es nach 3 Fehlversuchen alle 2 min erneut. Der Diagnosebericht zeigt unter „Letzte Anmeldung“
     die Antwort der Maschine.
3. Danach verbindet sich der Coffee Timer automatisch und bei Abbruch neu. Stehen mehrere Maschinen in
   Reichweite: *Maschinen suchen* → *Koppeln*.
4. **Neu einrichten:** *Maschine vergessen* (Webseite, *EINST.* bzw. Tab5 *Menü → Maschine*) löscht nach einer Rückfrage
   Kopplung, Token und La-Marzocco-Konto samt Passwort und schaltet die Anbindung aus. Danach wieder bei 1. beginnen.

| Funktion | Webseite | Display |
|---|---|---|
| Betriebsart, Kaffee-/Dampfkessel (Ist und Soll), Wassertank | Karte *Kaffeemaschine*, Kurzzeile unter dem Timer | Hauptbildschirm (statt der Messbalken) |
| Ein / Standby, Dampfkessel an/aus | Schaltflächen | *EINST. → Maschine an / Dampfkessel* |
| Kaffee-Temperatur (80–100 °C) | 0,1-°C-genau | in 0,5-°C-Schritten |
| Dampfstufe 1–3 (126 / 128 / 131 °C, Micra / Mini R) | Auswahl | *EINST. → Dampfstufe* |
| Smart-Standby (Minuten, ab letztem Bezug oder Einschalten) | ja | *EINST. → Standby nach* bzw. Tab5 *Menü → Maschine* |
| Rückspülen (Reinigungsprogramm, nur über die Cloud mit La-Marzocco-Konto) | Schaltfläche | *EINST. → Rückspülen* bzw. Tab5 *Menü → Maschine* |

Auf der Tab5-Hauptseite schaltet ein Schalter in der Maschinen-Karte zwischen **Ein** und **Standby**. Nach
jedem Befehl fragt der Coffee Timer die Maschine 10 s lang jede Sekunde ab (sonst alle 10 s), damit der neue
Zustand schnell angezeigt wird. Ein Bezug lässt sich über Bluetooth und Cloud nicht durch Umschalten der
Betriebsart abbrechen – die Micra ignoriert das während des Bezugs.

**Bezugszeit von der Maschine** (Standard: an): Solange die Maschine verbunden ist, startet und stoppt der Timer
mit ihren Bezugsmeldungen statt über Mikrofon/Vibration – unabhängig von Raumgeräuschen. Spülen und Rückspülen
landen nicht in der Historie. Auto-Tara, Waagen-Timer, Endgewicht und Dosis funktionieren wie gewohnt. Die
Mühlen-Erkennung bleibt beim Mikrofon. Ist die Maschine nicht verbunden, gilt automatisch wieder die normale
Erkennung.

Das Protokoll stammt aus dem Open-Source-Projekt [pylamarzocco](https://github.com/zweckj/pylamarzocco) (auch
von Home Assistant genutzt). Der Diagnosebericht zeigt Zustand, Anzahl der Meldungen, die letzte Rohmeldung
und die Antwort auf den letzten Befehl.

## Setups

- **5 Setups** merkt sich das Gerät – jedes speichert Pumpe, Mühlen, Störgeräusche, Einstellungen und KI-Trainingsdaten.
- Wechseln, umbenennen, löschen, **exportieren** (Sicherung als Datei) und **importieren** auf der Webseite;
  wechseln auch am Display (CoreS3: *EINST. → Setup*, Tab5: *KAFFEE → Setup → WECHSELN*).
- Gespeichert wird je Setup in **getrennten Dateien** (Pumpe + Einstellungen, Mühlen, Störgeräusche,
  KI-Trainingsdaten). Jede Änderung schreibt nur ihre eigenen Dateien – ein Pumpen-Teach kann z. B. die Mühlen
  nicht verändern.
- Der **Export** enthält die drei Teile und die KI-Trainingsdaten einzeln; beim **Import** wird per Häkchen
  gewählt, welche Teile ersetzt werden (z. B. nur die Mühlen aus einem anderen Setup) und ob deren
  KI-Trainingsdaten mitkommen.
- Aufnahmen und Exporte von Firmware vor 2.0 (mit Klangmustern) werden nicht gelesen.

## Firmware-Update über WLAN

### Online-Update

Das Gerät fragt einmal am Tag bei GitHub nach, ob es eine neuere Version gibt. **Installiert wird nur, was du freigibst:**

- **Am Display:** *EINST. → Firmware* (Tab5: Reiter *Gerät*), **PRÜFEN** fragt sofort nach, **UPDATE** installiert.
- **Auf der Webseite des Geräts:** Karte *Firmware-Update*.
- **Auf opencoffeelab.com:** *Geräte →* dein Gerät. Ist das Display hell, beginnt das Update nach ein bis zwei
  Minuten, sonst nach etwa fünf (Tab5: antippen beschleunigt es). Es wartet, bis das Gerät nichts zu tun hat. Die Freigabe
  gilt für einen Versuch.

Während des Ladens zeigt das Display den Fortschritt, danach startet das Gerät neu. Ohne Ladegerät braucht es mindestens
30 % Akku. Setups und Einstellungen bleiben erhalten.

Jede Version ist signiert. Passt die Signatur nicht zum Schlüssel in der laufenden Firmware, installiert das Gerät nichts.
Stürzt eine neue Version in den ersten 30 Sekunden ab, startet wieder die bisherige. Das passiert auch, wenn du das Gerät
in dieser Zeit ausschaltest.

Für die Nachfrage verbindet sich das Gerät mit GitHub, GitHub sieht dabei seine Internet-Adresse. Weitere Daten sendet es nicht.

### Eigene Firmware aufspielen

- **Webseite:** bauen, dann unter *Firmware-Update* die Datei `.pio/build/m5stack-cores3/firmware.bin`
  (Tab5: `.pio/build/m5stack-tab5/firmware.bin`) hochladen.
- **PlatformIO:** `pio run -e m5stack-cores3-ota -t upload` (Tab5: `-e m5stack-tab5-ota`). Funktioniert `coffeetimer.local` nicht, die IP
  angeben: `--upload-port 192.168.x.y` (oder `upload_port` in `platformio.ini` anpassen).
- Das Update landet im zweiten App-Slot und wird erst nach erfolgreicher Prüfung aktiv. Setups und
  Einstellungen bleiben erhalten.

### Neue Version veröffentlichen

1. Einmalig `tools/release.py --init-key`: legt das Schlüsselpaar an. Der private Schlüssel liegt in
   `~/.config/coffeetimer/firmware-key.pem`, **nie im Repo**. Unbedingt sichern: Ohne ihn nehmen die Geräte keine
   Online-Updates mehr an und brauchen einmal USB.
2. `COFFEE_VERSION` in `src/config.h` erhöhen, committen, pushen.
3. `tools/release.py --de "Neuerungen" --en "What's new"` baut und signiert beide Firmwares nach `dist/`. Mit `--publish`
   entsteht daraus das GitHub-Release (braucht `gh`).

## Fehlersuche

- **Diagnose** auf der Webseite: kopierbarer Bericht mit Erkennung, Schwellen, Waage, Vibration, Mühlen,
  freiem Speicher und den Messwerten der letzten 10 Erkennungen.
- Serieller Monitor (115200 Baud): Teach-Kennwerte, jede Erkennung, Waagenbefehle.
- Übersteuert das Mikrofon, erscheint eine Warnung – dann die Verstärkung (Webseite *Mikrofon*) verringern.
  Ohne Aufnahme steht sie auf 1. Eingelernte Geräusche rechnen eine geänderte Verstärkung automatisch um.

## Projektstruktur

| Datei | Aufgabe |
|---|---|
| `src/main.cpp` | Einstiegspunkt, Modulübersicht |
| `src/config.h` | feste Parameter (Audio, Teach-Grenzwerte, Netzwerk, Anzeige) |
| `src/audio_features.*` | FFT, Pegel, Bandspektrum |
| `src/pump_detector.*` | Pegel, Gleichmäßigkeit und KI-Entscheidung; Mühlen-Erkennung; Entprellung |
| `src/teach_mode.*` | Teach-Ablauf und Qualitätsbewertung |
| `src/classifier.*` | KI-Erkennung: auf dem Gerät trainierter Klassifikator (LDA) |
| `src/vibration.*` | Vibrationserkennung (Beschleunigungssensor) |
| `src/shot_timer.*` | Timer und Historie |
| `src/grind_trace.h` | Mahldauer aus dem Pegelverlauf |
| `src/grind_timer.h` | gemessene Mahldauer für den nächsten Bezug |
| `src/late_dose.h` | Dosis aus dem vollen Siebträger, wenn die Waage beim Mahlen aus war (ohne Hardware, Test in `test/late_dose.cpp`) |
| `src/portafilter_sync.h` | Siebträgergewicht zwischen Gerät und Brühprofil abgleichen (ohne Hardware, Test in `test/portafilter_sync.cpp`) |
| `src/settings_sync.h` | Einstellungen von Waage, Maschine und Gerät sichern und zurückholen (ohne Hardware, Test in `test/settings_sync.cpp`) |
| `src/filter_guide.h` | Ablauf beim geführten Brühen (ohne Hardware, Test in `test/filter_guide.cpp`) |
| `src/app.*` | Audio-Task, zentrale Logik, Mühlen-Tara, Mutex |
| `src/scale.*` | Bluetooth-Waagen (Protokolle, Verbindung, Tara) |
| `src/machine.*` | La-Marzocco-Maschine über Bluetooth (Bezugsmeldungen, Status, Steuerung) |
| `src/lm_cloud.*` | Bluetooth-Token aus der La-Marzocco-Cloud (Anmeldung, signierte Anfragen) |
| `src/ble_bus.*` | gemeinsamer Bluetooth-Stack für Waage und Maschine |
| `src/ui.h` | Schnittstelle der Display-Oberfläche |
| `src/ui.cpp` | Display und Touch am CoreS3 (320×240) |
| `src/ui_tab5.cpp` | Display und Touch am Tab5 (1280×720) |
| `src/i18n.*` | Sprachen: Auswahl, Speicherung, `TR("de", "en", "fr", "es", "it")` |
| `src/ui_model.*` | gemeinsame Logik beider Oberflächen: Einstellungsmenü, Energiesparen |
| `src/brewdb.*` | Bezüge zwischenspeichern und an opencoffeelab.com senden |
| `src/shot_recorder.*` | Brühkurve und Angaben des laufenden Bezugs (beide Geräte) |
| `src/shot_log.*` | Bezüge mit Brühkurve auf der microSD-Karte speichern und wieder lesen (Tab5) |
| `src/fonts_tab5.h`, `assets/tab5/` | kantengeglättete Schriften des Tab5 (Inter), erzeugt mit `tools/make_fonts.py` |
| `src/web_server.*`, `src/web_page.h` | Webseite und JSON-API |
| `src/settings.*` | Speicherung (Setups im LittleFS, kleine Werte im NVS), Format-Umrechnung |
| `src/net_manager.*` | WLAN, Access-Point, mDNS, NTP |
| `src/datetime.*` | Uhrzeit und RTC |
| `src/ota.*` | Firmware-Update über WLAN (PlatformIO) |
| `src/flash_setup.h` | WLAN und Geräteschlüssel, die beim Flashen über die Webseite mitkommen (ohne Hardware, Test in `test/flash_setup.cpp`) |
| `src/fw_update.*`, `src/fw_manifest.h` | Online-Update: neue Version von GitHub laden, prüfen, installieren |
| `src/update_key.h` | öffentlicher Schlüssel für Online-Updates |
| `tools/release.py` | Firmware bauen, signieren und veröffentlichen |
| `src/battery.*` | Akkustand |
| `src/battery_gauge.h` | Ladestand des Tab5 aus Spannung und Strom |

## Lizenz

Copyright (C) 2026 uc-david

Dieses Projekt ist freie Software: Du darfst es unter den Bedingungen der
**GNU General Public License, Version 3 oder (nach deiner Wahl) jeder späteren Version** weitergeben und/oder
verändern – siehe [LICENSE](LICENSE).

Das bedeutet kurz:

- Nutzen, verändern und weitergeben ist erlaubt – privat wie gewerblich.
- Wer die Firmware oder eine veränderte Version **weitergibt** (auch vorinstalliert auf einem Gerät), muss den
  vollständigen Quellcode unter derselben Lizenz mitliefern bzw. zugänglich machen.
- Es gibt keine Gewährleistung.

Verwendete Bibliotheken und deren Lizenzen sowie die Quellen der Waagen-Protokolle: siehe
[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
