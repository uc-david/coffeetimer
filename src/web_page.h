// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file web_page.h
 * @brief Eingebettete Single-Page-Webseite (HTML/CSS/JS in einer Datei).
 *
 * Die Seite kommt ohne externe Ressourcen aus, damit sie auch im
 * Access-Point-Modus (ohne Internet) funktioniert. Sie fragt /api/status
 * etwa viermal pro Sekunde ab und spiegelt damit die Anzeige am Gerät.
 */
#pragma once

#include <pgmspace.h>

static const char kWebPage[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="de">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Coffee Timer</title>
<style>
  :root {
    --bg: #1b1411; --card: #2a201b; --line: #3d2f27; --text: #f3ebe4; --muted: #b3a197;
    --accent: #e0a458; --ok: #5fbf77; --warn: #e6b450; --err: #e5605a; --run: #ffb347;
  }
  * { box-sizing: border-box; }
  body { margin: 0; font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
         background: var(--bg); color: var(--text); }
  main { max-width: 640px; margin: 0 auto; padding: 16px; }
  h1 { font-size: 20px; margin: 4px 0 16px; display: flex; justify-content: space-between; align-items: center; }
  h2 { font-size: 15px; margin: 0 0 12px; color: var(--muted); text-transform: uppercase; letter-spacing: .06em; }
  .card { background: var(--card); border: 1px solid var(--line); border-radius: 14px; padding: 16px; margin-bottom: 14px; }
  .status { font-size: 14px; padding: 4px 10px; border-radius: 999px; background: var(--line); }
  .status.on { background: var(--run); color: #2a1a0a; }
  select.lang { width: auto; min-width: 0; margin: 0; border: 0; color: inherit; font: inherit; font-size: 14px; }
  .timer { font-size: 88px; font-weight: 700; text-align: center; font-variant-numeric: tabular-nums;
           line-height: 1; margin: 8px 0 4px; }
  .timer.running { color: var(--run); }
  .timer.dose { color: var(--accent); font-size: 72px; }
  .timer small { font-size: 32px; color: var(--muted); }
  .hint { text-align: center; color: var(--muted); font-size: 14px; min-height: 18px; }
  .meter { margin: 10px 0; }
  .meter label { display: flex; justify-content: space-between; font-size: 13px; color: var(--muted); margin-bottom: 4px; }
  .bar { position: relative; height: 10px; background: var(--line); border-radius: 5px; overflow: hidden; }
  .bar > i { position: absolute; left: 0; top: 0; bottom: 0; background: var(--accent); width: 0; transition: width .2s; }
  .bar > b { position: absolute; top: -2px; bottom: -2px; width: 2px; background: var(--text); }
  .bar.active > i { background: var(--ok); }
  .row { display: flex; gap: 10px; flex-wrap: wrap; }
  button { flex: 1; min-width: 120px; padding: 12px; border: 0; border-radius: 10px; font-size: 15px; font-weight: 600;
           background: var(--line); color: var(--text); cursor: pointer; }
  button.primary { background: var(--accent); color: #2a1a0a; }
  button.danger { background: var(--err); color: #fff; }
  button:disabled { opacity: .4; cursor: default; }
  .progress { height: 8px; background: var(--line); border-radius: 4px; overflow: hidden; margin: 12px 0; }
  .progress > i { display: block; height: 100%; background: var(--accent); width: 0; transition: width .2s; }
  .instr { font-size: 17px; margin: 6px 0; }
  .result { border-radius: 10px; padding: 12px; margin: 12px 0; border: 1px solid var(--line); }
  .result.ok { border-color: var(--ok); } .result.warning { border-color: var(--warn); } .result.error { border-color: var(--err); }
  .result h3 { margin: 0 0 6px; font-size: 18px; }
  .result.ok h3 { color: var(--ok); } .result.warning h3 { color: var(--warn); } .result.error h3 { color: var(--err); }
  .result ul { margin: 6px 0 0; padding-left: 20px; } .result li { margin: 4px 0; }
  .kv { display: grid; grid-template-columns: repeat(auto-fit, minmax(130px, 1fr)); gap: 6px; font-size: 13px; color: var(--muted); }
  .kv span b { color: var(--text); font-weight: 600; }
  table { width: 100%; border-collapse: collapse; font-size: 15px; }
  td { padding: 6px 4px; border-bottom: 1px solid var(--line); } td:last-child { text-align: right; font-variant-numeric: tabular-nums; }
  .field { margin: 12px 0; }
  .field label { display: flex; justify-content: space-between; font-size: 14px; margin-bottom: 4px; }
  .field small { color: var(--muted); display: block; margin-top: 2px; font-size: 12px; }
  input[type=range] { width: 100%; accent-color: var(--accent); }
  input[type=text], input[type=password], input[type=email] { width: 100%; box-sizing: border-box; padding: 10px; border-radius: 8px; border: 1px solid var(--line);
           background: var(--bg); color: var(--text); font-size: 15px; margin-bottom: 8px; }
  details summary { cursor: pointer; color: var(--muted); }
  .hidden, .off { display: none !important; }
  nav { position: sticky; top: 0; z-index: 5; display: flex; gap: 6px; overflow-x: auto; background: var(--bg); padding: 8px 0; margin-bottom: 8px; }
  nav button { flex: 1 0 auto; min-width: 0; padding: 10px 12px; font-size: 14px; background: var(--card); color: var(--muted); }
  nav button.sel { background: var(--accent); color: #2a1a0a; }
  .pick td:last-child { white-space: nowrap; color: var(--muted); font-size: 13px; }
  .pick small, .now small { display: block; color: var(--muted); font-size: 12px; }
  .now td:first-child { color: var(--muted); font-size: 13px; width: 90px; } .now td:last-child { width: 1%; } .now td:nth-child(2) { text-align: left; }
  .now th { text-align: left; color: var(--muted); font-size: 13px; padding: 14px 0 4px; }
  .now button, .pick button { min-width: 0; padding: 8px 12px; font-size: 13px; }
  .setupline { display: grid; gap: 3px; font-size: 14px; color: var(--muted); } .setupline b { color: var(--text); font-size: 17px; } .setupline i { color: var(--accent); font-style: normal; }
  .back { float: right; flex: none; min-width: 0; padding: 6px 12px; font-size: 13px; }
  .toast { position: fixed; left: 50%; bottom: 20px; transform: translateX(-50%); background: var(--text); color: var(--bg);
           padding: 10px 16px; border-radius: 10px; opacity: 0; transition: opacity .3s; pointer-events: none; }
  .toast.show { opacity: 1; }
  .offline { color: var(--err); font-size: 13px; text-align: center; }
  .setup { border: 1px solid var(--line); border-radius: 12px; border-collapse: separate; border-spacing: 0; padding: 4px 10px; margin-bottom: 12px; }
  .setup.on { border: 2px solid var(--accent); } .setup.on b { color: var(--accent); } .setup b { font-size: 17px; } .setup tr:last-child td { border-bottom: 0; }
  tr.click { cursor: pointer; } tr.sel td { color: var(--accent) !important; }
  svg.curve { width: 100%; height: auto; display: block; margin: 8px 0; }
  svg.curve text { font-size: 11px; fill: var(--muted); }
  .guided .meter, .guided .esp { display: none !important; }
  .guide { background: var(--line); border-radius: 10px; padding: 12px; margin: 10px 0; text-align: center; font-size: 20px; font-weight: 700; }
  .guide.act { background: var(--run); color: #2a1a0a; }
  .nums { display: flex; justify-content: space-around; font-size: 64px; font-weight: 700; line-height: 1.1; font-variant-numeric: tabular-nums; } .nums small { font-size: 24px; color: var(--muted); }
  .recipe { display: grid; grid-template-columns: repeat(auto-fit, minmax(130px, 1fr)); gap: 10px; } .recipe label { font-size: 13px; color: var(--muted); }
  .recipe input { width: 100%; padding: 8px; border-radius: 8px; border: 1px solid var(--line); background: var(--bg); color: var(--text); font-size: 15px; }
  .now select { background: var(--bg); color: var(--text); border: 1px solid var(--line); border-radius: 6px; padding: 8px; font-size: 14px; }
  .sdDetail { border: 1px solid var(--line); border-radius: 10px; padding: 12px; margin: 10px 0; }
</style>
</head>
<body>
<main>
  <h1>☕ Coffee Timer <span><span id="status" class="status">–</span> <span id="battery" class="status">–</span>
    <select id="langSel" class="status lang" onchange="changeLang(this.value)" aria-label="Sprache">
      <option value="de">DE</option><option value="en">EN</option><option value="fr">FR</option>
      <option value="es">ES</option><option value="it">IT</option></select></span></h1>

  <div id="offline" class="offline hidden">Keine Verbindung zum Gerät …</div>
  <nav id="nav">
    <button data-go="shot">Bezug</button><button data-go="brew">Kaffee</button><button data-go="detect">Teach-in</button>
    <button data-go="scale">Waage</button><button data-go="machine">Maschine</button><button data-go="device">Gerät</button>
  </nav>

  <!-- Timer ------------------------------------------------------------- -->
  <section class="card" id="timerCard" data-tab="shot">
    <div id="profileLine" class="setupline"></div>
    <div id="guideBox" class="hidden">
      <div id="guideText" class="guide"></div>
      <div id="guideNums" class="nums"></div>
      <div class="bar" id="guideBar" style="margin:10px 0"></div>
      <div id="guidePace" class="hint" style="font-size:18px;font-weight:700"></div>
      <div id="guideInfo" class="hint" style="margin-bottom:10px"></div>
      <div class="row"><button id="guideBtn" class="primary" onclick="guidePress()"></button></div>
    </div>
    <div id="timer" class="timer esp" onclick="toggleBigView()" title="Antippen: Timer / Gewicht">0.0<small>s</small></div>
    <div id="weightLine" class="esp hidden" style="text-align:center;font-size:28px;font-weight:700;font-variant-numeric:tabular-nums">
      <span id="weight">–</span> <small id="flow" style="font-size:16px;color:var(--muted)"></small>
      <button style="min-width:0;padding:4px 10px;margin-left:8px;font-size:13px" onclick="post('/api/scale/tare')">Tara</button>
      <button style="min-width:0;padding:4px 10px;font-size:13px" onclick="post('/api/scale/timer-reset')" title="Timer an der Waage auf 0">Waagen-Zeit 0</button>
    </div>
    <div id="hint" class="hint"></div>
    <div id="machineLine" class="hint esp hidden" style="margin-top:4px"></div>
    <div class="meter">
      <label><span>Pegel</span><span id="lvlTxt"></span></label>
      <div class="bar" id="lvlBar"><i></i><b></b></div>
    </div>
    <div class="meter">
      <label><span>Gleichmäßigkeit (Schwankung)</span><span id="stdTxt"></span></label>
      <div class="bar" id="stdBar"><i></i><b></b></div>
    </div>
    <div class="meter" id="clsMeter">
      <label><span>KI: klingt nach Pumpe</span><span id="clsTxt"></span></label>
      <div class="bar" id="clsBar"><i></i><b></b></div>
    </div>
    <div class="row" style="margin-top:14px">
      <button class="primary" onclick="location.hash = 'setups'">Setup</button>
      <button onclick="resetTimer()" title="Timer, Gewicht und Timer der Waage auf 0">Reset</button>
    </div>
  </section>

  <!-- Teach-Modus --------------------------------------------------------- -->
  <section class="card hidden" id="teachCard">
    <h2 id="teachTitle">Teach-Modus</h2>
    <div id="teachInstr" class="instr"></div>
    <div class="progress"><i id="teachProg"></i></div>
    <div class="meter">
      <label><span>Mikrofonpegel</span><span id="teachLvlTxt"></span></label>
      <div class="bar" id="teachLvl"><i></i><b></b></div>
    </div>
    <div id="teachResult"></div>
    <p class="hint" id="teachHint" style="text-align:left"></p>
    <div class="row">
      <button class="primary hidden" id="finishBtn" onclick="post('/api/teach/finish')">Fertig</button>
      <button class="primary hidden" id="saveBtn" onclick="saveTeach('replace')">Aufnahme speichern</button>
      <button class="primary hidden" id="addBtn" onclick="saveTeach('add')">Aufnahme ergänzen</button>
      <button class="hidden" id="retryBtn" onclick="startTeach(teachMode)">Wiederholen</button>
      <button class="danger" id="cancelBtn" onclick="post('/api/teach/cancel')">Abbrechen</button>
    </div>
  </section>

  <!-- Letzte Bezüge ohne SD-Karte ------------------------------------------ -->
  <section class="card" id="historyCard" data-tab="shot">
    <h2>Letzte Bezüge</h2>
    <table id="history"></table>
    <div class="row" style="margin-top:10px"><button onclick="post('/api/history/clear')">Historie löschen</button></div>
  </section>

  <!-- Letzte Bezüge von der SD-Karte (Tab5), ersetzt die Liste darüber -->
  <section class="card hidden" id="sdCard" data-tab="shot">
    <h2>Letzte Bezüge</h2>
    <small style="color:var(--muted)" id="sdInfo"></small>
    <div id="sdDetail" class="sdDetail hidden"></div>
    <table id="sdTable" style="margin-top:8px"></table>
    <div class="row" style="margin-top:10px">
      <button id="sdMore" class="hidden" onclick="loadSd(true)">Mehr laden</button>
      <button onclick="location.href='/api/sd/file?name=bezuege.csv&amp;dl=1'">Alle als CSV</button>
    </div>
  </section>

  <!-- Kaffee: Setup, Kaffee, Brühprofil (brewdb) ----------------------------------------------- -->
  <section class="card" id="bdSetup" data-tab="brew">
    <h2>Kaffee</h2>
    <table class="now"><tbody>
      <tr><th colspan="3">Ausrüstung</th></tr>
      <tr><td>Setup</td><td id="bdRig"></td><td><button onclick="location.hash = 'setups'">Wechseln</button></td></tr>
      <tr><td>Zubereitung</td><td colspan="2"><select id="kindSel" aria-label="Zubereitung" onchange="brewSetup({ kind: this.value })">
        <option value="espresso">Espresso</option><option value="filter">Filterkaffee</option><option value="aeropress">AeroPress</option></select><small id="kindInfo"></small></td></tr>
      <tr id="soundRow" class="hidden"><td>Signaltöne</td><td colspan="2"><select id="soundSel" aria-label="Signaltöne" onchange="brewSetup({ sound: Number(this.value) })">
        <option value="0">aus</option><option value="1">leise</option><option value="2">laut</option></select><small>Ziel erreicht, Zeit um, fertig</small></td></tr>
    </tbody><tbody id="bdRows" class="hidden">
      <tr><th colspan="3">Kaffee</th></tr>
      <tr><td>Kaffee</td><td id="bdCoffee"></td><td><button onclick="pickBrewdb('coffee')">Wechseln</button></td></tr>
      <tr><td>Brühprofil</td><td id="bdRecipe"></td><td><button onclick="pickBrewdb('recipe')">Wählen</button></td></tr>
      <tr><th colspan="3">Werte zum Brühen</th></tr>
      <tr><td>Mahlgrad</td><td id="bdGrind"></td><td><button id="bdGrindSave" class="hidden" style="margin-bottom:6px" onclick="bdPost({ saveGrind: true })">Ins Profil</button><button onclick="grindBrewdb()">Ändern</button></td></tr>
      <tr><td>Mahldauer</td><td id="bdGrindTime"></td><td><button id="bdGrindTimeSave" class="hidden" style="margin-bottom:6px" onclick="bdPost({ saveGrind: true })">Ins Profil</button><button id="bdMeasured" class="hidden" style="margin-bottom:6px" onclick="bdPost({ grindTime: bdNow.measuredGrind })">Messwert</button><button onclick="grindTimeBrewdb()">Ändern</button></td></tr>
      <tr id="bdRowTarget"><td>Ziel</td><td id="bdGoal" colspan="2"></td></tr>
    </tbody></table>
    <form id="recipeBox" class="sdDetail hidden" onsubmit="saveRecipe(); return false"></form>
    <div id="bdPick" class="sdDetail hidden">
      <form id="bdSearchForm" class="row" onsubmit="searchBrewdb(); return false">
        <input type="text" id="bdSearch" placeholder="Name oder Rösterei" autocomplete="off" style="flex:3;margin:0">
        <button class="primary">Suchen</button></form>
      <table id="bdList" class="pick"></table>
      <div class="row" style="margin-top:8px"><button onclick="closeBrewdbPick()">Schließen</button></div>
    </div>
    <small id="bdHint" class="hidden" style="color:var(--muted)">Das Brühprofil bringt Mahlgrad, Mahldauer und Ziel mit. Gilt für alle neuen Bezüge. Jedes Setup merkt sich seinen eigenen Kaffee.</small>
  </section>

  <!-- Setups ------------------------------------------------------------- -->
  <section class="card" data-tab="setups">
    <button class="back" onclick="location.hash = setupsFrom">Zurück</button>
    <h2>Setups</h2>
    <small style="color:var(--muted)">Ein Setup ist deine Maschine mit Mühle, das Sieb gehört zum Brühprofil. Wer es wechselt, wechselt Erkennung, Kaffee und Brühprofil. Neue Setups legst du auf opencoffeelab.com unter Geräte an.</small>
    <small id="slotHint" style="color:var(--muted);display:block;margin-top:6px">Jedes Setup speichert Pumpe (Pegel), Mühlen, Störgeräusche, Einstellungen und
      die KI-Trainingsdaten. Leere nutzen die Standard-Erkennung (erkennt gleichmäßige laute Geräusche – Teach
      empfohlen).</small>
    <div id="slotTable" style="margin-top:12px"></div>
    <div class="field">
      <label>Sicherung importieren in
        <select id="importSlot" style="background:var(--bg);color:var(--text);border:1px solid var(--line);border-radius:6px"></select></label>
      <input type="file" id="importFile" accept=".json" style="width:100%;color:var(--muted)" onchange="readImportFile()">
      <div id="importParts" class="hidden" style="margin-top:8px">
        <small style="color:var(--muted)" id="importInfo"></small>
        <div class="field"><label><span><input type="checkbox" id="impPump"> Pumpe + Einstellungen + Name</span></label></div>
        <div class="field"><label><span><input type="checkbox" id="impGrinders"> Mühlen</span></label></div>
        <div class="field"><label><span><input type="checkbox" id="impNoise"> Störgeräusche</span></label></div>
        <div class="field"><label><span><input type="checkbox" id="impTraining"> KI-Trainingsdaten der gewählten Teile</span></label></div>
        <small style="color:var(--muted)">Nur die angehakten Teile werden im gewählten Platz ersetzt – alles andere bleibt
          unverändert.</small>
        <div class="row" style="margin-top:6px"><button class="primary" onclick="importProfile()">Importieren</button></div>
      </div>
    </div>
  </section>

  <!-- Waage ---------------------------------------------------------------- -->
  <section class="card" data-tab="scale">
    <h2>Waage (Bluetooth)</h2>
    <div class="kv" id="scaleInfo"></div>
    <div class="field">
      <label>Gekoppelte Waage <b id="scBound"></b></label>
      <div class="row">
        <button onclick="searchScales()" id="scSearchBtn">Waagen suchen</button>
        <button onclick="bindCurrentScale()" id="scBindCurrent" class="hidden">Diese Waage merken</button>
        <button onclick="unbindScale()" id="scUnbind" class="hidden">Kopplung lösen</button>
      </div>
      <table id="scFound" style="margin-top:6px"></table>
      <small>Gekoppelt verbindet sich der Coffee Timer nur noch mit dieser einen Waage (z. B. wenn mehrere in Reichweite
        sind). Ohne Kopplung wird die erste passende Waage genommen.</small>
    </div>
    <div class="field"><label><span><input type="checkbox" id="scEnabled"> Waage verwenden (Bluetooth)</span></label></div>
    <div class="field"><label><span><input type="checkbox" id="scAutoTare"> Beim Pumpenstart automatisch tarieren</span></label></div>
    <div class="field"><label><span><input type="checkbox" id="scSyncTimer"> Timer der Waage mit der Pumpe starten/stoppen</span></label></div>
    <div class="field"><label><span><input type="checkbox" id="scGrindTare"> Beim Mahlen auf −Siebträger tarieren (gemahlenen Kaffee wiegen)</span></label></div>
    <div class="field">
      <label>Gewicht leerer Siebträger</label>
      <div class="row"><input type="number" id="scPortafilter" min="0" max="2000" step="0.1" style="width:110px" oninput="pfDirty = true"> g
        <button onclick="learnPortafilter()">Jetzt wiegen</button></div>
      <small>Leeren Siebträger auf die Waage legen und „Jetzt wiegen“ tippen – oder Gewicht eintragen.</small>
    </div>
    <div class="row">
      <button class="primary" onclick="saveScale()">Übernehmen</button>
      <button onclick="post('/api/scale/tare')">Jetzt tarieren</button>
    </div>
    <small style="color:var(--muted)">Unterstützt: Felicita (Arc, Incline, Parallel), Acaia (Lunar, Pearl, Pyxis, Cinco …),
      Bookoo Themis, Decent Scale. Waage einschalten – sie wird automatisch gefunden. Das Endgewicht (inkl. Nachtropfen)
      wird in der Historie gespeichert.<br>
      Mühlen-Tara: jede Mühle einmal über „Einlernen → Mühle“ lernen (bis zu 3 Mühlen). Läuft eine davon, wird die
      leere Waage tariert und zeigt −Siebträgergewicht; mit dem gefüllten Siebträger darauf steht dort der gemahlene Kaffee.
      Die Dosis landet beim nächsten Bezug in der Historie.</small>
  </section>

  <!-- Kaffeemaschine ------------------------------------------------------- -->
  <section class="card" data-tab="machine">
    <h2>Kaffeemaschine (La Marzocco, Bluetooth)</h2>
    <div class="kv" id="maInfo"></div>
    <div id="maControls" class="hidden">
      <div class="row" style="margin-top:12px">
        <button id="maPowerBtn" class="primary" onclick="machinePower()">Einschalten</button>
        <button id="maSteamBtn" onclick="machineSteam()">Dampf an</button>
      </div>
      <div class="field">
        <label>Kaffee-Temperatur</label>
        <div class="row"><input type="number" id="maCoffee" min="80" max="100" step="0.1" style="width:110px"> °C
          <button onclick="machineCoffee()">Setzen</button></div>
      </div>
      <div class="field">
        <label>Dampfstufe (Micra / Mini R)</label>
        <div class="row">
          <select id="maSteamLevel" style="background:var(--bg);color:var(--text);border:1px solid var(--line);border-radius:6px;padding:6px;width:160px">
            <option value="1">1 (126 °C)</option><option value="2">2 (128 °C)</option><option value="3">3 (131 °C)</option>
          </select>
          <button onclick="machineSteamLevel()">Setzen</button></div>
      </div>
      <div class="field">
        <label><span><input type="checkbox" id="maStandby"> Smart-Standby nach
          <input type="number" id="maStandbyMin" min="1" max="240" step="1" style="width:70px"> min ab</span></label>
        <div class="row">
          <select id="maStandbyMode" style="background:var(--bg);color:var(--text);border:1px solid var(--line);border-radius:6px;padding:6px;width:180px">
            <option value="1">letztem Bezug</option><option value="0">Einschalten</option>
          </select>
          <button onclick="machineStandby()">Übernehmen</button></div>
      </div>
    </div>
    <div class="field"><label><span><input type="checkbox" id="maEnabled"> Maschine verwenden (Bluetooth)</span></label></div>
    <div class="field"><label><span><input type="checkbox" id="maShotSource"> Bezugszeit von der Maschine (statt Mikrofon/Vibration)</span></label>
      <small>Der Timer startet und stoppt exakt mit dem Brühventil. Spülen und Rückspülen landen nicht in der Historie.
        Ist die Maschine nicht verbunden, gilt automatisch wieder die Erkennung über Mikrofon/Vibration.</small></div>
    <div class="field">
      <label>La-Marzocco-Konto</label>
      <small id="maTokenState" style="margin:0 0 8px"></small>
      <input type="email" id="maCloudUser" placeholder="E-Mail der La-Marzocco-App" autocomplete="off">
      <input type="password" id="maCloudPass" placeholder="Passwort – nur zum Ändern eintragen" autocomplete="new-password">
      <div class="row">
        <button onclick="cloudMachineToken()" id="maCloudBtn">Token aus der Cloud holen</button>
        <button onclick="machineBackflush()" id="maBackflushBtn">Rückspülen starten</button>
      </div>
      <small>Die Maschine verlangt beim Verbinden einen Token. Mit dem La-Marzocco-Konto holt ihn der Coffee Timer aus
        der Cloud – und automatisch neu, sobald die Maschine ihn ablehnt (WLAN nötig). E-Mail und Passwort bleiben im
        Gerät. E-Mail leeren = Konto entfernen. <b>Nur ein Konto mit E-Mail und Passwort funktioniert</b> – wer sich in
        der App mit Google oder Apple anmeldet, hat kein Passwort: in der App über „Passwort vergessen“ eines setzen
        und sich danach direkt mit E-Mail und Passwort anmelden. Rückspülen startet das Reinigungsprogramm der Maschine (geht nur
        über die Cloud): danach Blindsieb mit Reiniger einsetzen und den Hebel betätigen. Maschinen ohne Konto: am Display unter EINST. → Token → HOLEN
        (Maschine im Pairing-Modus).</small>
    </div>
    <div class="field">
      <label>Gekoppelte Maschine <b id="maBound"></b></label>
      <div class="row">
        <button onclick="searchMachines()" id="maSearchBtn">Maschinen suchen</button>
        <button onclick="unbindMachine()" id="maUnbind" class="hidden">Kopplung lösen</button>
        <button class="danger hidden" onclick="forgetMachine()" id="maForget">Maschine vergessen</button>
      </div>
      <table id="maFound" style="margin-top:6px"></table>
    </div>
    <div class="row"><button class="primary" onclick="saveMachine()">Übernehmen</button></div>
    <small style="color:var(--muted)">Direkt per Bluetooth – die Cloud wird höchstens für den Token gebraucht. Getestet wurde das Protokoll der
      Linea Micra; Linea Mini (R) und GS3 mit Bluetooth sollten ebenso funktionieren.</small>
  </section>

  <!-- brewdb ------------------------------------------------------------- -->
  <section class="card" data-tab="brew">
    <h2>Verbindung zu opencoffeelab.com</h2>
    <div class="kv" id="bdInfo"></div>
    <div class="field hidden" id="bdSwitch"><label><span><input type="checkbox" id="bdEnabled" onchange="post('/api/brewdb', { enabled: this.checked })"> Eingeschaltet</span></label>
      <small>Ausgeschaltet sendet und holt das Gerät nichts, der Schlüssel bleibt gespeichert. Neue Bezüge werden dann nicht vorgemerkt.</small></div>
    <div class="field">
      <label>Schlüssel</label>
      <input type="password" id="bdKey" placeholder="bdb_…" autocomplete="off">
      <small>Den Schlüssel erzeugst du auf opencoffeelab.com unter Geräte.
        Die Bezüge sind privat, bis du einen veröffentlichst. Ohne WLAN warten sie hier und werden nachgereicht.</small>
    </div>
    <div class="row">
      <button class="primary" onclick="saveBrewdb()">Übernehmen</button>
      <button onclick="removeBrewdbKey()" id="bdRemove" class="hidden">Schlüssel entfernen</button>
    </div>
    <div class="field hidden" id="bdImport">
      <button onclick="importBrewdb()" id="bdImportBtn">Vergangene Bezüge hochladen</button>
      <small>Lädt alle Bezüge der SD-Karte hoch, schon vorhandene werden nicht doppelt angelegt. Kaffee und Setup kommen von dem, was zu ihrer Zeit auf Open Coffee Lab eingestellt war. Für ältere gelten die von jetzt, ohne Mahlgrad.</small>
    </div>
  </section>

  <!-- Einlernen ---------------------------------------------------------- -->
  <section class="card" data-tab="detect">
    <h2>Einlernen</h2>
    <p id="noTeach" class="hint hidden" style="text-align:left">Beim geführten Brühen gibt es nichts einzulernen.</p>
    <div class="row">
      <button class="teachStart primary" data-mode="pump" onclick="startTeach('pump')">Pumpe</button>
      <button class="teachStart" data-mode="grinder" onclick="startTeach('grinder')">Mühle</button>
      <button class="teachStart" data-mode="noise" onclick="startTeach('noise')">Störgeräusch</button>
    </div>
    <small style="color:var(--muted)" id="teachTip">Jede Aufnahme misst zuerst 3 s Ruhe und ist unabhängig von den anderen –
      die Reihenfolge ist egal. Mühle: neue Mühle oder einer vorhandenen hinzufügen. Störgeräusch: z. B. Milchaufschäumer.</small>
  </section>

  <!-- Vibration ---------------------------------------------------------- -->
  <section class="card" id="vibCard" data-tab="detect">
    <h2>Erkennung über Vibration</h2>
    <div class="kv" id="vibInfo"></div>
    <div class="meter">
      <label><span>Vibration über Ruhepegel</span><span id="vibTxt"></span></label>
      <div class="bar" id="vibBar"><i></i><b></b></div>
    </div>
    <div class="field">
      <label>Pumpe erkennen über</label>
      <select id="vibMode" style="background:var(--bg);color:var(--text);border:1px solid var(--line);border-radius:6px;padding:6px;width:100%">
        <option value="0">Mikrofon (Geräusch)</option>
        <option value="1">Vibration (Gerät steht auf der Maschine)</option>
        <option value="2">Mikrofon + Vibration (Start: beides, danach genügt eines)</option>
      </select>
    </div>
    <div class="field">
      <label>Vibrations-Schwelle <b id="v_vib"></b></label>
      <input type="range" id="vibTh" min="2" max="30" step="1">
      <small>So viel muss die Vibration über dem automatisch gemessenen Ruhepegel liegen. Pumpe laufen lassen und
        den Balken beobachten: Schwelle etwa in die Mitte zwischen Ruhe und laufender Pumpe legen.</small>
    </div>
    <div class="row"><button class="primary" onclick="saveVib()">Übernehmen</button></div>
    <small style="color:var(--muted)">Das Gerät misst mit seinem Beschleunigungssensor das Zittern der Maschine. Dazu muss es
      fest auf der Maschine stehen (z. B. Tassenablage). Unabhängig von Raumgeräuschen und der Mühle; „Mikrofon + Vibration“
      ist am zuverlässigsten. Hinweis: Auch eine Nachfüllpumpe (Zweikreiser) vibriert.</small>
  </section>

  <!-- Mikrofon ------------------------------------------------------------ -->
  <section class="card" data-tab="detect">
    <h2>Mikrofon</h2>
    <div class="field">
      <label>Verstärkung <b id="v_gain"></b></label>
      <input type="range" id="micGain" min="1" max="64" step="1">
      <small>Standard 1. Bei Übersteuerung (Pumpe sehr laut / Gerät nah) verringern, bei leiser Pumpe erhöhen.
        Gelernte Geräusche werden automatisch umgerechnet – kein neuer Teach nötig.</small>
    </div>
    <div id="clipWarn" class="hint" style="text-align:left;color:var(--err)"></div>
    <div class="row"><button class="primary" onclick="saveMic()">Verstärkung übernehmen</button></div>
  </section>

  <!-- Display / Energiesparen ---------------------------------------------- -->
  <section class="card" data-tab="device">
    <h2>Display</h2>
    <div class="field">
      <label>Energiesparen: Display dimmen nach</label>
      <select id="screenOff" style="background:var(--bg);color:var(--text);border:1px solid var(--line);border-radius:6px;padding:6px;width:100%">
        <option value="0">nie</option>
        <option value="1">1 min</option>
        <option value="2">2 min</option>
        <option value="5">5 min</option>
        <option value="10">10 min</option>
        <option value="30">30 min</option>
      </select>
      <small>Ohne Aktivität wird das Display gedimmt und 30 s später ausgeschaltet. Erkennung, WLAN und Bluetooth
        laufen weiter. Berühren, ein Bezug, die Mühle oder eine Gewichtsänderung an der Waage wecken es.</small>
    </div>
    <div class="row"><button class="primary" onclick="saveDisplay()">Übernehmen</button></div>
  </section>

  <!-- Einstellungen ------------------------------------------------------- -->
  <section class="card" data-tab="detect">
    <h2>Erkennung</h2>
    <div class="kv" id="profileInfo"></div>
    <div class="field" style="margin-top:8px">
      <label><span>KI-Erkennung</span><b id="clsState"></b></label>
      <div class="kv" id="clsInfo"></div>
      <small>Lernt aus allen Teach-Aufnahmen dieses Setups, worin sich Pumpe, Mühlen, Störgeräusche und Ruhe
        unterscheiden, und entscheidet damit, was gerade zu hören ist. Pegel, Gleichmäßigkeit und Vibration kommen
        dazu. Je Geräusch werden die letzten 5 Aufnahmen behalten; je mehr Geräusche eingelernt sind, desto besser.</small>
    </div>
    <table id="partsList" style="margin-top:8px"></table>
    <small style="color:var(--muted)">Mühlen lösen die Mühlen-Tara aus, Störgeräusche werden ignoriert. Löschen entfernt
      auch ihre KI-Trainingsdaten.</small>
    <div class="row" style="margin-top:10px"><button id="noiseClearBtn" onclick="clearNoise()">Alle Störgeräusche löschen</button></div>
    <div class="field">
      <label>Pegel-Schwelle <b id="v_lvl"></b></label>
      <input type="range" id="levelThreshold" min="0.05" max="1" step="0.05">
      <small>Anteil des Abstands Hintergrund → leiser Teil der Pumpe. Niedriger = empfindlicher.</small>
    </div>
    <div class="field">
      <label>Einschaltverzögerung <b id="v_on"></b></label>
      <input type="range" id="onDelayMs" min="50" max="2000" step="50">
      <small>Wird automatisch vom Timer abgezogen (Start rückdatiert).</small>
    </div>
    <div class="field">
      <label>Ausschaltverzögerung <b id="v_off"></b></label>
      <input type="range" id="offDelayMs" min="100" max="5000" step="100">
      <small>Überbrückt kurze Aussetzer, z. B. bei Pre-Infusion mit Pause.</small>
    </div>
    <div class="field">
      <label>Mindestdauer für Historie <b id="v_min"></b></label>
      <input type="range" id="minShotSeconds" min="0" max="30" step="1">
      <small>Kürzeres Pumpen (Spülen) wird nicht gespeichert.</small>
    </div>
    <div class="row"><button class="primary" onclick="saveSettings()">Einstellungen speichern</button></div>
  </section>

  <!-- WLAN ---------------------------------------------------------------- -->
  <section class="card" data-tab="device">
    <h2>WLAN</h2>
    <div class="kv" id="netInfo"></div>
    <table id="netKnown" class="pick"></table>
    <details style="margin-top:10px">
      <summary>WLAN konfigurieren</summary>
      <div style="margin-top:10px">
        <input type="text" id="ssid" placeholder="WLAN-Name (SSID)" autocomplete="off">
        <input type="password" id="pass" placeholder="Passwort">
        <div class="row"><button class="primary" onclick="saveWifi()">Speichern &amp; neu starten</button></div>
        <small style="color:var(--muted)">Das Gerät merkt sich bis zu 5 WLANs und nimmt das, das da ist. Leere SSID = alle vergessen und eigenes WLAN „CoffeeTimer-…“ (Access-Point).</small>
      </div>
    </details>
  </section>
  <!-- Diagnose ------------------------------------------------------------ -->
  <section class="card" data-tab="device">
    <h2>Diagnose</h2>
    <small style="color:var(--muted)">Erkennung, Schwellen und Messwerte der letzten 10 Erkennungen.
      Bei Fehlerkennung (z. B. Mühle): Mühle laufen lassen, dann „Bericht laden“ und kopieren.</small>
    <textarea id="diagText" readonly rows="10" style="width:100%;margin:10px 0;background:var(--bg);color:var(--text);
      border:1px solid var(--line);border-radius:8px;font:12px ui-monospace,Menlo,monospace;padding:8px"></textarea>
    <div class="row">
      <button onclick="loadDiag()">Bericht laden</button>
      <button class="primary" onclick="copyDiag()">Kopieren</button>
    </div>
  </section>

  <!-- Firmware-Update ----------------------------------------------------- -->
  <section class="card" data-tab="device">
    <h2>Firmware-Update</h2>
    <div class="kv"><span>Installiert: <b id="fwVersion">–</b></span></div>
    <p id="upState" role="status" style="margin:8px 0;color:var(--muted)"></p>
    <p id="upNotes" class="hidden" style="margin:8px 0;white-space:pre-line"></p>
    <div class="row"><button id="upCheck" onclick="post('/api/firmware/check')">Nach Update suchen</button>
      <button class="primary hidden" id="upInstall" onclick="installUpdate()">Update installieren</button></div>
    <small style="color:var(--muted)">Kommt von GitHub und wird vor der Installation geprüft. Es wird nichts von allein installiert.</small>
    <div style="margin-top:14px">
      <input type="file" id="fwFile" accept=".bin" style="width:100%;margin-bottom:8px;color:var(--muted)">
      <div class="progress hidden" id="fwProgWrap"><i id="fwProg"></i></div>
      <div class="row"><button class="primary" id="fwBtn" onclick="uploadFirmware()">Firmware hochladen</button></div>
      <small style="color:var(--muted)">Datei: <code>.pio/build/m5stack-cores3/firmware.bin</code> (nach „Build“ in PlatformIO).
        Bei Fehlern startet weiter die bisherige Firmware.</small>
    </div>
  </section>
</main>
<div id="toast" class="toast"></div>

<script>
let netKnown = [], netKnownKey = '', replaceFor = 0;
let profileName = '', setupsFrom = 'brew';
const $ = id => document.getElementById(id);

// --- Sprache ---------------------------------------------------------------
// Texte stehen deutsch im HTML bzw. Skript; TX übersetzt sie (en, fr, es, it).
// t('Text {0}', wert) ersetzt Platzhalter. Die Sprache kommt vom Gerät (/api/status).
const LANGS = ['de', 'en', 'fr', 'es', 'it'];
let LANG = 'de';
const TX = /*TX*/{"Antippen: Timer / Gewicht":["Tap: timer / weight","Toucher : minuteur / poids","Tocar: temporizador / peso","Tocca: timer / peso"],
"Tara":["Tare","Tare","Tara","Tara"],
"Timer an der Waage auf 0":["Reset the scale timer","Minuteur de la balance à 0","Temporizador de la báscula a 0","Azzera il timer della bilancia"],
"Waagen-Zeit 0":["Scale time 0","Temps balance 0","Tiempo báscula 0","Tempo bilancia 0"],
"Pegel":["Level","Niveau","Nivel","Livello"],
"Gleichmäßigkeit (Schwankung)":["Steadiness (fluctuation)","Régularité (variation)","Estabilidad (variación)","Costanza (oscillazione)"],
"KI: klingt nach Pumpe":["AI: sounds like pump","IA : ressemble à la pompe","IA: suena a bomba","IA: sembra la pompa"],
"Timer, Gewicht und Timer der Waage auf 0":["Reset timer, weight and scale timer","Minuteur, poids et minuteur de la balance à 0","Temporizador, peso y temporizador de báscula a 0","Azzera timer, peso e timer della bilancia"],
"Reset":["Reset","Réinit.","Reiniciar","Reset"],
"Pumpe":["Pump","Pompe","Bomba","Pompa"],
"Mühle":["Grinder","Moulin","Molino","Macinino"],
"Störgeräusch":["Noise","Bruit","Ruido","Rumore"],
"Jede Aufnahme misst zuerst 3 s Ruhe und ist unabhängig von den anderen – die Reihenfolge ist egal. Mühle: neue Mühle oder einer vorhandenen hinzufügen. Störgeräusch: z. B. Milchaufschäumer.":["Each recording first measures 3 s of silence and is independent of the others – the order does not matter. Grinder: new grinder or add to an existing one. Noise: e.g. milk frother.","Chaque enregistrement mesure d’abord 3 s de silence et est indépendant des autres – l’ordre n’a pas d’importance. Moulin : nouveau moulin ou ajout à un moulin existant. Bruit : p. ex. mousseur à lait.","Cada grabación mide primero 3 s de silencio y es independiente de las demás; el orden da igual. Molino: molino nuevo o añadir a uno existente. Ruido: p. ej. espumador de leche.","Ogni registrazione misura prima 3 s di silenzio ed è indipendente dalle altre – l’ordine non conta. Macinino: nuovo macinino o aggiunta a uno esistente. Rumore: es. montalatte."],
"Keine Verbindung zum Gerät …":["No connection to the device …","Pas de connexion à l’appareil …","Sin conexión con el dispositivo …","Nessuna connessione al dispositivo …"],
"Teach-Modus":["Teach mode","Mode apprentissage","Modo aprendizaje","Modalità apprendimento"],
"Mikrofonpegel":["Microphone level","Niveau du micro","Nivel del micrófono","Livello microfono"],
"Fertig":["Done","Terminé","Listo","Fatto"],
"Aufnahme speichern":["Save recording","Sauvegarder l’enregistrement","Guardar grabación","Salva registrazione"],
"Aufnahme ergänzen":["Add recording","Ajouter l’enregistrement","Añadir grabación","Aggiungi registrazione"],
"Wiederholen":["Repeat","Recommencer","Repetir","Ripeti"],
"Abbrechen":["Cancel","Annuler","Cancelar","Annulla"],
"Letzte Bezüge":["Recent shots","Dernières extractions","Últimas extracciones","Ultime erogazioni"],
"Historie löschen":["Clear history","Effacer l’historique","Borrar historial","Cancella cronologia"],
"Löschen":["Delete","Supprimer","Borrar","Elimina"],
"löst die Mühlen-Tara aus":["triggers the grinder tare","déclenche la tare du moulin","activa la tara del molino","attiva la tara macinino"],
"aktiv":["active","actif","activo","attivo"],
"eingelernt":["learned","appris","aprendido","appreso"],
"Zuordnen":["Assign","Associer","Asignar","Assegna"],
"Das ist die Mühle {0}":["This is the grinder {0}","C’est le moulin {0}","Es el molino {0}","È il macinino {0}"],
"auch in {0}":["also in {0}","aussi dans {0}","también en {0}","anche in {0}"],
"unter Teach-in eine gelernte Mühle zuordnen":["assign a learned grinder under Teach-in","associer un moulin appris sous Appris","asigna un molino aprendido en Aprendido","assegna un macinino appreso in Appreso"],
"Teach-in":["Teach-in","Appris","Aprendido","Appreso"],
"Aufnahmen dieses Geräts in allen Setups löschen?":["Delete the recordings of this device in all setups?","Supprimer les enregistrements de cet appareil dans tous les setups ?","¿Borrar las grabaciones de este aparato en todos los setups?","Eliminare le registrazioni di questo apparecchio in tutti i setup?"],
"eingestellt":["selected","sélectionné","seleccionado","selezionato"],
"Zurück":["Back","Retour","Volver","Indietro"],
"Einlernen":["Teach","Apprendre","Aprender","Impara"],
"Ziel":["Target","Objectif","Objetivo","Obiettivo"],
"noch nicht eingelernt":["not learned yet","pas encore appris","aún no aprendido","non ancora appreso"],
"gehört zu einem anderen Setup, am Tab5 oder auf Open Coffee Lab kopieren":["belongs to another setup, copy it on the Tab5 or on Open Coffee Lab","appartient à un autre setup, à copier sur le Tab5 ou sur Open Coffee Lab","pertenece a otro setup, cópialo en el Tab5 o en Open Coffee Lab","appartiene a un altro setup, copialo sul Tab5 o su Open Coffee Lab"],
"Aufnahmen am Gerät löschen? Auf Open Coffee Lab bleibt alles erhalten.":["Delete the recordings on the device? Everything on Open Coffee Lab is kept.","Supprimer les enregistrements de l’appareil ? Tout reste sur Open Coffee Lab.","¿Borrar las grabaciones del dispositivo? En Open Coffee Lab se conserva todo.","Eliminare le registrazioni sul dispositivo? Su Open Coffee Lab resta tutto."],
"Ausrüstung":["Equipment","Équipement","Equipo","Attrezzatura"],
"Werte zum Brühen":["Brew values","Valeurs d’infusion","Valores de extracción","Valori di estrazione"],
"doppelt, bitte eins löschen":["duplicate, please delete one","en double, supprime-en un","duplicado, borra uno","doppio, eliminane uno"],
"Ein Setup ist deine Maschine mit Mühle, das Sieb gehört zum Brühprofil. Wer es wechselt, wechselt Erkennung, Kaffee und Brühprofil. Neue Setups legst du auf opencoffeelab.com unter Geräte an.":["A setup is your machine with grinder, the basket belongs to the brew profile. Changing it changes detection, coffee and brew profile. Create new setups on opencoffeelab.com under Devices.","Un setup est ta machine avec moulin, le panier fait partie du profil. En changer change la détection, le café et le profil. Crée de nouveaux setups sur opencoffeelab.com sous Devices.","Un setup es tu máquina con molino, el filtro pertenece al perfil. Al cambiarlo cambian detección, café y perfil. Crea setups nuevos en opencoffeelab.com en Devices.","Un setup è la tua macchina con macinino, il filtro fa parte del profilo. Cambiandolo cambiano rilevamento, caffè e profilo. Crea nuovi setup su opencoffeelab.com in Devices."],
"Das Brühprofil bringt Mahlgrad, Mahldauer und Ziel mit. Gilt für alle neuen Bezüge. Jedes Setup merkt sich seinen eigenen Kaffee.":["The brew profile brings grind setting, grind time and target. Applies to all new shots. Each setup remembers its own coffee.","Le profil apporte mouture, durée et objectif. Valable pour toutes les nouvelles extractions. Chaque setup garde son café.","El perfil trae molienda, tiempo y objetivo. Vale para todas las extracciones nuevas. Cada setup recuerda su café.","Il profilo porta macinatura, tempo e obiettivo. Vale per tutte le nuove erogazioni. Ogni setup ricorda il suo caffè."],
"Jedes Setup speichert Pumpe (Pegel), Mühlen, Störgeräusche, Einstellungen und die KI-Trainingsdaten. Leere nutzen die Standard-Erkennung (erkennt gleichmäßige laute Geräusche – Teach empfohlen).":["Each setup stores pump (levels), grinders, noises, settings and the AI training data. Empty ones use the default detection (detects steady loud sounds – teach recommended).","Chaque setup enregistre pompe (niveaux), moulins, bruits, réglages et données d’entraînement IA. Les setups vides utilisent la détection par défaut (détecte les bruits forts réguliers – apprentissage recommandé).","Cada setup guarda bomba (niveles), molinos, ruidos, ajustes y datos de entrenamiento de IA. Los vacíos usan la detección estándar (detecta ruidos fuertes y constantes; se recomienda aprender).","Ogni setup salva pompa (livelli), macinini, rumori, impostazioni e dati di addestramento IA. Quelli vuoti usano il rilevamento standard (rileva rumori forti e costanti – apprendimento consigliato)."],
"Sicherung importieren in":["Import backup into","Importer une sauvegarde dans","Importar copia en","Importa backup in"],
"Pumpe + Einstellungen + Name":["Pump + settings + name","Pompe + réglages + nom","Bomba + ajustes + nombre","Pompa + impostazioni + nome"],
"Mühlen":["Grinders","Moulins","Molinos","Macinini"],
"Störgeräusche":["Noises","Bruits","Ruidos","Rumori"],
"KI-Trainingsdaten der gewählten Teile":["AI training data of the selected parts","Données d’entraînement IA des parties choisies","Datos de entrenamiento IA de las partes elegidas","Dati di addestramento IA delle parti scelte"],
"Nur die angehakten Teile werden im gewählten Platz ersetzt – alles andere bleibt unverändert.":["Only the ticked parts are replaced in the chosen slot – everything else stays unchanged.","Seules les parties cochées sont remplacées dans l’emplacement choisi – le reste ne change pas.","Solo se sustituyen las partes marcadas en el espacio elegido; lo demás no cambia.","Solo le parti spuntate vengono sostituite nello slot scelto – il resto non cambia."],
"Importieren":["Import","Importer","Importar","Importa"],
"Waage (Bluetooth)":["Scale (Bluetooth)","Balance (Bluetooth)","Báscula (Bluetooth)","Bilancia (Bluetooth)"],
"Gekoppelte Waage":["Paired scale","Balance appairée","Báscula emparejada","Bilancia associata"],
"Waagen suchen":["Search for scales","Chercher des balances","Buscar básculas","Cerca bilance"],
"Diese Waage merken":["Remember this scale","Mémoriser cette balance","Recordar esta báscula","Memorizza questa bilancia"],
"Maschine vergessen":["Forget machine","Oublier la machine","Olvidar la máquina","Dimentica la macchina"],
"Maschine vergessen? Kopplung, Token und La-Marzocco-Konto samt Passwort werden vom Gerät gelöscht.":["Forget the machine? Pairing, token and La Marzocco account including password will be deleted from the device.","Oublier la machine ? L’appairage, le jeton et le compte La Marzocco avec son mot de passe seront supprimés de l’appareil.","¿Olvidar la máquina? Se borrarán del dispositivo el emparejamiento, el token y la cuenta La Marzocco con su contraseña.","Dimenticare la macchina? Associazione, token e account La Marzocco con password verranno eliminati dal dispositivo."],
"Kopplung lösen":["Unpair","Dissocier","Desvincular","Scollega"],
"Gekoppelt verbindet sich der Coffee Timer nur noch mit dieser einen Waage (z. B. wenn mehrere in Reichweite sind). Ohne Kopplung wird die erste passende Waage genommen.":["When paired, the Coffee Timer only connects to this one scale (e.g. if several are in range). Without pairing the first matching scale is used.","Une fois appairé, le Coffee Timer ne se connecte qu’à cette balance (p. ex. si plusieurs sont à portée). Sans appairage, la première balance compatible est utilisée.","Con emparejamiento, el Coffee Timer solo se conecta a esta báscula (p. ej. si hay varias cerca). Sin él se usa la primera báscula compatible.","Se associato, il Coffee Timer si collega solo a questa bilancia (es. se ce ne sono più a portata). Senza associazione viene usata la prima bilancia compatibile."],
"Waage verwenden (Bluetooth)":["Use scale (Bluetooth)","Utiliser la balance (Bluetooth)","Usar báscula (Bluetooth)","Usa bilancia (Bluetooth)"],
"Beim Pumpenstart automatisch tarieren":["Tare automatically when the pump starts","Tarer automatiquement au démarrage de la pompe","Tarar automáticamente al arrancar la bomba","Tara automatica all’avvio della pompa"],
"Timer der Waage mit der Pumpe starten/stoppen":["Start/stop the scale timer with the pump","Démarrer/arrêter le minuteur de la balance avec la pompe","Iniciar/parar el temporizador de la báscula con la bomba","Avvia/ferma il timer della bilancia con la pompa"],
"Beim Mahlen auf −Siebträger tarieren (gemahlenen Kaffee wiegen)":["Tare to −portafilter while grinding (weigh the ground coffee)","Tarer à −porte-filtre pendant la mouture (peser le café moulu)","Tarar a −portafiltro al moler (pesar el café molido)","Tara a −portafiltro durante la macinatura (pesa il macinato)"],
"Gewicht leerer Siebträger":["Empty portafilter weight","Poids du porte-filtre vide","Peso del portafiltro vacío","Peso portafiltro vuoto"],
"Jetzt wiegen":["Weigh now","Peser maintenant","Pesar ahora","Pesa ora"],
"Leeren Siebträger auf die Waage legen und „Jetzt wiegen“ tippen – oder Gewicht eintragen.":["Put the empty portafilter on the scale and tap “Weigh now” – or enter the weight.","Poser le porte-filtre vide sur la balance et toucher « Peser maintenant » – ou saisir le poids.","Coloca el portafiltro vacío en la báscula y pulsa «Pesar ahora», o introduce el peso.","Metti il portafiltro vuoto sulla bilancia e tocca «Pesa ora» – o inserisci il peso."],
"Übernehmen":["Apply","Appliquer","Aplicar","Applica"],
"Jetzt tarieren":["Tare now","Tarer maintenant","Tarar ahora","Tara ora"],
"Unterstützt: Felicita (Arc, Incline, Parallel), Acaia (Lunar, Pearl, Pyxis, Cinco …), Bookoo Themis, Decent Scale. Waage einschalten – sie wird automatisch gefunden. Das Endgewicht (inkl. Nachtropfen) wird in der Historie gespeichert.":["Supported: Felicita (Arc, Incline, Parallel), Acaia (Lunar, Pearl, Pyxis, Cinco …), Bookoo Themis, Decent Scale. Switch on the scale – it is found automatically. The final weight (incl. dripping) is stored in the history.","Compatibles : Felicita (Arc, Incline, Parallel), Acaia (Lunar, Pearl, Pyxis, Cinco …), Bookoo Themis, Decent Scale. Allumer la balance – elle est trouvée automatiquement. Le poids final (gouttes comprises) est enregistré dans l’historique.","Compatibles: Felicita (Arc, Incline, Parallel), Acaia (Lunar, Pearl, Pyxis, Cinco …), Bookoo Themis, Decent Scale. Enciende la báscula: se encuentra sola. El peso final (incl. goteo) se guarda en el historial.","Supportate: Felicita (Arc, Incline, Parallel), Acaia (Lunar, Pearl, Pyxis, Cinco …), Bookoo Themis, Decent Scale. Accendi la bilancia – viene trovata automaticamente. Il peso finale (gocciolamento incluso) viene salvato nella cronologia."],
"Mühlen-Tara: jede Mühle einmal über „Einlernen → Mühle“ lernen (bis zu 3 Mühlen). Läuft eine davon, wird die leere Waage tariert und zeigt −Siebträgergewicht; mit dem gefüllten Siebträger darauf steht dort der gemahlene Kaffee. Die Dosis landet beim nächsten Bezug in der Historie.":["Grinder tare: teach each grinder once via “Teach → Grinder” (up to 3 grinders). When one runs, the empty scale is tared and shows −portafilter weight; with the filled portafilter on it, it shows the ground coffee. The dose goes into the history with the next shot.","Tare moulin : apprendre chaque moulin une fois via « Apprendre → Moulin » (jusqu’à 3). Quand l’un tourne, la balance vide est tarée et affiche −poids du porte-filtre ; avec le porte-filtre rempli, elle affiche le café moulu. La dose est enregistrée avec l’extraction suivante.","Tara de molino: aprende cada molino una vez con «Aprender → Molino» (hasta 3). Cuando uno funciona, la báscula vacía se tara y muestra −peso del portafiltro; con el portafiltro lleno muestra el café molido. La dosis pasa al historial con la siguiente extracción.","Tara macinino: impara ogni macinino una volta con «Apprendi → Macinino» (fino a 3). Quando uno è in funzione, la bilancia vuota viene tarata e mostra −peso portafiltro; con il portafiltro pieno mostra il macinato. La dose finisce nella cronologia con l’erogazione successiva."],
"Kaffeemaschine (La Marzocco, Bluetooth)":["Coffee machine (La Marzocco, Bluetooth)","Machine à café (La Marzocco, Bluetooth)","Cafetera (La Marzocco, Bluetooth)","Macchina da caffè (La Marzocco, Bluetooth)"],
"Einschalten":["Switch on","Allumer","Encender","Accendi"],
"Dampf an":["Steam on","Vapeur marche","Vapor encendido","Vapore acceso"],
"Dampf aus":["Steam off","Vapeur arrêt","Vapor apagado","Vapore spento"],
"Kaffee-Temperatur":["Coffee temperature","Température café","Temperatura del café","Temperatura caffè"],
"Setzen":["Set","Régler","Ajustar","Imposta"],
"Dampfstufe (Micra / Mini R)":["Steam level (Micra / Mini R)","Niveau vapeur (Micra / Mini R)","Nivel de vapor (Micra / Mini R)","Livello vapore (Micra / Mini R)"],
"Smart-Standby nach":["Smart standby after","Veille auto après","Reposo inteligente tras","Standby smart dopo"],
"min ab":["min from","min depuis","min desde","min da"],
"letztem Bezug":["last shot","dernière extraction","última extracción","ultima erogazione"],
"Maschine verwenden (Bluetooth)":["Use machine (Bluetooth)","Utiliser la machine (Bluetooth)","Usar máquina (Bluetooth)","Usa macchina (Bluetooth)"],
"Bezugszeit von der Maschine (statt Mikrofon/Vibration)":["Shot time from the machine (instead of microphone/vibration)","Durée d’extraction depuis la machine (au lieu du micro/vibration)","Tiempo de extracción de la máquina (en vez de micrófono/vibración)","Tempo di erogazione dalla macchina (invece di microfono/vibrazione)"],
"Der Timer startet und stoppt exakt mit dem Brühventil. Spülen und Rückspülen landen nicht in der Historie. Ist die Maschine nicht verbunden, gilt automatisch wieder die Erkennung über Mikrofon/Vibration.":["The timer starts and stops exactly with the brew valve. Flushing and backflushing are not stored in the history. If the machine is not connected, detection via microphone/vibration applies again automatically.","Le minuteur démarre et s’arrête exactement avec la valve d’infusion. Rinçages et rétrolavages ne vont pas dans l’historique. Si la machine n’est pas connectée, la détection par micro/vibration reprend automatiquement.","El temporizador arranca y para exactamente con la válvula de extracción. Purgas y retrolavados no van al historial. Si la máquina no está conectada, vuelve a usarse la detección por micrófono/vibración.","Il timer parte e si ferma esattamente con la valvola di erogazione. Flussaggi e controlavaggi non finiscono nella cronologia. Se la macchina non è collegata torna automaticamente il rilevamento tramite microfono/vibrazione."],
"Verbindung zu opencoffeelab.com":["Connection to opencoffeelab.com","Connexion à opencoffeelab.com","Conexión con opencoffeelab.com","Connessione a opencoffeelab.com"],
"Eingeschaltet":["Switched on","Activée","Activada","Attiva"],
"Ausgeschaltet sendet und holt das Gerät nichts, der Schlüssel bleibt gespeichert. Neue Bezüge werden dann nicht vorgemerkt.":["When switched off, the device sends and fetches nothing; the key stays saved. New shots are not queued.","Désactivée, l’appareil n’envoie et ne récupère rien ; la clé reste enregistrée. Les nouvelles extractions ne sont pas mises en attente.","Desactivada, el dispositivo no envía ni recibe nada; la clave sigue guardada. Las nuevas extracciones no se ponen en cola.","Se disattivata, il dispositivo non invia né riceve nulla; la chiave resta salvata. Le nuove erogazioni non vengono messe in coda."],
"Schlüssel":["Key","Clé","Clave","Chiave"],
"Schlüssel entfernen":["Remove key","Supprimer la clé","Eliminar clave","Rimuovi chiave"],
"Schlüssel entfernen? Neue Bezüge werden dann nicht mehr hochgeladen.":["Remove the key? New shots will no longer be uploaded.","Supprimer la clé ? Les nouvelles extractions ne seront plus envoyées.","¿Eliminar la clave? Las nuevas extracciones ya no se subirán.","Rimuovere la chiave? Le nuove erogazioni non verranno più caricate."],
"gespeichert – nur zum Ändern eintragen":["saved – only enter to change it","enregistrée – seulement pour la modifier","guardada – solo para cambiarla","salvata – solo per modificarla"],
"Vergangene Bezüge hochladen":["Upload past shots","Envoyer les extractions passées","Subir extracciones anteriores","Carica le erogazioni passate"],
"Hochladen anhalten":["Stop upload","Arrêter l’envoi","Detener la subida","Interrompi caricamento"],
"Von der SD-Karte":["From the SD card","Depuis la carte SD","Desde la tarjeta SD","Dalla scheda SD"],
"ohne Uhrzeit übersprungen":["skipped (no time)","ignorées (sans heure)","omitidas (sin hora)","saltate (senza ora)"],
"Alle Bezüge der SD-Karte hochladen? Kaffee und Setup kommen von dem, was zu ihrer Zeit auf Open Coffee Lab eingestellt war. Für ältere gelten die von jetzt, ohne Mahlgrad.":["Upload all shots from the SD card? Coffee and setup are those selected on Open Coffee Lab at the time. Older shots get the current ones, without a grind setting.","Envoyer toutes les extractions de la carte SD ? Café et setup sont ceux choisis sur Open Coffee Lab à ce moment-là. Les plus anciennes reçoivent ceux d’aujourd’hui, sans mouture.","¿Subir todas las extracciones de la tarjeta SD? Café y setup son los elegidos en Open Coffee Lab en ese momento. Las más antiguas reciben los actuales, sin molienda.","Caricare tutte le estrazioni della scheda SD? Caffè e setup sono quelli scelti su Open Coffee Lab in quel momento. Le più vecchie ricevono quelli attuali, senza macinatura."],
"Lädt alle Bezüge der SD-Karte hoch, schon vorhandene werden nicht doppelt angelegt. Kaffee und Setup kommen von dem, was zu ihrer Zeit auf Open Coffee Lab eingestellt war. Für ältere gelten die von jetzt, ohne Mahlgrad.":["Uploads all shots from the SD card; existing ones are not duplicated. Coffee and setup are those selected on Open Coffee Lab at the time. Older shots get the current ones, without a grind setting.","Envoie toutes les extractions de la carte SD, sans doublons. Café et setup sont ceux choisis sur Open Coffee Lab à ce moment-là. Les plus anciennes reçoivent ceux d’aujourd’hui, sans mouture.","Sube todas las extracciones de la tarjeta SD, sin duplicados. Café y setup son los elegidos en Open Coffee Lab en ese momento. Las más antiguas reciben los actuales, sin molienda.","Carica tutte le erogazioni della scheda SD, senza duplicati. Caffè e setup sono quelli scelti su Open Coffee Lab in quel momento. Le più vecchie ricevono quelli attuali, senza macinatura."],
"Brühprofil":["Brew profile","Profil d’infusion","Perfil de extracción","Profilo di estrazione"],
"Mahlgrad":["Grind setting","Mouture","Molienda","Macinatura"],
"Suchen":["Search","Chercher","Buscar","Cerca"],
"Wählen":["Select","Choisir","Elegir","Scegli"],
"Ändern":["Change","Modifier","Cambiar","Modifica"],
"Name oder Rösterei":["Name or roaster","Nom ou torréfacteur","Nombre o tostador","Nome o torrefazione"],
"Mahldauer":["Grind time","Durée de mouture","Tiempo de molienda","Tempo di macinatura"],
"Messwert":["Measured","Mesure","Medida","Misura"],
"zuletzt gemessen: {0}":["last measured: {0}","dernière mesure : {0}","última medición: {0}","ultima misura: {0}"],
"{0} s gemahlen":["ground {0} s","moulu {0} s","molido {0} s","macinato {0} s"],
"Mahldauer in Sekunden, wie an der Mühle eingestellt":["Grind time in seconds, as set on the grinder","Durée de mouture en secondes, comme réglée sur le moulin","Tiempo de molienda en segundos, como en el molino","Tempo di macinatura in secondi, come impostato sul macinino"],
"Bitte eine Zahl eingeben, z. B. 8,5":["Please enter a number, e.g. 8.5","Saisis un nombre, p. ex. 8,5","Introduce un número, p. ej. 8,5","Inserisci un numero, es. 8,5"],
"Wechseln":["Change","Changer","Cambiar","Cambia"],
"Ins Profil":["To profile","Au profil","Al perfil","Nel profilo"],
"wie im Brühprofil":["as in the profile","comme dans le profil","como en el perfil","come nel profilo"],
"im Brühprofil: {0}":["in the profile: {0}","dans le profil : {0}","en el perfil: {0}","nel profilo: {0}"],
"nicht gewählt":["not selected","non choisi","sin elegir","non scelto"],
"lädt …":["loading …","chargement …","cargando …","caricamento …"],
"Nichts gefunden":["Nothing found","Aucun résultat","Sin resultados","Nessun risultato"],
"Suche nach einem Kaffee. Danach stehen hier deine zuletzt verwendeten.":["Search for a coffee. Your recently used ones will be listed here later.","Cherche un café. Tes derniers cafés apparaîtront ensuite ici.","Busca un café. Después aparecerán aquí los más recientes.","Cerca un caffè. Poi qui compariranno quelli usati di recente."],
"Noch keine Brühprofile. Lege auf opencoffeelab.com eines an oder merke dir eines.":["No brew profiles yet. Create or save one on opencoffeelab.com.","Aucun profil. Crées-en un ou ajoute un favori sur opencoffeelab.com.","Aún no hay perfiles. Crea o guarda uno en opencoffeelab.com.","Ancora nessun profilo. Creane o salvane uno su opencoffeelab.com."],
"Mahlgrad für alle neuen Bezüge":["Grind setting for all new shots","Mouture pour toutes les nouvelles extractions","Molienda para todas las extracciones nuevas","Macinatura per tutte le nuove erogazioni"],
"Warten auf Versand":["Waiting to be sent","En attente d’envoi","Pendientes de envío","In attesa di invio"],
"Den Schlüssel erzeugst du auf opencoffeelab.com unter Geräte. Die Bezüge sind privat, bis du einen veröffentlichst. Ohne WLAN warten sie hier und werden nachgereicht.":["Create the key on opencoffeelab.com under Devices. Shots stay private until you publish one. Without Wi-Fi they wait here and are sent later.","Crée la clé sur opencoffeelab.com sous Devices. Les extractions restent privées jusqu’à publication. Sans Wi-Fi, elles attendent ici et sont envoyées plus tard.","Crea la clave en opencoffeelab.com en Devices. Las extracciones son privadas hasta que publiques una. Sin Wi-Fi esperan aquí y se envían después.","Crea la chiave su opencoffeelab.com in Devices. Le erogazioni restano private finché non ne pubblichi una. Senza Wi-Fi aspettano qui e vengono inviate dopo."],
"La-Marzocco-Konto":["La Marzocco account","Compte La Marzocco","Cuenta La Marzocco","Account La Marzocco"],
"E-Mail der La-Marzocco-App":["Email of the La Marzocco app","E-mail de l’app La Marzocco","Correo de la app La Marzocco","E-mail dell’app La Marzocco"],
"Passwort – nur zum Ändern eintragen":["Password – only enter to change it","Mot de passe – seulement pour le modifier","Contraseña – solo para cambiarla","Password – solo per modificarla"],
"Token aus der Cloud holen":["Fetch token from the cloud","Récupérer le jeton dans le cloud","Obtener token de la nube","Ottieni token dal cloud"],
"Rückspülen starten":["Start backflush","Lancer le rétrolavage","Iniciar retrolavado","Avvia controlavaggio"],
"Die Maschine verlangt beim Verbinden einen Token. Mit dem La-Marzocco-Konto holt ihn der Coffee Timer aus der Cloud – und automatisch neu, sobald die Maschine ihn ablehnt (WLAN nötig). E-Mail und Passwort bleiben im Gerät. E-Mail leeren = Konto entfernen.":["The machine requires a token to connect. With the La Marzocco account the Coffee Timer fetches it from the cloud – and automatically again as soon as the machine rejects it (Wi-Fi needed). Email and password stay on the device. Empty email = remove account.","La machine exige un jeton pour se connecter. Avec le compte La Marzocco, le Coffee Timer le récupère dans le cloud – et de nouveau automatiquement dès que la machine le refuse (Wi-Fi requis). E-mail et mot de passe restent dans l’appareil. E-mail vide = supprimer le compte.","La máquina pide un token al conectar. Con la cuenta La Marzocco, el Coffee Timer lo obtiene de la nube, y de nuevo automáticamente cuando la máquina lo rechaza (requiere Wi-Fi). Correo y contraseña quedan en el dispositivo. Correo vacío = eliminar cuenta.","La macchina richiede un token per collegarsi. Con l’account La Marzocco il Coffee Timer lo recupera dal cloud – e di nuovo in automatico quando la macchina lo rifiuta (serve il Wi-Fi). E-mail e password restano nel dispositivo. E-mail vuota = rimuovi account."],
"Nur ein Konto mit E-Mail und Passwort funktioniert":["Only an account with email and password works","Seul un compte avec e-mail et mot de passe fonctionne","Solo funciona una cuenta con correo y contraseña","Funziona solo un account con e-mail e password"],
"– wer sich in der App mit Google oder Apple anmeldet, hat kein Passwort: in der App über „Passwort vergessen“ eines setzen und sich danach direkt mit E-Mail und Passwort anmelden. Rückspülen startet das Reinigungsprogramm der Maschine (geht nur über die Cloud): danach Blindsieb mit Reiniger einsetzen und den Hebel betätigen. Maschinen ohne Konto: am Display unter EINST. → Token → HOLEN (Maschine im Pairing-Modus).":["– if you sign in to the app with Google or Apple, you have no password: set one in the app via “Forgot password” and then sign in directly with email and password. Backflush starts the machine’s cleaning program (cloud only): then insert the blind basket with cleaner and operate the lever. Machines without an account: on the display under SETUP → Token → FETCH (machine in pairing mode).","– si vous vous connectez à l’app avec Google ou Apple, vous n’avez pas de mot de passe : en définir un via « Mot de passe oublié », puis se connecter directement avec e-mail et mot de passe. Le rétrolavage lance le programme de nettoyage (via le cloud uniquement) : insérer ensuite le filtre aveugle avec nettoyant et actionner le levier. Machines sans compte : à l’écran sous RÉGL. → Jeton → OBTENIR (machine en mode appairage).","– si inicias sesión en la app con Google o Apple, no tienes contraseña: crea una con «Olvidé mi contraseña» y luego inicia sesión directamente con correo y contraseña. El retrolavado inicia el programa de limpieza (solo por la nube): después coloca el filtro ciego con limpiador y acciona la palanca. Máquinas sin cuenta: en la pantalla en AJUST. → Token → OBTENER (máquina en modo emparejamiento).","– chi accede all’app con Google o Apple non ha una password: impostane una con «Password dimenticata» e poi accedi direttamente con e-mail e password. Il controlavaggio avvia il programma di pulizia (solo via cloud): poi inserisci il filtro cieco con detergente e aziona la leva. Macchine senza account: sul display in IMPOST. → Token → OTTIENI (macchina in modalità abbinamento)."],
"Gekoppelte Maschine":["Paired machine","Machine appairée","Máquina emparejada","Macchina associata"],
"Maschinen suchen":["Search for machines","Chercher des machines","Buscar máquinas","Cerca macchine"],
"Direkt per Bluetooth – die Cloud wird höchstens für den Token gebraucht. Getestet wurde das Protokoll der Linea Micra; Linea Mini (R) und GS3 mit Bluetooth sollten ebenso funktionieren.":["Directly via Bluetooth – the cloud is only needed for the token. Tested with the Linea Micra protocol; Linea Mini (R) and GS3 with Bluetooth should work too.","Directement en Bluetooth – le cloud ne sert qu’au jeton. Testé avec le protocole de la Linea Micra ; Linea Mini (R) et GS3 avec Bluetooth devraient aussi fonctionner.","Directamente por Bluetooth: la nube solo se usa para el token. Probado con el protocolo de la Linea Micra; Linea Mini (R) y GS3 con Bluetooth deberían funcionar igual.","Direttamente via Bluetooth – il cloud serve al massimo per il token. Testato con il protocollo della Linea Micra; Linea Mini (R) e GS3 con Bluetooth dovrebbero funzionare allo stesso modo."],
"Erkennung über Vibration":["Detection via vibration","Détection par vibration","Detección por vibración","Rilevamento tramite vibrazione"],
"Vibration über Ruhepegel":["Vibration above idle level","Vibration au-dessus du repos","Vibración sobre el reposo","Vibrazione sopra il riposo"],
"Pumpe erkennen über":["Detect the pump via","Détecter la pompe par","Detectar la bomba por","Rileva la pompa tramite"],
"Mikrofon (Geräusch)":["Microphone (sound)","Micro (son)","Micrófono (sonido)","Microfono (suono)"],
"Vibration (Gerät steht auf der Maschine)":["Vibration (device sits on the machine)","Vibration (appareil posé sur la machine)","Vibración (dispositivo sobre la máquina)","Vibrazione (dispositivo sulla macchina)"],
"Mikrofon + Vibration (Start: beides, danach genügt eines)":["Microphone + vibration (start: both, then one is enough)","Micro + vibration (démarrage : les deux, ensuite un seul suffit)","Micrófono + vibración (inicio: ambos, luego basta uno)","Microfono + vibrazione (avvio: entrambi, poi ne basta uno)"],
"Vibrations-Schwelle":["Vibration threshold","Seuil de vibration","Umbral de vibración","Soglia di vibrazione"],
"So viel muss die Vibration über dem automatisch gemessenen Ruhepegel liegen. Pumpe laufen lassen und den Balken beobachten: Schwelle etwa in die Mitte zwischen Ruhe und laufender Pumpe legen.":["The vibration must be this far above the automatically measured idle level. Run the pump and watch the bar: set the threshold roughly halfway between idle and running pump.","La vibration doit dépasser d’autant le niveau de repos mesuré automatiquement. Faire tourner la pompe et observer la barre : placer le seuil à mi-chemin entre repos et pompe en marche.","La vibración debe superar en esto el reposo medido automáticamente. Haz funcionar la bomba y mira la barra: pon el umbral a medio camino entre reposo y bomba en marcha.","La vibrazione deve superare di tanto il livello di riposo misurato automaticamente. Fai funzionare la pompa e osserva la barra: metti la soglia a metà tra riposo e pompa in funzione."],
"Das Gerät misst mit seinem Beschleunigungssensor das Zittern der Maschine. Dazu muss es fest auf der Maschine stehen (z. B. Tassenablage). Unabhängig von Raumgeräuschen und der Mühle; „Mikrofon + Vibration“ ist am zuverlässigsten. Hinweis: Auch eine Nachfüllpumpe (Zweikreiser) vibriert.":["The device measures the machine’s trembling with its accelerometer. It must stand firmly on the machine (e.g. cup tray). Independent of room noise and the grinder; “Microphone + vibration” is the most reliable. Note: a refill pump (heat exchanger) vibrates too.","L’appareil mesure les tremblements de la machine avec son accéléromètre. Il doit être bien posé sur la machine (p. ex. chauffe-tasses). Indépendant des bruits ambiants et du moulin ; « Micro + vibration » est le plus fiable. Remarque : une pompe de remplissage (échangeur) vibre aussi.","El dispositivo mide la vibración de la máquina con su acelerómetro. Debe estar firme sobre la máquina (p. ej. bandeja de tazas). Independiente del ruido ambiente y del molino; «Micrófono + vibración» es lo más fiable. Nota: una bomba de llenado (intercambiador) también vibra.","Il dispositivo misura le vibrazioni della macchina con l’accelerometro. Deve stare ben fermo sulla macchina (es. scaldatazze). Indipendente dai rumori ambientali e dal macinino; «Microfono + vibrazione» è il più affidabile. Nota: anche una pompa di riempimento (scambiatore) vibra."],
"Mikrofon":["Microphone","Micro","Micrófono","Microfono"],
"Verstärkung":["Gain","Gain","Ganancia","Guadagno"],
"Standard 1. Bei Übersteuerung (Pumpe sehr laut / Gerät nah) verringern, bei leiser Pumpe erhöhen. Gelernte Geräusche werden automatisch umgerechnet – kein neuer Teach nötig.":["Default 1. Reduce if clipping (very loud pump / device close), increase for a quiet pump. Learned sounds are converted automatically – no new teach needed.","Par défaut 1. Réduire en cas de saturation (pompe très forte / appareil proche), augmenter pour une pompe silencieuse. Les sons appris sont convertis automatiquement – pas de nouvel apprentissage.","Estándar 1. Redúcela si satura (bomba muy fuerte / dispositivo cerca), auméntala si la bomba es silenciosa. Los sonidos aprendidos se convierten solos; no hace falta volver a aprender.","Standard 1. Riducilo in caso di saturazione (pompa molto forte / dispositivo vicino), aumentalo con una pompa silenziosa. I suoni appresi vengono convertiti in automatico – nessun nuovo apprendimento."],
"Verstärkung übernehmen":["Apply gain","Appliquer le gain","Aplicar ganancia","Applica guadagno"],
"Display":["Display","Écran","Pantalla","Display"],
"Energiesparen: Display dimmen nach":["Power saving: dim display after","Économie d’énergie : assombrir l’écran après","Ahorro de energía: atenuar pantalla tras","Risparmio energetico: oscura display dopo"],
"nie":["never","jamais","nunca","mai"],
"Ohne Aktivität wird das Display gedimmt und 30 s später ausgeschaltet. Erkennung, WLAN und Bluetooth laufen weiter. Berühren, ein Bezug, die Mühle oder eine Gewichtsänderung an der Waage wecken es.":["Without activity the display is dimmed and switched off 30 s later. Detection, Wi-Fi and Bluetooth keep running. Touching, a shot, the grinder or a weight change on the scale wake it.","Sans activité, l’écran s’assombrit puis s’éteint 30 s plus tard. Détection, Wi-Fi et Bluetooth continuent. Un toucher, une extraction, le moulin ou un changement de poids le réveillent.","Sin actividad la pantalla se atenúa y se apaga 30 s después. Detección, Wi-Fi y Bluetooth siguen funcionando. Tocar, una extracción, el molino o un cambio de peso la despiertan.","Senza attività il display si oscura e si spegne 30 s dopo. Rilevamento, Wi-Fi e Bluetooth restano attivi. Un tocco, un’erogazione, il macinino o una variazione di peso lo riattivano."],
"Erkennung":["Detection","Détection","Detección","Rilevamento"],
"KI-Erkennung":["AI detection","Détection IA","Detección IA","Rilevamento IA"],
"Lernt aus allen Teach-Aufnahmen dieses Setups, worin sich Pumpe, Mühlen, Störgeräusche und Ruhe unterscheiden, und entscheidet damit, was gerade zu hören ist. Pegel, Gleichmäßigkeit und Vibration kommen dazu. Je Geräusch werden die letzten 5 Aufnahmen behalten; je mehr Geräusche eingelernt sind, desto besser.":["Learns from all teach recordings of this setup how pump, grinders, noises and silence differ, and uses that to decide what is audible right now. Level, steadiness and vibration are added. The last 5 recordings per sound are kept; the more sounds are taught, the better.","Apprend de tous les enregistrements de ce setup ce qui distingue pompe, moulins, bruits et silence, et décide ainsi de ce qui s’entend. Niveau, régularité et vibration s’y ajoutent. Les 5 derniers enregistrements par son sont conservés ; plus il y a de sons appris, mieux c’est.","Aprende de todas las grabaciones de este setup en qué se diferencian bomba, molinos, ruidos y silencio, y decide qué se oye en cada momento. Se suman nivel, estabilidad y vibración. Se guardan las 5 últimas grabaciones por sonido; cuantos más sonidos, mejor.","Impara da tutte le registrazioni di questo setup in cosa differiscono pompa, macinini, rumori e silenzio, e decide così cosa si sente. Si aggiungono livello, costanza e vibrazione. Si tengono le ultime 5 registrazioni per suono; più suoni appresi, meglio è."],
"Mühlen lösen die Mühlen-Tara aus, Störgeräusche werden ignoriert. Löschen entfernt auch ihre KI-Trainingsdaten.":["Grinders trigger the grinder tare, noises are ignored. Deleting also removes their AI training data.","Les moulins déclenchent la tare moulin, les bruits sont ignorés. Supprimer efface aussi leurs données d’entraînement IA.","Los molinos activan la tara de molino; los ruidos se ignoran. Borrar elimina también sus datos de entrenamiento IA.","I macinini attivano la tara macinino, i rumori vengono ignorati. Eliminare rimuove anche i dati di addestramento IA."],
"Alle Störgeräusche löschen":["Delete all noises","Supprimer tous les bruits","Borrar todos los ruidos","Elimina tutti i rumori"],
"Pegel-Schwelle":["Level threshold","Seuil de niveau","Umbral de nivel","Soglia di livello"],
"Anteil des Abstands Hintergrund → leiser Teil der Pumpe. Niedriger = empfindlicher.":["Share of the gap background → quiet part of the pump. Lower = more sensitive.","Part de l’écart fond → partie faible de la pompe. Plus bas = plus sensible.","Parte de la distancia fondo → parte suave de la bomba. Más bajo = más sensible.","Quota della distanza fondo → parte debole della pompa. Più basso = più sensibile."],
"Einschaltverzögerung":["Switch-on delay","Délai de démarrage","Retardo de encendido","Ritardo di accensione"],
"Wird automatisch vom Timer abgezogen (Start rückdatiert).":["Subtracted from the timer automatically (start backdated).","Déduit automatiquement du minuteur (départ antidaté).","Se resta automáticamente del temporizador (inicio retroactivo).","Sottratto automaticamente dal timer (avvio retrodatato)."],
"Ausschaltverzögerung":["Switch-off delay","Délai d’arrêt","Retardo de apagado","Ritardo di spegnimento"],
"Überbrückt kurze Aussetzer, z. B. bei Pre-Infusion mit Pause.":["Bridges short gaps, e.g. pre-infusion with a pause.","Ignore les courtes interruptions, p. ex. pré-infusion avec pause.","Salva interrupciones cortas, p. ej. preinfusión con pausa.","Ignora brevi interruzioni, es. preinfusione con pausa."],
"Mindestdauer für Historie":["Minimum duration for history","Durée minimale pour l’historique","Duración mínima para el historial","Durata minima per la cronologia"],
"Kürzeres Pumpen (Spülen) wird nicht gespeichert.":["Shorter pumping (flushing) is not stored.","Un pompage plus court (rinçage) n’est pas enregistré.","El bombeo más corto (purga) no se guarda.","Pompaggi più brevi (flussaggio) non vengono salvati."],
"Einstellungen speichern":["Save settings","Enregistrer les réglages","Guardar ajustes","Salva impostazioni"],
"WLAN":["Wi-Fi","Wi-Fi","Wi-Fi","Wi-Fi"],
"WLAN konfigurieren":["Configure Wi-Fi","Configurer le Wi-Fi","Configurar Wi-Fi","Configura Wi-Fi"],
"WLAN-Name (SSID)":["Wi-Fi name (SSID)","Nom du Wi-Fi (SSID)","Nombre de Wi-Fi (SSID)","Nome Wi-Fi (SSID)"],
"Passwort":["Password","Mot de passe","Contraseña","Password"],
"Speichern & neu starten":["Save & restart","Enregistrer et redémarrer","Guardar y reiniciar","Salva e riavvia"],
"Das Gerät merkt sich bis zu 5 WLANs und nimmt das, das da ist. Leere SSID = alle vergessen und eigenes WLAN „CoffeeTimer-…“ (Access-Point).":["The device remembers up to 5 Wi-Fi networks and uses the one that is there. Empty SSID = forget all and open own Wi-Fi “CoffeeTimer-…” (access point).","L’appareil retient jusqu’à 5 Wi-Fi et utilise celui qui est présent. SSID vide = tout oublier et ouvrir un Wi-Fi propre « CoffeeTimer-… » (point d’accès).","El dispositivo recuerda hasta 5 redes Wi-Fi y usa la que esté disponible. SSID vacío = olvidar todas y abrir Wi-Fi propio «CoffeeTimer-…» (punto de acceso).","Il dispositivo ricorda fino a 5 Wi-Fi e usa quello presente. SSID vuoto = dimentica tutti e apri Wi-Fi proprio «CoffeeTimer-…» (access point)."],
"Diagnose":["Diagnostics","Diagnostic","Diagnóstico","Diagnostica"],
"Erkennung, Schwellen und Messwerte der letzten 10 Erkennungen. Bei Fehlerkennung (z. B. Mühle): Mühle laufen lassen, dann „Bericht laden“ und kopieren.":["Detection, thresholds and readings of the last 10 detections. On a false detection (e.g. grinder): run the grinder, then “Load report” and copy.","Détection, seuils et mesures des 10 dernières détections. En cas de fausse détection (p. ex. moulin) : faire tourner le moulin, puis « Charger le rapport » et copier.","Detección, umbrales y medidas de las 10 últimas detecciones. Si hay una detección errónea (p. ej. molino): hazlo funcionar, luego «Cargar informe» y copiar.","Rilevamento, soglie e misure degli ultimi 10 rilevamenti. In caso di rilevamento errato (es. macinino): fallo funzionare, poi «Carica rapporto» e copia."],
"Bericht laden":["Load report","Charger le rapport","Cargar informe","Carica rapporto"],
"Kopieren":["Copy","Copier","Copiar","Copia"],
"Firmware-Update":["Firmware update","Mise à jour du firmware","Actualización de firmware","Aggiornamento firmware"],
"Nach Update suchen":["Check for update","Rechercher une mise à jour","Buscar actualización","Cerca aggiornamenti"],
"Update installieren":["Install update","Installer la mise à jour","Instalar actualización","Installa aggiornamento"],
"Kommt von GitHub und wird vor der Installation geprüft. Es wird nichts von allein installiert.":["Comes from GitHub and is verified before installation. Nothing is installed on its own.","Provient de GitHub et est vérifiée avant l’installation. Rien n’est installé tout seul.","Viene de GitHub y se verifica antes de instalar. No se instala nada por sí solo.","Arriva da GitHub e viene verificato prima dell’installazione. Nulla viene installato da solo."],
"Version {0} installieren? Das Gerät startet danach neu.":["Install version {0}? The device restarts afterwards.","Installer la version {0} ? L’appareil redémarre ensuite.","¿Instalar la versión {0}? El dispositivo se reinicia después.","Installare la versione {0}? Il dispositivo si riavvia dopo."],
"Installiert:":["Installed:","Installé :","Instalado:","Installato:"],
"Firmware hochladen":["Upload firmware","Envoyer le firmware","Subir firmware","Carica firmware"],
"Datei:":["File:","Fichier :","Archivo:","File:"],
"(nach „Build“ in PlatformIO). Bei Fehlern startet weiter die bisherige Firmware.":["(after “Build” in PlatformIO). On errors the previous firmware keeps running.","(après « Build » dans PlatformIO). En cas d’erreur, l’ancien firmware continue de fonctionner.","(tras «Build» en PlatformIO). Si hay errores, sigue funcionando el firmware anterior.","(dopo «Build» in PlatformIO). In caso di errore resta attivo il firmware precedente."],
"Fehler":["Error","Erreur","Error","Errore"],
"Bereit":["Ready","Prêt","Listo","Pronto"],
"Nichts eingelernt":["Nothing learned","Rien d’appris","Nada aprendido","Niente appreso"],
"Pumpe läuft":["Pump running","Pompe en marche","Bomba en marcha","Pompa in funzione"],
"{0} läuft":["{0} running","{0} en marche","{0} en marcha","{0} in funzione"],
"Kaffee gemahlen":["Coffee ground","Café moulu","Café molido","Caffè macinato"],
"⚠ Speichern fehlgeschlagen – Aufnahmen gehen beim Neustart verloren!":["⚠ Saving failed – recordings will be lost on restart!","⚠ Échec de l’enregistrement – les données apprises seront perdues au redémarrage !","⚠ Error al guardar: ¡las grabaciones se perderán al reiniciar!","⚠ Salvataggio non riuscito – le registrazioni andranno perse al riavvio!"],
"Bezug läuft …":["Shot running …","Extraction en cours …","Extracción en curso …","Erogazione in corso …"],
"(Standard-Erkennung – Teach empfohlen)":[" (default detection – teach recommended)"," (détection par défaut – apprentissage recommandé)"," (detección estándar – se recomienda aprender)"," (rilevamento standard – apprendimento consigliato)"],
"Waage":["Scale","Balance","Báscula","Bilancia"],
"Bezug":["Shot","Extraction","Extracción","Erogazione"],
"Dosis {0} g":["Dose {0} g","Dose {0} g","Dosis {0} g","Dose {0} g"],
"Status":["Status","État","Estado","Stato"],
"Gerät":["Device","Appareil","Dispositivo","Dispositivo"],
"Akku":["Battery","Batterie","Batería","Batteria"],
"Siebträger":["Portafilter","Porte-filtre","Portafiltro","Portafiltro"],
"nicht verwendet":["not used","non utilisé","no usado","non usato"],
"Vibration erkannt":["vibration detected","vibration détectée","vibración detectada","vibrazione rilevata"],
"Ruhe":["Silence","Silence","Silencio","Silenzio"],
"Ruhepegel":["Idle level","Niveau de repos","Nivel de reposo","Livello di riposo"],
"Schwankung":["Fluctuation","Variation","Variación","Oscillazione"],
"Übersteuerung: {0} % der Samples am Anschlag – Verstärkung verringern.":["Clipping: {0} % of samples at full scale – reduce the gain.","Saturation : {0} % des échantillons au maximum – réduire le gain.","Saturación: {0} % de las muestras al máximo; reduce la ganancia.","Saturazione: {0} % dei campioni al massimo – riduci il guadagno."],
"jetzt: {0} ({1} %)":["now: {0} ({1} %)","maintenant : {0} ({1} %)","ahora: {0} ({1} %)","ora: {0} ({1} %)"],
"Standard-Erkennung":["default detection","détection par défaut","detección estándar","rilevamento standard"],
"Teach empfohlen":["teach recommended","apprentissage recommandé","se recomienda aprender","apprendimento consigliato"],
"{0} Aufnahme(n)":["{0} recording(s)","{0} enregistrement(s)","{0} grabación(es)","{0} registrazione/i"],
"Qualität":["Quality","Qualité","Calidad","Qualità"],
"Hintergrund":["Background","Fond","Fondo","Fondo"],
"Pumpe (leise)":["Pump (quiet)","Pompe (faible)","Bomba (suave)","Pompa (debole)"],
"Max. Schwankung":["Max. fluctuation","Variation max.","Variación máx.","Oscillazione max."],
"noch nicht trainiert":["not trained yet","pas encore entraînée","aún sin entrenar","non ancora addestrata"],
"trainiert":["trained","entraînée","entrenada","addestrata"],
"unbekanntes Geräusch":["unknown sound","bruit inconnu","ruido desconocido","rumore sconosciuto"],
"trainiert · Trefferquote {0} %":["trained · accuracy {0} %","entraînée · précision {0} %","entrenada · acierto {0} %","addestrata · precisione {0} %"],
"Klassen":["Classes","Classes","Clases","Classi"],
"Klangbilder":["Sound frames","Empreintes","Muestras","Campioni"],
"Jetzt":["Now","Maintenant","Ahora","Ora"],
"Pumpe noch nicht eingelernt":["Pump not learned yet","Pompe pas encore apprise","Bomba aún no aprendida","Pompa non ancora appresa"],
"Pumpe (und Mühlen/Störgeräusche) einlernen – jede Aufnahme trainiert die KI.":["Teach the pump (and grinders/noises) – every recording trains the AI.","Apprendre la pompe (et moulins/bruits) – chaque enregistrement entraîne l’IA.","Aprende la bomba (y molinos/ruidos): cada grabación entrena la IA.","Insegna la pompa (e macinini/rumori) – ogni registrazione addestra l’IA."],
"Modus":["Mode","Mode","Modo","Modalità"],
"Access-Point":["Access point","Point d’accès","Punto de acceso","Access point"],
"gemerkt":["saved","enregistré","guardada","salvato"],
"Vergessen":["Forget","Oublier","Olvidar","Dimentica"],
"WLAN „{0}“ vergessen?":["Forget Wi-Fi “{0}”?","Oublier le Wi-Fi « {0} » ?","¿Olvidar la Wi-Fi «{0}»?","Dimenticare il Wi-Fi «{0}»?"],
"Aufnahmen":["Recordings","Enregistrements","Grabaciones","Registrazioni"],
"Laden":["Load","Charger","Cargar","Carica"],
"Sichern":["Save","Sauver","Guardar","Salva"],
"Ersetzen":["Replace","Remplacer","Reemplazar","Sostituisci"],
"auf Open Coffee Lab gesichert":["saved on Open Coffee Lab","sauvegardé sur Open Coffee Lab","guardado en Open Coffee Lab","salvato su Open Coffee Lab"],
"noch nicht auf Open Coffee Lab gesichert":["not saved on Open Coffee Lab yet","pas encore sauvegardé sur Open Coffee Lab","aún no guardado en Open Coffee Lab","non ancora salvato su Open Coffee Lab"],
"auf Open Coffee Lab liegen neuere Aufnahmen":["newer recordings on Open Coffee Lab","enregistrements plus récents sur Open Coffee Lab","hay grabaciones más nuevas en Open Coffee Lab","registrazioni più recenti su Open Coffee Lab"],
"auf Open Coffee Lab liegen andere: Welche sollen gelten?":["Open Coffee Lab has different ones: which should apply?","Open Coffee Lab en a d’autres : lesquels garder ?","Open Coffee Lab tiene otras: ¿cuáles valen?","su Open Coffee Lab ce ne sono altre: quali valgono?"],
"eingelernt auf Open Coffee Lab, Wählen lädt es":["learned on Open Coffee Lab, Select loads it","appris sur Open Coffee Lab, Choisir le charge","aprendido en Open Coffee Lab, Elegir lo carga","appreso su Open Coffee Lab, Scegli lo carica"],
"Aufnahmen am Gerät durch die von Open Coffee Lab ersetzen?":["Replace the recordings on the device with those from Open Coffee Lab?","Remplacer les enregistrements de l’appareil par ceux d’Open Coffee Lab ?","¿Reemplazar las grabaciones del dispositivo por las de Open Coffee Lab?","Sostituire le registrazioni del dispositivo con quelle di Open Coffee Lab?"],
"Aufnahmen auf Open Coffee Lab durch die von diesem Gerät ersetzen?":["Replace the recordings on Open Coffee Lab with those from this device?","Remplacer les enregistrements d’Open Coffee Lab par ceux de cet appareil ?","¿Reemplazar las grabaciones de Open Coffee Lab por las de este dispositivo?","Sostituire le registrazioni su Open Coffee Lab con quelle di questo dispositivo?"],
"Alle Plätze sind belegt. Welches Setup soll für „{0}“ vom Gerät? Auf Open Coffee Lab bleibt es.":["All places are in use. Which setup should leave the device for “{0}”? It stays on Open Coffee Lab.","Tous les emplacements sont pris. Quel setup retirer pour « {0} » ? Il reste sur Open Coffee Lab.","Todos los espacios están ocupados. ¿Qué setup sale del dispositivo para «{0}»? En Open Coffee Lab se queda.","Tutti i posti sono occupati. Quale setup togliere per «{0}»? Su Open Coffee Lab resta."],
"„{0}“ vom Gerät nehmen? Seine Aufnahmen sind nicht auf Open Coffee Lab gesichert und gehen verloren.":["Remove “{0}” from the device? Its recordings are not saved on Open Coffee Lab and will be lost.","Retirer « {0} » de l’appareil ? Ses enregistrements ne sont pas sauvegardés sur Open Coffee Lab et seront perdus.","¿Quitar «{0}» del dispositivo? Sus grabaciones no están guardadas en Open Coffee Lab y se perderán.","Togliere «{0}» dal dispositivo? Le sue registrazioni non sono salvate su Open Coffee Lab e andranno perse."],
"„{0}“ vom Gerät nehmen?":["Remove “{0}” from the device?","Retirer « {0} » de l’appareil ?","¿Quitar «{0}» del dispositivo?","Togliere «{0}» dal dispositivo?"],
"Netz":["Network","Réseau","Red","Rete"],
"IP":["IP","IP","IP","IP"],
"✔ Aufnahme OK":["✔ Recording OK","✔ Enregistrement OK","✔ Grabación correcta","✔ Registrazione OK"],
"⚠ Aufnahme mit Einschränkungen":["⚠ Recording with limitations","⚠ Enregistrement avec réserves","⚠ Grabación con limitaciones","⚠ Registrazione con limitazioni"],
"✖ Aufnahme nicht verwendbar":["✖ Recording not usable","✖ Enregistrement inutilisable","✖ Grabación no utilizable","✖ Registrazione non utilizzabile"],
"Hörbar":["Audible","Audible","Audible","Udibile"],
"Abstand (leise)":["Margin (quiet)","Écart (faible)","Margen (suave)","Margine (debole)"],
"Schwankung Hintergr.":["Background fluct.","Variation fond","Variación fondo","Oscill. fondo"],
"Übersteuerung":["Clipping","Saturation","Saturación","Saturazione"],
"Klangbilder für die KI":["Sound frames for the AI","Empreintes pour l’IA","Muestras para la IA","Campioni per l’IA"],
"Bisher als Pumpe erkannt":["Recognised as pump so far","Reconnu comme pompe jusqu’ici","Reconocido como bomba hasta ahora","Riconosciuto come pompa finora"],
"Messwerte":["Readings","Mesures","Medidas","Misure"],
"Längste Pause":["Longest pause","Pause la plus longue","Pausa más larga","Pausa più lunga"],
"Schwankung Pumpe":["Pump fluctuation","Variation pompe","Variación bomba","Oscillazione pompa"],
"Grenze":["limit","limite","límite","limite"],
"→ Ausschaltverz.":["→ off delay","→ délai d’arrêt","→ retardo apag.","→ ritardo spegn."],
"Als neue Mühle speichern":["Save as new grinder","Enregistrer comme nouveau moulin","Guardar como molino nuevo","Salva come nuovo macinino"],
"Mühle speichern":["Save grinder","Enregistrer le moulin","Guardar molino","Salva macinino"],
"Störgeräusch speichern":["Save noise","Enregistrer le bruit","Guardar ruido","Salva rumore"],
"Aufnahmen ersetzen":["Replace recordings","Remplacer les enregistrements","Sustituir grabaciones","Sostituisci registrazioni"],
"Zu „{0}“ hinzufügen":["Add to “{0}”","Ajouter à « {0} »","Añadir a «{0}»","Aggiungi a «{0}»"],
"Zu Störgeräusch {0} hinzufügen":["Add to noise {0}","Ajouter au bruit {0}","Añadir al ruido {0}","Aggiungi al rumore {0}"],
"Ergänzen: z. B. Leerbezug, Rückspülen und normaler Bezug – die KI lernt alle Varianten (je 5 Aufnahmen). Ersetzen: verwirft die bisherigen Pumpen-Aufnahmen.":["Add: e.g. empty shot, backflush and normal shot – the AI learns all variants (5 recordings each). Replace: discards the previous pump recordings.","Compléter : p. ex. extraction à vide, rétrolavage et extraction normale – l’IA apprend toutes les variantes (5 enregistrements chacune). Remplacer : supprime les enregistrements de pompe précédents.","Completar: p. ej. extracción en vacío, retrolavado y extracción normal; la IA aprende todas las variantes (5 grabaciones cada una). Sustituir: descarta las grabaciones de bomba anteriores.","Integra: es. erogazione a vuoto, controlavaggio ed erogazione normale – l’IA impara tutte le varianti (5 registrazioni ciascuna). Sostituisci: scarta le registrazioni della pompa precedenti."],
"Dieselbe Mühle (z. B. anderer Mahlgrad, leer gelaufen)? Dann hinzufügen – sonst als neue Mühle speichern.":["Same grinder (e.g. other grind size, ran empty)? Then add – otherwise save as a new grinder.","Même moulin (p. ex. autre mouture, tourné à vide) ? Alors ajouter – sinon enregistrer un nouveau moulin.","¿Mismo molino (p. ej. otra molienda, en vacío)? Entonces añadir; si no, guardarlo como nuevo.","Stesso macinino (es. altra macinatura, a vuoto)? Allora aggiungi – altrimenti salva come nuovo macinino."],
"Verwerfen":["Discard","Rejeter","Descartar","Scarta"],
"Noch keine Bezüge":["No shots yet","Pas encore d’extraction","Aún no hay extracciones","Ancora nessuna erogazione"],
"Einstellungen gespeichert":["Settings saved","Réglages enregistrés","Ajustes guardados","Impostazioni salvate"],
"Umbenennen":["Rename","Renommer","Renombrar","Rinomina"],
"„{0}“ löschen?":["Delete “{0}”?","Supprimer « {0} » ?","¿Borrar «{0}»?","Eliminare «{0}»?"],
"Name der Mühle:":["Grinder name:","Nom du moulin :","Nombre del molino:","Nome del macinino:"],
"Störgeräusch {0} löschen?":["Delete noise {0}?","Supprimer le bruit {0} ?","¿Borrar el ruido {0}?","Eliminare il rumore {0}?"],
"Alle gelernten Störgeräusche löschen?":["Delete all learned noises?","Supprimer tous les bruits appris ?","¿Borrar todos los ruidos aprendidos?","Eliminare tutti i rumori appresi?"],
"Pumpe: {0} Teach-Aufnahme(n) · Qualität {1}/100":["Pump: {0} teach recording(s) · quality {1}/100","Pompe : {0} enregistrement(s) · qualité {1}/100","Bomba: {0} grabación(es) · calidad {1}/100","Pompa: {0} registrazione/i · qualità {1}/100"],
"{0} Störgeräusch(e)":["{0} noise(s)","{0} bruit(s)","{0} ruido(s)","{0} rumore/i"],
"{0} Mühle(n)":["{0} grinder(s)","{0} moulin(s)","{0} molino(s)","{0} macinino/i"],
"Als Klartext ansehen":["View as plain text","Afficher en texte","Ver como texto","Visualizza come testo"],
"Klartext":["Text","Texte","Texto","Testo"],
"Exportieren (Datei)":["Export (file)","Exporter (fichier)","Exportar (archivo)","Esporta (file)"],
"Neuer Name für Setup {0}:":["New name for setup {0}:","Nouveau nom du setup {0} :","Nuevo nombre del setup {0}:","Nuovo nome del setup {0}:"],
"„{0}“ (Firmware {1}) – was soll übernommen werden?":["“{0}” (firmware {1}) – what should be imported?","« {0} » (firmware {1}) – que faut-il reprendre ?","«{0}» (firmware {1}) – ¿qué se debe importar?","«{0}» (firmware {1}) – cosa importare?"],
"Keine gültige Sicherung":["Not a valid backup","Sauvegarde invalide","Copia no válida","Backup non valido"],
"Bitte eine Sicherung (.json) wählen":["Please choose a backup (.json)","Veuillez choisir une sauvegarde (.json)","Elige una copia (.json)","Scegli un backup (.json)"],
"Nichts ausgewählt":["Nothing selected","Rien de sélectionné","Nada seleccionado","Niente selezionato"],
"In Platz {0} ersetzen: {1}?":["Replace in slot {0}: {1}?","Remplacer dans l’emplacement {0} : {1} ?","¿Sustituir en el espacio {0}: {1}?","Sostituire nello slot {0}: {1}?"],
"Alles andere bleibt unverändert.":["Everything else stays unchanged.","Le reste ne change pas.","Lo demás no cambia.","Il resto non cambia."],
"keine – erste passende Waage":["none – first matching scale","aucune – première balance compatible","ninguna – primera báscula compatible","nessuna – prima bilancia compatibile"],
"Suche läuft …":["Searching …","Recherche …","Buscando …","Ricerca …"],
"verbunden":["connected","connecté","conectado","collegato"],
"gekoppelt":["paired","appairé","emparejado","associato"],
"Koppeln":["Pair","Appairer","Emparejar","Associa"],
"Maschine":["Machine","Machine","Máquina","Macchina"],
"Kaffee":["Coffee","Café","Café","Caffè"],
"Dampf":["Steam","Vapeur","Vapor","Vapore"],
"aus":["off","arrêt","apagado","spento"],
"Wasser leer!":["Water empty!","Plus d’eau !","¡Sin agua!","Acqua finita!"],
"Timer folgt der Maschine":["Timer follows the machine","Le minuteur suit la machine","El temporizador sigue a la máquina","Il timer segue la macchina"],
"Betrieb":["Mode","Fonctionnement","Funcionamiento","Funzionamento"],
"Kaffeekessel":["Coffee boiler","Chaudière café","Caldera de café","Caldaia caffè"],
"Dampfkessel":["Steam boiler","Chaudière vapeur","Caldera de vapor","Caldaia vapore"],
"Wasser":["Water","Eau","Agua","Acqua"],
"leer":["empty","vide","vacío","vuoto"],
"Rückspülen":["Backflush","Rétrolavage","Retrolavado","Controlavaggio"],
"Letzter Bezug":["Last shot","Dernière extraction","Última extracción","Ultima erogazione"],
"Zuletzt":["Last","Dernier","Último","Ultimo"],
"Standby":["Standby","Veille","Reposo","Standby"],
"Token":["Token","Jeton","Token","Token"],
"gespeichert":["saved","enregistré","guardado","salvato"],
"fehlt":["missing","manquant","falta","mancante"],
"Konto":["account","compte","cuenta","account"],
"nicht hinterlegt":["not set","non renseigné","no configurada","non impostato"],
"Passwort abgelehnt":["password rejected","mot de passe refusé","contraseña rechazada","password rifiutata"],
"hinterlegt":["set","renseigné","configurada","impostato"],
"Token wird geholt …":["Fetching token …","Récupération du jeton …","Obteniendo token …","Recupero token …"],
"Rückspülen startet …":["Backflush starting …","Rétrolavage en cours de lancement …","Iniciando retrolavado …","Avvio controlavaggio …"],
"keine – erste passende Maschine":["none – first matching machine","aucune – première machine compatible","ninguna – primera máquina compatible","nessuna – prima macchina compatibile"],
"Zuerst die E-Mail des La-Marzocco-Kontos eintragen":["Enter the La Marzocco account email first","Saisir d’abord l’e-mail du compte La Marzocco","Introduce primero el correo de la cuenta La Marzocco","Inserisci prima l’e-mail dell’account La Marzocco"],
"Zuerst das Passwort eintragen":["Enter the password first","Saisir d’abord le mot de passe","Introduce primero la contraseña","Inserisci prima la password"],
"Rückspülen starten? Danach Blindsieb mit Reiniger einsetzen und den Hebel betätigen.":["Start backflush? Then insert the blind basket with cleaner and operate the lever.","Lancer le rétrolavage ? Ensuite insérer le filtre aveugle avec nettoyant et actionner le levier.","¿Iniciar retrolavado? Después coloca el filtro ciego con limpiador y acciona la palanca.","Avviare il controlavaggio? Poi inserisci il filtro cieco con detergente e aziona la leva."],
"Maschine in den Standby schalten?":["Put the machine into standby?","Mettre la machine en veille ?","¿Poner la máquina en reposo?","Mettere la macchina in standby?"],
"Bericht kopiert":["Report copied","Rapport copié","Informe copiado","Rapporto copiato"],
"Bitte zuerst firmware.bin auswählen":["Please choose firmware.bin first","Veuillez d’abord choisir firmware.bin","Elige primero firmware.bin","Scegli prima firmware.bin"],
"Nur .bin-Dateien":["Only .bin files","Fichiers .bin uniquement","Solo archivos .bin","Solo file .bin"],
"Firmware „{0}“ ({1} kB) installieren?":["Install firmware “{0}” ({1} kB)?","Installer le firmware « {0} » ({1} ko) ?","¿Instalar el firmware «{0}» ({1} kB)?","Installare il firmware «{0}» ({1} kB)?"],
"Update erfolgreich – Gerät startet neu":["Update successful – device restarting","Mise à jour réussie – redémarrage de l’appareil","Actualización correcta – el dispositivo se reinicia","Aggiornamento riuscito – il dispositivo si riavvia"],
"Upload fehlgeschlagen":["Upload failed","Échec de l’envoi","Error al subir","Caricamento non riuscito"],
"WLAN-Daten speichern und Gerät neu starten?":["Save Wi-Fi data and restart the device?","Enregistrer le Wi-Fi et redémarrer l’appareil ?","¿Guardar el Wi-Fi y reiniciar el dispositivo?","Salvare il Wi-Fi e riavviare il dispositivo?"],
"Sprache":["Language","Langue","Idioma","Lingua"],
"Mehr laden":["Load more", "Charger plus", "Cargar más", "Carica altre"],
"Alle als CSV":["All as CSV", "Tout en CSV", "Todo como CSV", "Tutte in CSV"],
"{0} Bezüge auf der SD-Karte – antippen für die Brühkurve":["{0} shots on the SD card – tap for the brew curve", "{0} extractions sur la carte SD – toucher pour la courbe", "{0} extracciones en la tarjeta SD – toca para ver la curva", "{0} erogazioni sulla scheda SD – tocca per la curva"],
"Bezugszeit":["Shot time", "Durée d’extraction", "Tiempo de extracción", "Tempo di erogazione"],
"Dosis":["Dose", "Dose", "Dosis", "Dose"],
"Ertrag":["Yield", "Rendement", "Rendimiento", "Resa"],
"Verhältnis":["Ratio", "Ratio", "Proporción", "Rapporto"],
"Zeit von":["Time from", "Temps de", "Tiempo de", "Tempo da"],
"Keine Brühkurve (ohne Waage)":["No brew curve (no scale)", "Pas de courbe (sans balance)", "Sin curva (sin báscula)", "Nessuna curva (senza bilancia)"],
"Bezug löschen":["Delete shot", "Supprimer l’extraction", "Borrar extracción", "Elimina erogazione"],
"Bezug vom {0} von der SD-Karte löschen? Das lässt sich nicht rückgängig machen.":["Delete the shot of {0} from the SD card? This cannot be undone.", "Supprimer l’extraction du {0} de la carte SD ? Action irréversible.", "¿Borrar la extracción del {0} de la tarjeta SD? No se puede deshacer.", "Eliminare l’erogazione del {0} dalla scheda SD? L’operazione è irreversibile."],
"Kurve als CSV":["Curve as CSV", "Courbe en CSV", "Curva como CSV", "Curva in CSV"],
"Schließen":["Close", "Fermer", "Cerrar", "Chiudi"],
"tariere …":["taring …", "tarage …", "tarando …", "taratura …"],
"Zubereitung":["Brew method", "Préparation", "Preparación", "Preparazione"],
"Filterkaffee":["Pour-over", "Café filtre", "Café de filtro", "Caffè filtro"],
"Signaltöne":["Sounds", "Signaux sonores", "Sonidos", "Suoni"],
"leise":["quiet", "faible", "bajo", "basso"],
"laut":["loud", "fort", "alto", "alto"],
"Ziel erreicht, Zeit um, fertig":["target reached, time up, done", "objectif atteint, temps écoulé, terminé", "objetivo, tiempo, listo", "obiettivo, tempo scaduto, fatto"],
"Beim geführten Brühen gibt es nichts einzulernen.":["Guided brewing needs no teaching.", "Rien à apprendre pour la préparation guidée.", "La preparación guiada no necesita aprendizaje.", "La preparazione guidata non richiede apprendimento."],
"Laufenden Kaffee verwerfen?":["Discard the current brew?", "Annuler le café en cours ?", "¿Descartar el café en curso?", "Scartare il caffè in corso?"],
"vom Setup auf Open Coffee Lab":["from the setup on Open Coffee Lab", "selon le setup sur Open Coffee Lab", "del setup en Open Coffee Lab", "dal setup su Open Coffee Lab"],
"Bezug wird erkannt":["shots are detected", "extraction détectée", "se detecta la extracción", "erogazione rilevata"],
"geführt mit der Waage, ohne Erkennung":["guided with the scale, no detection", "guidé avec la balance, sans détection", "guiado con la báscula, sin detección", "guidato con la bilancia, senza rilevamento"],
"geführt nur nach Zeit, ohne Waage":["guided by time only, no scale", "guidé au temps seul, sans balance", "guiado solo por tiempo, sin báscula", "guidato solo a tempo, senza bilancia"],
"Nicht auf der Waage pressen":["Do not press on the scale", "Ne pas presser sur la balance", "No presiones sobre la báscula", "Non premere sulla bilancia"],
"gesamt {0}":["total {0}", "total {0}", "total {0}", "totale {0}"],
"Blooming":["Bloom", "Préinfusion", "Preinfusión", "Preinfusione"],
"Blooming-Zeit":["Bloom time", "Durée de préinfusion", "Tiempo de preinfusión", "Tempo di preinfusione"],
"Güsse":["Pours", "Versements", "Vertidos", "Versate"],
"Gesamtzeit":["Total time", "Temps total", "Tiempo total", "Tempo totale"],
"Pressen":["Press", "Presser", "Presionar", "Premere"],
"Rezept":["Recipe", "Recette", "Receta", "Ricetta"],
"aus dem Brühprofil":["from the brew profile", "du profil", "del perfil", "dal profilo"],
"Güsse nach dem gespeicherten Ablauf":["pours follow the saved steps", "versements selon les étapes enregistrées", "vertidos según los pasos guardados", "versate secondo le fasi salvate"],
"Güsse ohne Blooming, 0 = ohne Angabe":["pours without the bloom, 0 = not set", "versements sans la préinfusion, 0 = non défini", "vertidos sin la preinfusión, 0 = sin indicar", "versate senza la preinfusione, 0 = non indicato"],
"Rezept speichern":["Save recipe", "Enregistrer la recette", "Guardar receta", "Salva ricetta"],
"Gießgeschwindigkeit":["Pour rate", "Vitesse de versement", "Velocidad de vertido", "Velocità di versata"],
"letzter Guss {0} g/s":["last pour {0} g/s", "dernier versement {0} g/s", "último vertido {0} g/s", "ultima versata {0} g/s"]}/*TX*/;
const norm = s => s.replace(/\s+/g, ' ').trim();
function t(de, ...args) {
  const i = LANGS.indexOf(LANG) - 1;
  const row = i >= 0 ? TX[norm(de)] : null;
  let out = row && row[i] ? row[i] : de;
  args.forEach((a, k) => { out = out.split('{' + k + '}').join(a); });
  return out;
}
const kvs = (label, value) => `<span>${t(label)}: <b>${value}</b></span>`;
/** Feste Texte des HTML (Textknoten, placeholder, title) in die aktuelle Sprache. */
function translateStatic() {
  const walk = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
  for (let n; (n = walk.nextNode());) {
    if (n.parentNode.closest('script,style,#history,#guideBox,#recipeBox,#kindInfo,#sdTable,#sdDetail,#sdInfo,#slotTable,#partsList,#scFound,#maFound')) continue;
    if (n._de === undefined) {
      const k = norm(n.nodeValue);
      if (!k || !TX[k]) continue;
      n._de = n.nodeValue;
    }
    const lead = n._de.match(/^\s*/)[0], tail = n._de.match(/\s*$/)[0];
    n.nodeValue = lead + t(norm(n._de)) + tail;
  }
  document.querySelectorAll('[placeholder],[title]').forEach(el => {
    for (const a of ['placeholder', 'title']) {
      if (!el.hasAttribute(a)) continue;
      const key = '_de_' + a;
      if (el[key] === undefined) el[key] = el.getAttribute(a);
      el.setAttribute(a, t(el[key]));
    }
  });
}
function setPageLang(l) {
  LANG = LANGS.includes(l) ? l : 'de';
  document.documentElement.lang = LANG;
  $('langSel').value = LANG;
  translateStatic();
  partsKey = foundKey = maFoundKey = '';  // Listen neu aufbauen
  loadProfiles();
  renderSd();
  if (sdSelFile) showSdShot(sdShots.findIndex(e => e.file === sdSelFile));
}
function changeLang(l) {
  post('/api/lang', { lang: l });
  setPageLang(l);
}
let settingsLoaded = false;
let profileValid = false;
let teachMode = 'pump';
let profileDefault = true;
let grinderNames = [];  // gelernte Mühlen
let maxGrinders = 3;    // vom Gerät (profile.maxGrinders)
let lastSlot = -1;
let micLoaded = false;
let displayLoaded = false;
let scaleLoaded = false;
let pfDirty = false;  // Siebträgergewicht im Feld von Hand geändert (noch nicht übernommen)
// Große Anzeige: 'auto' | 'timer' | 'weight'
let bigView = 'auto', bigLastDose = false, bigLastRunning = false;
let bigShowsWeight = false, weightKnown = false;
let scaleNoticeSeq = -1;
function toggleBigView() {
  if (!weightKnown) return;
  bigView = bigShowsWeight ? 'timer' : 'weight';
  poll();  // sofort neu zeichnen
}
let vibLoaded = false;
let machineLoaded = false, machineFilled = false, lastMachine = {}, maFoundKey = '';
let lastOk = Date.now();

// --- Hilfsfunktionen -------------------------------------------------------
function toast(msg) {
  const t = $('toast'); t.textContent = msg; t.classList.add('show');
  clearTimeout(t._h); t._h = setTimeout(() => t.classList.remove('show'), 2500);
}
async function post(url, body) {
  try {
    const r = await fetch(url, { method: 'POST', headers: { 'Content-Type': 'application/json' },
                                 body: body ? JSON.stringify(body) : '{}' });
    const j = await r.json();
    if (j.message) toast(j.message);
    poll();
    return j;
  } catch (e) { toast(t('Fehler') + ': ' + e); }
}
const fmtSec = ms => (ms / 1000).toFixed(1);
// Geführtes Brühen: Zeiten als m:ss, das Gewicht ist das aufgegossene Wasser
let brewKind = 'espresso', guideNow = null, recipeKey = '';
const KINDS = { espresso: 'Espresso', filter: 'Filterkaffee', aeropress: 'AeroPress' };
const isGuided = k => k === 'filter' || k === 'aeropress';
const fmtClock = (ms, up) => { const s = Math[up ? 'ceil' : 'floor'](ms / 1000); return Math.floor(s / 60) + ':' + String(s % 60).padStart(2, '0'); };
const fmtShot = (sec, kind) => sec === undefined ? '? s' : isGuided(kind) ? fmtClock(Math.round(sec) * 1000) : sec.toFixed(1) + ' s';
const esc = s => String(s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

/** Balken setzen: value/threshold jeweils 0..1 */
function setBar(id, value, threshold, active) {
  const el = $(id);
  el.querySelector('i').style.width = Math.max(0, Math.min(1, value)) * 100 + '%';
  const m = el.querySelector('b');
  if (threshold == null) m.style.display = 'none';
  else { m.style.display = ''; m.style.left = Math.min(1, threshold) * 100 + '%'; }
  el.classList.toggle('active', !!active);
}

// --- Geführtes Brühen ------------------------------------------------------
const brewSetup = async body => { const j = await post('/api/brew/setup', body); recipeKey = ''; return j; };
function guidePress() { if (guideNow) post('/api/brew/button', { button: guideNow.buttonId }); }
function resetTimer() {
  if (guideNow && guideNow.brewing && !confirm(t('Laufenden Kaffee verwerfen?'))) return;
  post('/api/timer/reset');
}
function renderGuide(s) {
  const g = guideNow = s.guide || null, timed = s.kind === 'aeropress';
  if (s.kind !== brewKind) { brewKind = s.kind; loadProfiles(); }
  $('timerCard').classList.toggle('guided', !!g);
  $('guideBox').classList.toggle('hidden', !g);
  // Reiter "Kaffee": Art, Töne, Rezept
  if (document.activeElement !== $('kindSel')) $('kindSel').value = s.kind;
  $('kindSel').disabled = s.kindFixed;
  $('kindInfo').textContent = s.kindFixed ? t('vom Setup auf Open Coffee Lab') : t({ espresso: 'Bezug wird erkannt', filter: 'geführt mit der Waage, ohne Erkennung', aeropress: 'geführt nur nach Zeit, ohne Waage' }[s.kind]);
  $('soundRow').classList.toggle('hidden', !g);
  $('noTeach').classList.toggle('hidden', !g);
  renderRecipe(s);
  if (!g) return;
  if (document.activeElement !== $('soundSel')) $('soundSel').value = g.sound;
  $('guideText').textContent = g.text;
  $('guideText').classList.toggle('act', g.act);
  $('guideBtn').textContent = g.button;
  const w = s.scale.weight, scaleOn = !timed && w !== undefined, left = timed && g.brewing && g.waitMs;
  const clock = `<span>${left ? fmtClock(g.waitMs, true) : fmtClock(g.ms)}</span>`;
  $('guideNums').innerHTML = g.dosing && scaleOn ? `<span>${w.toFixed(1)}<small> g</small></span>`
    : !timed && (g.water !== undefined || (scaleOn && !g.done)) ? `<span>${Math.max(0, g.water || 0).toFixed(0)}<small> g</small></span>` + clock : clock;
  // Fortschritt nach Wasser, sonst nach Zeit; Marken = Ziele der Güsse
  const waterG = g.plan.length ? g.plan[g.plan.length - 1][1] : 0;
  const byWater = !timed && (g.brewing || g.done) && g.water !== undefined && waterG > 0, full = byWater ? waterG : g.totalMs;
  const pos = v => Math.max(0, Math.min(100, 100 * v / full)).toFixed(1);
  $('guideBar').classList.toggle('hidden', !full || (g.dosing && !timed));
  $('guideBar').innerHTML = full ? `<i style="width:${pos(byWater ? g.water : g.ms)}%"></i>` +
    g.plan.map(p => pos(byWater ? p[1] : p[0])).filter(v => v > 1 && v < 99).map(v => `<b style="left:${v}%"></b>`).join('') : '';
  const rate = s.scale.flow === undefined ? 0 : g.flowing ? s.scale.flow : 0, goal = g.recipe.rate;
  $('guidePace').textContent = !g.brewing || !byWater ? '' : g.pouring ? rate.toFixed(1) + ' g/s' + (g.paceText ? ' · ' + g.paceText : goal ? ' · ' + t('Ziel') + ' ' + goal.toFixed(1) : '')
    : g.lastGs !== undefined ? t('letzter Guss {0} g/s', g.lastGs.toFixed(1)) : '';
  $('guidePace').style.color = g.pace === 'good' ? 'var(--ok)' : g.pace ? 'var(--warn)' : '';
  $('guideInfo').textContent = [
    !timed && w === undefined ? t('Waage') + ' ' + s.scale.state : '',
    timed && !g.done && !g.brewing ? t('Nicht auf der Waage pressen') : '',
    g.dose !== undefined ? t('Dosis {0} g', g.dose.toFixed(1)) : '',
    g.done && g.dose && g.water !== undefined ? '1:' + (g.water / g.dose).toFixed(1) : '',
    timed ? (g.totalMs ? t('gesamt {0}', fmtClock(g.totalMs)) : '') : waterG ? t('gesamt {0}', Math.round(waterG) + ' g') : ''].filter(Boolean).join(' · ');
}
/** Felder des Rezepts: Schlüssel, Beschriftung, Einheit, min, max, Schritt */
const recipeFields = (r, timed) => [['dose', 'Kaffee', 'g', 3, 100, 0.1], ['water', 'Wasser', 'g', 20, 2000, 0.1],
  ...(r.planned ? [] : [['bloom', 'Blooming', 'g', 0, 1000, 0.1], ['bloomTime', 'Blooming-Zeit', 's', 0, 300, 1], ['pours', 'Güsse', '', 1, 9, 1]]),
  ...(timed ? [] : [['rate', 'Gießgeschwindigkeit', 'g/s', 0, 20, 0.1]]), ['total', 'Gesamtzeit', 's', 0, 1140, 1], ...(timed ? [['press', 'Pressen', 's', 0, 300, 1]] : [])];
function renderRecipe(s) {
  const g = s.guide, box = $('recipeBox');
  box.classList.toggle('hidden', !g);
  if (!g) { recipeKey = ''; return; }
  const key = JSON.stringify([g.recipe, s.kind, s.recipeFixed, LANG]);
  if (key === recipeKey) return;  // Eingaben bleiben stehen, bis sich am Gerät etwas ändert
  recipeKey = key;
  const r = g.recipe, fixed = s.recipeFixed;
  box.innerHTML = `<b>${t('Rezept')}</b> <small style="color:var(--muted)">${t(fixed ? 'aus dem Brühprofil' : r.planned ? 'Güsse nach dem gespeicherten Ablauf' : 'Güsse ohne Blooming, 0 = ohne Angabe')}</small><div class="recipe" style="margin:10px 0">` +
    recipeFields(r, s.kind === 'aeropress').map(([k, name, unit, min, max, step]) => `<label>${t(name)}${unit ? ' (' + unit + ')' : ''}<input type="number" id="rec_${k}" min="${min}" max="${max}" step="${step}" value="${Number(r[k].toFixed(1))}" required ${fixed ? 'disabled' : ''}></label>`).join('') +
    `</div>` + (fixed ? '' : `<div class="row"><button class="primary">${t('Rezept speichern')}</button></div>`);
}
function saveRecipe() {
  const recipe = {};
  document.querySelectorAll('#recipeBox input').forEach(e => { recipe[e.id.slice(4)] = Number(e.value); });
  brewSetup({ recipe });
}

// --- Darstellung -----------------------------------------------------------
function render(s) {
  profileValid = s.profile.valid;
  profileDefault = s.profile.isDefault;
  grinderNames = s.profile.grinders || [];
  maxGrinders = s.profile.maxGrinders || maxGrinders;
  // Status-Pille
  const st = $('status');
  if (s.lang && s.lang !== LANG) setPageLang(s.lang);
  let txt = t('Bereit'), on = false;
  if (s.teach.phase !== 'idle') txt = 'Teach';
  else if (s.guide) { on = s.guide.brewing; txt = on ? t('{0} läuft', t(KINDS[s.kind])) : t(KINDS[s.kind]); }
  else if (!s.profile.valid) txt = t('Nichts eingelernt');
  else if (s.pumpOn) { txt = t('Pumpe läuft'); on = true; }
  else if (s.live.grinderOn) txt = t('{0} läuft', s.live.grinderName || t('Mühle'));
  if (s.live.grindMs && !s.guide && !s.running && !s.pumpOn && s.teach.phase === 'idle') txt += ' · ' + (s.live.grinderOn ? fmtSec(s.live.grindMs) + ' s' : t('{0} s gemahlen', fmtSec(s.live.grindMs)));
  // Störgeräusche ändern die Anzeige nicht (bleibt "Bereit")
  st.textContent = txt; st.classList.toggle('on', on);

  // Akku (Farbe wie am Display: grün > 50 %, gelb > 20 %, sonst rot)
  const b = s.battery || { level: -1 };
  const bEl = $('battery');
  bEl.textContent = (b.charging ? '⚡ ' : '🔋 ') + (b.level >= 0 ? b.level + ' %' : '–');
  bEl.style.color = b.level < 0 ? 'var(--muted)' : b.level > 50 ? 'var(--ok)' : b.level > 20 ? 'var(--warn)' : 'var(--err)';

  // Timer
  // Große Anzeige wie am Display: automatisch beim Mahlen der gemahlene Kaffee, sonst
  // der Timer; Klick schaltet um, Beginn/Ende von Mahlen oder Bezug -> wieder Automatik.
  const tEl = $('timer');
  if (s.scale.noticeSeq !== undefined) {  // Hinweis der Waage (nicht tariert, Siebträger gespeichert …)
    if (scaleNoticeSeq >= 0 && s.scale.noticeSeq !== scaleNoticeSeq && s.scale.notice) toast(s.scale.notice);
    scaleNoticeSeq = s.scale.noticeSeq;
  }
  if (s.scale.doseMode !== bigLastDose || s.running !== bigLastRunning) {
    bigView = 'auto';
    bigLastDose = s.scale.doseMode;
    bigLastRunning = s.running;
  }
  weightKnown = s.scale.enabled && s.scale.weight !== undefined;
  const autoWeight = s.scale.doseMode && !s.running;
  bigShowsWeight = weightKnown && (bigView === 'weight' || (bigView === 'auto' && autoWeight));
  tEl.innerHTML = bigShowsWeight && s.scale.doseMode && s.scale.tarePending
    ? `<small>${t('tariere …')}</small>`  // Waage hat die Dosier-Tara noch nicht ausgeführt
    : bigShowsWeight
    ? s.scale.weight.toFixed(1) + `<small>g${s.scale.doseMode ? ' ' + t('Kaffee gemahlen') : ''}</small>`
    : fmtSec(s.timerMs) + '<small>s</small>';
  tEl.classList.toggle('running', s.running);
  tEl.classList.toggle('dose', bigShowsWeight);
  tEl.style.cursor = weightKnown ? 'pointer' : '';
  $('hint').textContent = !s.profile.saveOk ? t('⚠ Speichern fehlgeschlagen – Aufnahmen gehen beim Neustart verloren!')
                        : s.running && !s.guide ? t('Bezug läuft …') : '';
  renderGuide(s);
  renderSetupLine(s);
  if (s.profile.slot !== lastSlot) { lastSlot = s.profile.slot; settingsLoaded = false; loadProfiles(); }

  // Waage
  const sc = s.scale;
  $('weightLine').classList.toggle('hidden', !sc.enabled);
  // Steht das Gewicht groß oben, zeigt diese Zeile stattdessen die Zeit.
  $('weight').textContent = sc.weight === undefined ? t('Waage') + ' ' + sc.state
    : bigShowsWeight ? (sc.doseMode && !s.running ? t('Kaffee gemahlen') + ' · ' + t('Bezug') + ' ' : '') + fmtSec(s.timerMs) + ' s'
    : (sc.doseMode ? t('Kaffee gemahlen') + ' ' : '') + sc.weight.toFixed(1) + ' g';
  $('flow').textContent = sc.weight !== undefined && s.running ? sc.flow.toFixed(1) + ' g/s'
    : sc.dose !== undefined ? t('Dosis {0} g', sc.dose.toFixed(1)) : '';
  renderScaleBinding(sc);
  $('scaleInfo').innerHTML = kvs('Status', esc(sc.state)) +
    (sc.connected ? kvs('Gerät', `${esc(sc.name)}</b> (${esc(sc.model)})<b>`) +
                    kvs('Akku', sc.battery >= 0 ? sc.battery + ' %' : '–') : '') +
    kvs('Siebträger', sc.portafilterG.toFixed(1) + ' g');
  if (!scaleLoaded) {
    $('scEnabled').checked = sc.enabled; $('scAutoTare').checked = sc.autoTare; $('scSyncTimer').checked = sc.syncTimer;
    $('scGrindTare').checked = sc.grindTare;
    scaleLoaded = true;
  }
  // Siebträgergewicht: Änderungen am Gerät (Taste, WIEGEN) übernehmen – außer der
  // Wert wird gerade hier eingetippt
  if (!pfDirty && document.activeElement !== $('scPortafilter')) $('scPortafilter').value = sc.portafilterG.toFixed(1);

  renderMachine(s.machine);
  renderBrewdb(s.brewdb, s.sd);

  // Vibration
  const v = s.vibration;
  $('vibCard').classList.toggle('hidden', !v.available);
  if (v.available) {
    const over = v.levelDb - v.baselineDb;
    setBar('vibBar', over / (2 * v.thresholdDb), 0.5, v.active);
    $('vibTxt').textContent = (over >= 0 ? '+' : '') + over.toFixed(1) + ' dB';
    $('vibInfo').innerHTML = kvs('Status', t(v.mode === 0 ? 'nicht verwendet' : v.active ? 'Vibration erkannt' : 'Ruhe')) +
      kvs('Pegel', v.levelDb.toFixed(1) + ' dB') + kvs('Ruhepegel', v.baselineDb.toFixed(1) + ' dB') +
      kvs('Schwankung', v.steadiness >= 20 ? '–' : '±' + v.steadiness.toFixed(1) + ' dB');
    if (!vibLoaded) { $('vibMode').value = v.mode; $('vibTh').value = v.thresholdDb; updateVibLabel(); vibLoaded = true; }
  }

  // Mikrofon
  if (!micLoaded) { $('micGain').value = s.mic.gain; updateGainLabel(); micLoaded = true; }
  if (!displayLoaded && s.display) { $('screenOff').value = s.display.offMin; displayLoaded = true; }
  $('clipWarn').textContent = s.mic.clip > 0.001
    ? t('Übersteuerung: {0} % der Samples am Anschlag – Verstärkung verringern.', (s.mic.clip * 100).toFixed(1)) : '';

  // Live-Messwerte (Schwellen aus den Einstellungen)
  const lv = s.live, set = s.settings;
  setBar('lvlBar', lv.levelRatio, set.levelThreshold, lv.levelRatio >= set.levelThreshold);
  $('lvlTxt').textContent = lv.rmsDb.toFixed(1) + ' dBFS';
  // Schwankung 0..6 dB; grün, solange unter der gelernten Grenze
  const sTh = s.profile.steadyThreshold || 3;
  setBar('stdBar', Math.min(lv.steadiness, 6) / 6, sTh / 6, lv.steadiness <= sTh);
  $('stdTxt').textContent = lv.steadiness >= 20 ? '–' : '±' + lv.steadiness.toFixed(1) + ' dB';
  // KI: Wahrscheinlichkeit "Pumpe", Marke = Schwelle; Text = was gerade erkannt wird
  const c = s.classifier || {};
  $('clsMeter').classList.toggle('hidden', !(c.ready && c.pumpKnown));
  if (c.kind) {
    setBar('clsBar', c.pump, c.minProb, c.pump >= c.minProb);
    $('clsTxt').textContent = `${Math.round(c.pump * 100)} %  ·  ` + t('jetzt: {0} ({1} %)', clsName(c), Math.round(c.prob * 100));
  }
  document.querySelectorAll('.teachStart').forEach(b => {
    const m = b.dataset.mode;
    b.disabled = s.teach.phase !== 'idle' || !!s.guide;
  });

  renderTeach(s.teach);
  // Eine Liste: von der SD-Karte, wenn eine steckt, sonst die seit dem Start gemerkten Bezüge
  const onSd = !!(s.sd && s.sd.available);
  $('sdCard').classList.toggle('hidden', !onSd);
  $('historyCard').classList.toggle('hidden', onSd);
  if (!onSd) { sdKey = ''; renderHistory(s.history); }
  else {
    if (String(s.sd.rev) !== sdKey) { sdKey = String(s.sd.rev); loadSd(false); }  // Karte gesteckt oder neuer Bezug
    const k = JSON.stringify(s.history);
    if (k !== ramKey) { ramKey = k; ramShots = s.history; renderSd(); }
  }

  // Erkennung / Netzwerk
  const p = s.profile;
  $('profileInfo').innerHTML = (p.setup ? kvs('Setup', esc(p.name)) : '') + (p.isDefault
    ? kvs('Pumpe', t('Standard-Erkennung')) + '<span>' + t('Teach empfohlen') + '</span>'
    : kvs('Pumpe', t('{0} Aufnahme(n)', p.recordings)) +
      kvs('Qualität', p.quality.toFixed(0) + '/100') +
      kvs('Hintergrund', p.bgDb.toFixed(1) + ' dB') + kvs('Pumpe (leise)', p.pumpDb.toFixed(1) + ' dB') +
      kvs('Max. Schwankung', '±' + p.steadyThreshold.toFixed(1) + ' dB') +
      kvs('Störgeräusche', p.noiseCount));
  $('noiseClearBtn').disabled = !p.noiseCount;
  renderParts(p);
  // KI-Erkennung
  $('clsState').textContent = !c.ready ? t('noch nicht trainiert') : c.accuracy == null ? t('trainiert') : t('trainiert · Trefferquote {0} %', (c.accuracy * 100).toFixed(0));
  $('clsInfo').innerHTML = c.ready
    ? kvs('Klassen', c.classes) + kvs('Klangbilder', c.frames) +
      (c.kind ? kvs('Jetzt', `${esc(clsName(c))} (${(c.prob * 100).toFixed(0)} %)`) : '') +
      (c.pumpKnown ? '' : '<span>' + t('Pumpe noch nicht eingelernt') + '</span>')
    : '<span>' + t('Pumpe (und Mühlen/Störgeräusche) einlernen – jede Aufnahme trainiert die KI.') + '</span>';
  $('netInfo').innerHTML = kvs('Modus', t(s.net.ap ? 'Access-Point' : 'WLAN')) +
    kvs('Netz', esc(s.net.name)) + kvs('IP', esc(s.net.ip));
  const nets = JSON.stringify([s.net.known, LANG]);
  if (nets !== netKnownKey) {
    netKnownKey = nets;
    netKnown = s.net.known || [];
    $('netKnown').innerHTML = netKnown.map((n, i) => `<tr><td>${esc(n)}<small>${t('gemerkt')}</small></td><td><button onclick="forgetWifi(${i})">${t('Vergessen')}</button></td></tr>`).join('');
  }

  $('fwVersion').textContent = s.firmware || '–';
  $('upState').textContent = s.update.state;
  $('upNotes').textContent = s.update.notes || '';
  $('upNotes').classList.toggle('hidden', !s.update.notes);
  $('upCheck').disabled = $('upInstall').disabled = s.update.busy;
  $('upInstall').classList.toggle('hidden', !s.update.version);
  updateVersion = s.update.version;
  if (!settingsLoaded) { loadSettings(set); settingsLoaded = true; }
}

function renderTeach(tm) {
  const card = $('teachCard');
  card.classList.toggle('hidden', tm.phase === 'idle');
  if (tm.phase === 'idle') return;
  teachMode = tm.mode;
  const noise = tm.mode === 'noise' || tm.mode === 'grinder';
  $('teachTitle').textContent = t('Teach-Modus') + ': ' + t({ pump: 'Pumpe', noise: 'Störgeräusch', grinder: 'Mühle' }[tm.mode]);

  $('teachInstr').textContent = tm.instruction +
    (tm.phase === 'recordPump' ? `  (${(tm.recordedMs / 1000).toFixed(1)} s)` : '');
  $('teachProg').style.width = (tm.progress * 100) + '%';

  // Pegelanzeige -90..0 dBFS, Markierung = Hintergrund + 6 dB (Auslöseschwelle)
  const norm = db => (db + 90) / 90;
  const showBg = tm.phase === 'waitPump' || tm.phase === 'recordPump';
  setBar('teachLvl', norm(tm.liveDb), showBg ? norm(tm.bgDb + 6) : null, showBg && tm.liveDb > tm.bgDb + 6);
  $('teachLvlTxt').textContent = tm.liveDb.toFixed(1) + ' dBFS' + (showBg ? ' (' + t('Hintergrund') + ' ' + tm.bgDb.toFixed(1) + ')' : '');

  const done = tm.phase === 'done';
  const res = $('teachResult');
  if (done && tm.result) {
    const r = tm.result;
    const title = t({ ok: '✔ Aufnahme OK', warning: '⚠ Aufnahme mit Einschränkungen', error: '✖ Aufnahme nicht verwendbar' }[r.quality]);
    const head = `<div class="result ${r.quality}"><h3>${title} – ${r.score}/100</h3>` +
      `<ul>${r.messages.map(m => '<li>' + esc(m) + '</li>').join('')}</ul>`;
    const kv = kvs;
    const common = kv('Hörbar', r.activeSeconds.toFixed(1) + ' s') + kv('Abstand (leise)', r.snrDb.toFixed(1) + ' dB') +
      kv('Schwankung Hintergr.', '±' + r.bgStdDb.toFixed(1) + ' dB') + kv('Übersteuerung', (r.clip * 100).toFixed(2) + ' %') +
      kv('Klangbilder für die KI', r.trainFrames) +
      (r.clsReady ? kv('Bisher als Pumpe erkannt', (r.clsAsPump * 100).toFixed(0) + ' %') : '');
    res.innerHTML = head + `<details style="margin-top:8px"><summary>${t('Messwerte')}</summary><div class="kv" style="margin-top:6px">` +
      common + (noise ? '' :
        kv('Längste Pause', (r.longestPauseMs / 1000).toFixed(1) + ' s') +
        kv('Schwankung Pumpe', '±' + r.pumpSteadiness.toFixed(1) + ' dB (' + t('Grenze') + ' ' + r.steadyThreshold.toFixed(1) + ')') +
        kv('→ Ausschaltverz.', r.suggestedOffDelayMs + ' ms')) +
      `</div></details></div>`;
  } else {
    res.innerHTML = '';
  }
  const usable = done && tm.result && tm.result.quality !== 'error';
  $('finishBtn').classList.toggle('hidden', tm.phase !== 'recordPump');
  const grinderMode = tm.mode === 'grinder';
  const grindersFull = grinderNames.length >= maxGrinders;
  $('saveBtn').classList.toggle('hidden', !usable || (grinderMode && grindersFull));
  $('saveBtn').textContent = t(grinderMode ? (grinderNames.length ? 'Als neue Mühle speichern' : 'Mühle speichern')
    : noise ? 'Störgeräusch speichern' : (profileValid ? 'Aufnahmen ersetzen' : 'Aufnahme speichern'));
  const pumpAdd = usable && profileValid && !profileDefault && tm.mode === 'pump';
  const match = tm.result && tm.result.grinderMatch >= 0 ? grinderNames[tm.result.grinderMatch] : null;
  const grinderAdd = usable && grinderMode && !!match;
  const noiseIdx = tm.result && tm.result.noiseMatch >= 0 ? tm.result.noiseMatch : -1;
  const noiseAdd = usable && tm.mode === 'noise' && noiseIdx >= 0;
  $('addBtn').classList.toggle('hidden', !(pumpAdd || grinderAdd || noiseAdd));
  $('addBtn').textContent = grinderMode ? t('Zu „{0}“ hinzufügen', match)
    : noiseAdd ? t('Zu Störgeräusch {0} hinzufügen', noiseIdx + 1) : t('Aufnahme ergänzen');
  $('teachHint').textContent = pumpAdd
    ? t('Ergänzen: z. B. Leerbezug, Rückspülen und normaler Bezug – die KI lernt alle Varianten (je 5 Aufnahmen). Ersetzen: verwirft die bisherigen Pumpen-Aufnahmen.')
    : grinderAdd ? t('Dieselbe Mühle (z. B. anderer Mahlgrad, leer gelaufen)? Dann hinzufügen – sonst als neue Mühle speichern.')
    : '';
  $('retryBtn').classList.toggle('hidden', !done);
  $('cancelBtn').textContent = t(done ? 'Verwerfen' : 'Abbrechen');
}

function renderHistory(h) {
  const tb = $('history');
  if (!h.length) { tb.innerHTML = `<tr><td style="color:var(--muted)">${t('Noch keine Bezüge')}</td><td></td></tr>`; return; }
  tb.innerHTML = h.map((e, i) => {
    const when = e.epoch ? new Date(e.epoch * 1000).toLocaleTimeString(LANG, { hour: '2-digit', minute: '2-digit' })
                         : '#' + (h.length - i);
    let g = e.g !== undefined ? `${e.g.toFixed(1)} g` : '';
    if (e.dose !== undefined) {
      g = `${e.dose.toFixed(1)} g → ${g || '?'}` + (e.g !== undefined ? ` (1:${(e.g / e.dose).toFixed(1)})` : '');
    }
    if (e.grindMs) g = [t('{0} s gemahlen', fmtSec(e.grindMs)), g].filter(Boolean).join(' · ');
    return `<tr><td>${when}</td><td style="color:var(--muted)">${g}</td><td><b>${fmtShot(e.ms / 1000, e.kind)}</b></td></tr>`;
  }).join('');
}

// --- Bezüge auf der SD-Karte ------------------------------------------------
let sdShots = [], sdTotal = 0, sdKey = '', sdSelFile = '', sdLoaded = false;
let ramShots = [], ramKey = '';  // seit dem Start gemerkte Bezüge
async function loadSd(more) {
  const first = more ? sdShots.length : 0;
  try {
    const r = await fetch(`/api/sd/shots?first=${first}&count=30`, { cache: 'no-store' });
    const j = await r.json();
    sdTotal = j.total || 0;
    sdShots = more ? sdShots.concat(j.shots || []) : (j.shots || []);
    sdLoaded = true;
    renderSd();
  } catch (e) { if (!more) setTimeout(() => { sdKey = ''; }, 3000); }  // dann neuer Versuch
}
/** "JJJJ-MM-TT hh:mm:ss" -> lokales Datum mit Uhrzeit */
function fmtStamp(s) {
  if (!s) return '–';
  const d = new Date(s.replace(' ', 'T'));
  return isNaN(d) ? s : d.toLocaleString(LANG, { day: '2-digit', month: '2-digit', year: '2-digit', hour: '2-digit', minute: '2-digit' });
}
function doseYield(e) {
  let g = e.g !== undefined ? `${e.g.toFixed(1)} g` : '';
  if (e.dose !== undefined) g = `${e.dose.toFixed(1)} g → ${g || '?'}` + (e.g !== undefined ? ` (1:${(e.g / e.dose).toFixed(1)})` : '');
  return [e.grind !== undefined ? t('{0} s gemahlen', e.grind.toFixed(1)) : '', g].filter(Boolean).join(' · ');
}
/** Bezüge, die noch nicht auf der Karte stehen (Endgewicht läuft noch, Schreibfehler) */
function unsavedShots() {
  const newest = sdShots.reduce((m, e) => e.time > m ? e.time : m, '');
  return ramShots.filter(e => e.time > newest)
    .map(e => ({ time: e.time, kind: e.kind, s: e.ms / 1000, g: e.g, dose: e.dose, grind: e.grindMs ? e.grindMs / 1000 : undefined }));
}
function renderSd() {
  if (!sdLoaded) return;
  $('sdInfo').textContent = t('{0} Bezüge auf der SD-Karte – antippen für die Brühkurve', sdTotal);
  $('sdMore').classList.toggle('hidden', sdShots.length >= sdTotal);
  const tb = $('sdTable');
  const fresh = unsavedShots();
  if (!sdShots.length && !fresh.length) { tb.innerHTML = `<tr><td style="color:var(--muted)">${t('Noch keine Bezüge')}</td><td></td></tr>`; return; }
  const cells = e => `<td>${fmtStamp(e.time)}</td><td style="color:var(--muted)">${doseYield(e)}</td><td><b>${fmtShot(e.s, e.kind)}</b></td></tr>`;
  tb.innerHTML = fresh.map(e => '<tr>' + cells(e)).join('') + sdShots.map((e, i) =>
    `<tr class="click${e.file === sdSelFile ? ' sel' : ''}" onclick="showSdShot(${i})">` + cells(e)).join('');
}
function closeSdShot() { sdSelFile = ''; $('sdDetail').classList.add('hidden'); renderSd(); }
async function deleteSdShot() {
  const e = sdShots.find(x => x.file === sdSelFile);
  if (!e || !confirm(t('Bezug vom {0} von der SD-Karte löschen? Das lässt sich nicht rückgängig machen.', fmtStamp(e.time)))) return;
  const j = await post('/api/sd/delete', { file: e.file });
  if (j && j.ok) closeSdShot();  // die Liste lädt mit dem nächsten Status neu
}
async function showSdShot(i) {
  const e = sdShots[i];
  if (!e) return closeSdShot();
  sdSelFile = e.file;
  renderSd();
  const box = $('sdDetail');
  let pts = [];
  try {
    const txt = await (await fetch('/api/sd/file?name=' + encodeURIComponent(e.file), { cache: 'no-store' })).text();
    pts = txt.split('\n').filter(l => /^\d/.test(l)).map(l => l.split(',').map(Number));
  } catch (err) { /* ohne Kurve anzeigen */ }
  if (sdSelFile !== e.file) return;  // inzwischen anderer Bezug gewählt
  const info = [kvs('Bezugszeit', fmtShot(e.s, e.kind))];
  if (e.dose !== undefined) info.push(kvs('Dosis', e.dose.toFixed(1) + ' g'));
  if (e.g !== undefined) info.push(kvs(isGuided(e.kind) ? 'Wasser' : 'Ertrag', e.g.toFixed(1) + ' g'));
  if (e.dose !== undefined && e.g !== undefined) info.push(kvs('Verhältnis', '1:' + (e.g / e.dose).toFixed(2)));
  if (e.grind !== undefined) info.push(kvs('Mahldauer', e.grind.toFixed(1) + ' s'));
  if (e.temp !== undefined) info.push(kvs('Kaffeekessel', e.temp.toFixed(1) + ' °C'));
  info.push(kvs('Setup', esc(e.profile || '–')));
  if (e.machine) info.push(kvs('Maschine', esc(e.machine)));
  if (isGuided(e.kind)) info.push(kvs('Zubereitung', t(KINDS[e.kind])));
  else info.push(kvs('Zeit von', t(e.fromMachine ? 'Maschine' : 'Erkennung')));
  box.innerHTML = `<b>${fmtStamp(e.time)}</b><div class="kv" style="margin-top:8px">${info.join('')}</div>` +
    (pts.length > 1 ? curveSvg(pts) : `<p class="hint">${t('Keine Brühkurve (ohne Waage)')}</p>`) +
    `<div class="row"><button onclick="location.href='/api/sd/file?name=${encodeURIComponent(e.file)}&dl=1'">${t('Kurve als CSV')}</button>` +
    `<button class="danger" onclick="deleteSdShot()">${t('Bezug löschen')}</button>` +
    `<button onclick="closeSdShot()">${t('Schließen')}</button></div>`;
  box.classList.remove('hidden');
}
/** Achsenmaximum auf eine runde Zahl */
function niceMax(v, step, min) { return Math.max(min, Math.ceil(v / step) * step); }
/** Brühkurve als SVG: Gewicht (links, Akzent) und Durchfluss (rechts, blau) über der Zeit */
function curveSvg(pts) {
  const W = 600, H = 260, L = 40, R = 40, T = 12, B = 28, pw = W - L - R, ph = H - T - B;
  const tMax = niceMax(pts[pts.length - 1][0] + 1, 5, 30);
  const gMax = niceMax(Math.max(...pts.map(p => p[1])) * 1.1, 10, 40);
  const fMax = niceMax(Math.max(...pts.map(p => p[2] || 0)) * 1.1, 1, 4);
  const x = v => (L + pw * v / tMax).toFixed(1);
  const y = (v, m) => (T + ph - ph * Math.max(0, Math.min(1, v / m))).toFixed(1);
  let g = '';
  for (let i = 0; i <= 4; i++) {
    const yy = T + ph - ph * i / 4;
    g += `<line x1="${L}" x2="${L + pw}" y1="${yy}" y2="${yy}" stroke="var(--line)"/>` +
         `<text x="${L - 6}" y="${yy + 4}" text-anchor="end" style="fill:var(--accent)">${Math.round(gMax * i / 4)}</text>` +
         `<text x="${L + pw + 6}" y="${yy + 4}" style="fill:#6fb7e0">${(fMax * i / 4).toFixed(fMax < 8 ? 1 : 0)}</text>`;
  }
  const step = tMax > 600 ? 120 : tMax > 300 ? 60 : tMax > 120 ? 30 : tMax > 40 ? 10 : 5;
  for (let s = 0; s <= tMax; s += step) g += `<text x="${x(s)}" y="${H - 8}" text-anchor="middle">${tMax > 120 ? fmtClock(s * 1000) : s + ' s'}</text>`;
  const line = (idx, m) => pts.map(p => `${x(p[0])},${y(p[idx] || 0, m)}`).join(' ');
  return `<svg class="curve" viewBox="0 0 ${W} ${H}">${g}` +
    `<polyline points="${line(2, fMax)}" fill="none" stroke="#6fb7e0" stroke-width="1.5"/>` +
    `<polyline points="${line(1, gMax)}" fill="none" stroke="var(--accent)" stroke-width="2.5"/>` +
    `<text x="${L}" y="${T + 10}" style="fill:var(--accent)">g</text><text x="${L + pw - 4}" y="${T + 10}" text-anchor="end" style="fill:#6fb7e0">g/s</text></svg>`;
}

// --- Einstellungen ---------------------------------------------------------
const labels = {
  levelThreshold: ['v_lvl', v => Math.round(v * 100) + ' %'],
  onDelayMs: ['v_on', v => v + ' ms'],
  offDelayMs: ['v_off', v => v + ' ms'],
  minShotSeconds: ['v_min', v => v + ' s'],
};
function loadSettings(set) {
  for (const k in labels) { $(k).value = set[k]; updateLabel(k); }
}
function updateLabel(k) { const [id, f] = labels[k]; $(id).textContent = f(parseFloat($(k).value)); }
for (const k in labels) $(k).addEventListener('input', () => updateLabel(k));
function saveSettings() {
  const body = {}; for (const k in labels) body[k] = parseFloat($(k).value);
  post('/api/settings', body).then(() => toast(t('Einstellungen gespeichert')));
}
function startTeach(mode) { post('/api/teach/start', { mode }); scrollTo(0, 0); }
/** Über dem Timer wie am Tab5: Setup, Kaffee mit Brühwerten, Maschine mit Mühle, Siebträger und Sieb. */
function renderSetupLine(s) {
  const b = s.brewdb, u = b && b.enabled && b.hasKey ? b.setup : {}, sec = u.grindTime === undefined ? '' : bdSec(u.grindTime) + ' s';
  profileName = s.profile.name;
  const brew = u.coffee ? [u.coffee, u.grind ? t('Mahlgrad') + ' ' + u.grind + (sec ? ` (${sec})` : '') : sec, bdTarget(u)].filter(Boolean).join(' · ') : '';
  const gear = [u.setupSub, u.recipeMine && !u.recipeElsewhere && (u.portafilter || u.basket)].filter(Boolean).join('  ·  ');
  const html = `<b>${esc(profileName)}${s.profile.isDefault && !s.guide ? esc(t(' (Standard-Erkennung – Teach empfohlen)')) : ''}</b>` +
    (brew ? `<i>${esc(brew)}</i>` : '') + (gear ? `<span>${esc(gear)}</span>` : '');
  if ($('profileLine')._html !== html) $('profileLine').innerHTML = $('profileLine')._html = html;
}
/** Name der von der KI erkannten Klasse. */
function clsName(c) {
  if (c.unknown) return t('unbekanntes Geräusch');
  if (c.kind === 'Muehle') return grinderNames[c.index] || t('Mühle') + ' ' + (c.index + 1);
  if (c.kind === 'Stoergeraeusch') return t('Störgeräusch') + ' ' + (c.index + 1);
  return { Pumpe: t('Pumpe'), Ruhe: t('Ruhe') }[c.kind] || c.kind;
}
/** Liste der Mühlen und Störgeräusche mit Löschknöpfen (nur bei Änderung neu aufbauen). */
let partsKey = '';
function renderParts(p) {
  const key = `${p.slot}/${p.setupGrinder}/${p.grinderLinked}/${p.noiseCount}/${(p.grinders || []).join('|')}`;
  if (key === partsKey) return;
  partsKey = key;
  const btn = (fn, i, enabled) =>
    `<button style="min-width:0;padding:4px 10px" ${enabled ? '' : 'disabled'} onclick="${fn}(${i})">🗑</button>`;
  let rows = '';
  (p.grinders || []).forEach((name, i) => {
    const own = i === 0 && p.grinderLinked;  // Mühle des Setups, heißt wie auf brewdb
    const link = p.setupGrinder && !p.grinderLinked ? `<button style="min-width:0;padding:4px 10px" title="${t('Das ist die Mühle {0}', esc(p.setupGrinder))}" onclick="post('/api/grinders/link', { index: ${i} }).then(loadProfiles)">${t('Zuordnen')}</button> ` : '';
    const ren = own ? '' : link + `<button style="min-width:0;padding:4px 10px" title="${t('Umbenennen')}" onclick="renameGrinder(${i})">✎</button>`;
    rows += `<tr><td>${esc(own ? p.setupGrinder : name)}<br><small style="color:var(--muted)">${t('Mühle')} · ${t('löst die Mühlen-Tara aus')}</small></td><td style="white-space:nowrap">${ren} ${btn('deleteGrinder', i, true)}</td></tr>`;
  });
  for (let i = 0; i < p.noiseCount; ++i)
    rows += `<tr><td>${t('Störgeräusch')} ${i + 1}</td><td>${btn('deleteNoise', i, true)}</td></tr>`;
  $('partsList').innerHTML = rows;
}
function deleteGrinder(i) {
  if (confirm(t('„{0}“ löschen?', grinderNames[i]))) post('/api/grinders/delete', { index: i });
}
function renameGrinder(i) {
  const name = prompt(t('Name der Mühle:'), grinderNames[i]);
  if (name && name.trim()) post('/api/grinders/rename', { index: i, name: name.trim() });
}
function deleteNoise(i) {
  if (confirm(t('Störgeräusch {0} löschen?', i + 1))) post('/api/noise/delete', { index: i }).then(loadProfiles);
}
function clearNoise() {
  if (confirm(t('Alle gelernten Störgeräusche löschen?'))) post('/api/noise/clear');
}
// --- Setups -------------------------------------------------------------
let profiles = null;
const learnedAny = s => !s.isDefault || s.noise || s.grinders;
function takeSetup(id) {
  // Der aktive Platz ohne Setup nimmt es immer auf, sonst braucht es einen freien
  if (profiles.slots[profiles.active].setup && profiles.slots.every((s, i) => s.stored || i === profiles.active)) { replaceFor = id; return loadProfiles(); }
  bdPost({ setup: id });
  leaveSetups();
}
async function replaceSlot(i) {
  const s = profiles.slots[i], safe = !learnedAny(s) || s.sound === 'saved' || s.sound === 'newer';
  if (!confirm(t(safe ? '„{0}“ vom Gerät nehmen?' : '„{0}“ vom Gerät nehmen? Seine Aufnahmen sind nicht auf Open Coffee Lab gesichert und gehen verloren.', s.name))) return;
  if (!await bdPost({ setup: replaceFor, slot: i })) return;
  replaceFor = 0;
  loadProfiles();
  leaveSetups();
}
function loadSounds(id, ask) {
  if (!ask || confirm(t('Aufnahmen am Gerät durch die von Open Coffee Lab ersetzen?'))) bdPost({ loadSounds: id });
}
function saveSounds(id) {
  if (confirm(t('Aufnahmen auf Open Coffee Lab durch die von diesem Gerät ersetzen?'))) bdPost({ saveSounds: id });
}
async function loadProfiles() {
  try {
    const p = await (await fetch('/api/profiles', { cache: 'no-store' })).json();
    const small = 'style="min-width:0;padding:6px 10px"';
    // Maschine und Mühle eines Setups, ihre Aufnahmen gelten in jedem Setup mit diesem Gerät
    const gearRow = (s, i, grinder) => {
      const id = grinder ? s.grinderId : s.machineId, learned = grinder ? s.grinderLinked : !s.isDefault, active = i === p.active;
      if (!id) return '';
      const also = p.slots.filter(o => o !== s && o.setup !== s.setup && (grinder ? o.grinderId : o.machineId) === id).map(o => ' · ' + t('auch in {0}', esc(o.name))).join('');
      const info = learned ? (grinder ? t('eingelernt') : t('Pumpe: {0} Teach-Aufnahme(n) · Qualität {1}/100', s.recordings, s.quality.toFixed(0)))
        : grinder && s.grinders ? t('unter Teach-in eine gelernte Mühle zuordnen') : t('noch nicht eingelernt');
      return `<tr><td>${esc(grinder ? s.grinder : s.machine)}<br><small style="color:var(--muted)">${t(grinder ? 'Mühle' : 'Maschine')} · ${info}${also}</small></td><td style="white-space:nowrap">` +
        (active ? `<button ${small} onclick="startTeach('${grinder ? 'grinder' : 'pump'}')">${t('Einlernen')}</button> ` : '') +
        (learned ? `<button ${small} title="${t('Löschen')}" onclick="forgetGear(${id},${grinder})">🗑</button>` : '') + '</td></tr>';
    };
    const sounds = { saved: 'auf Open Coffee Lab gesichert', upload: 'noch nicht auf Open Coffee Lab gesichert', newer: 'auf Open Coffee Lab liegen neuere Aufnahmen', conflict: 'auf Open Coffee Lab liegen andere: Welche sollen gelten?' };
    const soundRow = s => !sounds[s.sound] ? '' : `<tr><td>${t('Aufnahmen')}<br><small style="color:var(--muted)">${t(sounds[s.sound])}</small></td><td style="white-space:nowrap">` +
      (s.sound === 'newer' || s.sound === 'conflict' ? `<button ${small} onclick="loadSounds(${s.setup},${s.sound === 'conflict'})">${t('Laden')}</button> ` : '') +
      (s.sound === 'conflict' ? `<button ${small} onclick="saveSounds(${s.setup})">${t('Sichern')}</button>` : '') + '</td></tr>';
    profiles = p;
    const target = p.setups.find(g => g.id === replaceFor);
    if (target) {  // alle Plätze belegt: Welcher wird frei?
      $('slotTable').innerHTML = `<p>${t('Alle Plätze sind belegt. Welches Setup soll für „{0}“ vom Gerät? Auf Open Coffee Lab bleibt es.', esc(target.name))}</p>` + p.slots.map((s, i) =>
        `<table class="setup"><tr><td><b>${esc(s.name)}</b><br><small style="color:var(--muted)">${t(sounds[s.sound] || (learnedAny(s) ? 'noch nicht auf Open Coffee Lab gesichert' : 'noch nicht eingelernt'))}</small></td><td><button ${small} onclick="replaceSlot(${i})">${t('Ersetzen')}</button></td></tr></table>`).join('') +
        `<div class="row"><button onclick="replaceFor = 0;loadProfiles()">${t('Abbrechen')}</button></div>`;
      return;
    }
    const row = (s, i, name, named, twice) => {
      const led = isGuided(s.kind);  // geführt: nichts einzulernen
      const parts = !led && !named && (s.machineId || s.grinderId);
      const info = led ? t(KINDS[s.kind]) : parts ? (s.noise ? t('{0} Störgeräusch(e)', s.noise) : '') : (s.isDefault ? t('Pumpe') + ': ' + t('Standard-Erkennung')
        : t('Pumpe: {0} Teach-Aufnahme(n) · Qualität {1}/100', s.recordings, s.quality.toFixed(0))) +
          `${s.noise ? ' · ' + t('{0} Störgeräusch(e)', s.noise) : ''}` +
          `${s.grinders ? ' · ' + t('{0} Mühle(n)', s.grinders) : ''}`;
      const active = i === p.active, empty = s.isDefault && !s.noise && !s.grinders;
      return `<table class="setup${active ? ' on' : ''}"><tr><td><b>${esc(name)}</b>${active ? ' – ' + t('aktiv') : ''}<br><small style="color:var(--muted)">${twice ? t('doppelt, bitte eins löschen') + ' · ' : ''}${info}</small></td>` +
        `<td style="white-space:nowrap">` +
        (active ? (parts || led ? '' : `<button style="min-width:0;padding:6px 10px" onclick="location.hash = 'detect'">${t('Einlernen')}</button> `) : `<button style="min-width:0;padding:6px 10px" onclick="slotAction('select',${i})">${t('Wählen')}</button> `) +
        (named ? `<button style="min-width:0;padding:6px 10px" title="${t('Umbenennen')}" onclick="renameSlot(${i})">✎</button> ` : '') +
        `<button style="min-width:0;padding:6px 10px" title="${t('Als Klartext ansehen')}" onclick="window.open('/api/profiles/text?slot=${i}')">${t('Klartext')}</button> ` +
        `<button style="min-width:0;padding:6px 10px" title="${t('Exportieren (Datei)')}" onclick="location.href='/api/profiles/export?slot=${i}'">⤓</button> ` +
        (active && s.setup && (parts || empty) ? '' : `<button style="min-width:0;padding:6px 10px" title="${t('Löschen')}" onclick="deleteSlot(${i})">🗑</button>`) + `</td></tr>` + (parts ? gearRow(s, i, false) + gearRow(s, i, true) : '') + (led ? '' : soundRow(s)) + '</table>';
    };
    // Zuerst die Setups von brewdb mit ihren Plätzen, dann belegte Plätze ohne Setup. Ohne brewdb alle Plätze.
    const shown = new Set(), out = [];
    // Der aktive Eintrag steht immer oben, sonst bleibt die Reihenfolge
    const first = (list, hit) => [...list.filter(hit), ...list.filter(x => !hit(x))], on = p.slots[p.active], all = p.slots.map((s, i) => i);
    const linked = p.setups.length || p.slots.some(s => s.setup);  // ohne Verbindung: Setups, zu denen es Aufnahmen gibt
    const plain = i => { shown.add(i); out.push(row(p.slots[i], i, linked ? p.slots[i].name : `${i + 1}. ${p.slots[i].name}`, !p.slots[i].setup)); };
    if (!p.setups.some(g => g.id === on.setup)) plain(p.active);
    for (const g of first(p.setups, g => g.id === on.setup)) {
      const mine = all.filter(i => p.slots[i].setup === g.id);
      first(mine, i => i === p.active).forEach(i => { const k = mine.indexOf(i); shown.add(i); out.push(row(p.slots[i], i, g.name + (mine.length > 1 ? ` (${k + 1})` : ''), false, mine.length > 1)); });
      if (!mine.length) out.push(`<table class="setup"><tr><td><b>${esc(g.name)}</b><br><small style="color:var(--muted)">${t(isGuided(g.kind) ? KINDS[g.kind] : g.online ? 'eingelernt auf Open Coffee Lab, Wählen lädt es' : 'noch nicht eingelernt')}${g.sub ? ' · ' + esc(g.sub) : ''}</small></td>` +
        `<td><button style="min-width:0;padding:6px 10px" onclick="takeSetup(${g.id})">${t('Wählen')}</button></td></tr></table>`);
    }
    all.forEach(i => { if (!shown.has(i) && (!linked || p.slots[i].stored)) plain(i); });
    $('slotHint').classList.toggle('hidden', !!linked);
    $('slotTable').innerHTML = out.join('');
    $('importSlot').innerHTML = p.slots.map((s, i) => `<option value="${i}" ${i === p.active ? 'selected' : ''}>${s.setup ? '' : i + 1 + '. '}${esc(s.name)}</option>`).join('');
  } catch (e) { /* nächster Versuch beim nächsten Wechsel */ }
}
async function forgetGear(id, grinder) {
  if (!confirm(t('Aufnahmen dieses Geräts in allen Setups löschen?'))) return;
  await post('/api/gear/forget', { id, grinder });
  loadProfiles();
}
async function slotAction(action, slot, extra) {
  await post('/api/profiles/' + action, Object.assign({ slot }, extra || {}));
  settingsLoaded = false;
  loadProfiles();
  if (action === 'select') leaveSetups();
}
function renameSlot(i) {
  const name = prompt(t('Neuer Name für Setup {0}:', i + 1));
  if (name) slotAction('rename', i, { name });
}
function deleteSlot(i) {
  if (confirm(t('Aufnahmen am Gerät löschen? Auf Open Coffee Lab bleibt alles erhalten.'))) slotAction('delete', i);
}
let pendingImport = null;  // gelesene Sicherung
/** Datei lesen und anzeigen, welche Teile sie enthält. */
function readImportFile() {
  const f = $('importFile').files[0];
  pendingImport = null;
  $('importParts').classList.add('hidden');
  if (!f) return;
  const reader = new FileReader();
  reader.onload = () => {
    try {
      const j = JSON.parse(reader.result);
      if (j.format !== 'coffeetimer-profile') throw 'Format';
      const has = { pump: !!j.pump, grinders: !!j.grinders, noise: !!j.noise };
      pendingImport = j;
      for (const [id, key] of [['impPump', 'pump'], ['impGrinders', 'grinders'], ['impNoise', 'noise']]) {
        $(id).checked = has[key];
        $(id).disabled = !has[key];
      }
      $('impTraining').checked = !!j.training;
      $('impTraining').disabled = !j.training;
      $('importInfo').textContent = t('„{0}“ (Firmware {1}) – was soll übernommen werden?', j.name, j.firmware || '?');
      $('importParts').classList.remove('hidden');
    } catch (e) { toast(t('Keine gültige Sicherung')); }
  };
  reader.readAsText(f);
}
function importProfile() {
  const j = pendingImport;
  if (!j) { toast(t('Bitte eine Sicherung (.json) wählen')); return; }
  const slot = parseInt($('importSlot').value);
  const parts = [['impPump', 'pump'], ['impGrinders', 'grinders'], ['impNoise', 'noise']]
    .filter(([id]) => $(id).checked).map(([, key]) => key);
  if (!parts.length) { toast(t('Nichts ausgewählt')); return; }
  const names = { pump: t('Pumpe'), grinders: t('Mühlen'), noise: t('Störgeräusche') };
  if (!confirm(t('In Platz {0} ersetzen: {1}?', slot + 1, parts.map(p => names[p]).join(', ')) + '\n' + t('Alles andere bleibt unverändert.'))) return;
  slotAction('import', slot, { parts, pump: j.pump, grinders: j.grinders, noise: j.noise,
                               training: j.training, withTraining: $('impTraining').checked });
  $('importParts').classList.add('hidden');
  $('importFile').value = '';
  pendingImport = null;
}

// --- Mikrofon --------------------------------------------------------------
function updateGainLabel() { $('v_gain').textContent = $('micGain').value + '×'; }
$('micGain').addEventListener('input', updateGainLabel);
function saveScale() {
  const body = { enabled: $('scEnabled').checked, autoTare: $('scAutoTare').checked,
                 syncTimer: $('scSyncTimer').checked, grindTare: $('scGrindTare').checked };
  // Siebträgergewicht nur mitschicken, wenn es hier geändert wurde – sonst würde ein
  // veralteter Feldinhalt den Wert vom Gerät überschreiben
  if (pfDirty) body.portafilterG = parseFloat($('scPortafilter').value) || 0;
  pfDirty = false;
  post('/api/scale', body);
}
function searchScales() { post('/api/scale/search'); }
function bindScale(addr, name) { post('/api/scale/bind', { addr, name }); }
function bindCurrentScale() { bindScale(lastScale.address, lastScale.name); }
function unbindScale() { post('/api/scale/unbind'); }
let lastScale = {}, foundKey = '';
/** Kopplung und Suchergebnisse anzeigen (Liste nur bei Änderung neu aufbauen). */
function renderScaleBinding(sc) {
  lastScale = sc;
  const bound = sc.boundAddr || '';
  $('scBound').textContent = bound ? `${sc.boundName || t('Waage')} (${bound})` : t('keine – erste passende Waage');
  $('scUnbind').classList.toggle('hidden', !bound);
  $('scBindCurrent').classList.toggle('hidden', !sc.connected || !!bound);
  $('scSearchBtn').disabled = !!sc.searching;
  $('scSearchBtn').textContent = t(sc.searching ? 'Suche läuft …' : 'Waagen suchen');
  const list = sc.found || [];
  const key = JSON.stringify(list) + bound;
  if (key === foundKey) return;
  foundKey = key;
  $('scFound').innerHTML = list.map((f, i) => {
    const isBound = bound && f.addr.toLowerCase() === bound.toLowerCase();
    return `<tr><td><b>${esc(f.name)}</b><br><small style="color:var(--muted)">${esc(f.addr)} · ${f.rssi ? f.rssi + ' dBm' : t('verbunden')}</small></td>` +
      `<td>${isBound ? '✓ ' + t('gekoppelt')
        : `<button style="min-width:0;padding:6px 10px" onclick="bindFound(${i})">${t('Koppeln')}</button>`}</td></tr>`;
  }).join('');
}
/** Waage aus der Suchliste koppeln (Index statt Name im HTML: keine Probleme mit Sonderzeichen). */
function bindFound(i) {
  const f = (lastScale.found || [])[i];
  if (f) bindScale(f.addr, f.name);
}
function learnPortafilter() {
  pfDirty = false;  // gewogener Wert ersetzt eine Eingabe im Feld
  post('/api/scale/portafilter').then(j => { if (j && j.ok) scaleLoaded = false; });
}
// --- Kaffeemaschine ----------------------------------------------------------
const fmtTemp = (t, target) => t === undefined ? '–' : t.toFixed(1) + (target !== undefined ? ' / ' + target.toFixed(1) : '') + ' °C';
function renderMachine(m) {
  lastMachine = m;
  // Kurzzeile unter dem Timer
  const line = $('machineLine');
  line.classList.toggle('hidden', !m.enabled);
  line.innerHTML = !m.connected ? `${esc(m.name || t('Maschine'))}: ${esc(m.state)}`
    : `${esc(m.model || m.name)}: <b>${esc(m.mode)}</b> · ${t('Kaffee')} ${fmtTemp(m.coffeeTemp)} · ${t('Dampf')} ` +
      (m.steamOn === false ? t('aus') : fmtTemp(m.steamTemp)) +
      (m.waterOk === false ? ` · <b style="color:var(--err)">${t('Wasser leer!')}</b>` : '') +
      (m.shotActive ? ' · ' + t('Timer folgt der Maschine') : '');

  $('maInfo').innerHTML = kvs('Status', esc(m.state)) +
    (m.connected ? kvs('Gerät', esc(m.name) + (m.model ? '</b> (' + esc(m.model) + ')<b>' : '')) +
      kvs('Betrieb', esc(m.mode)) +
      kvs('Kaffeekessel', fmtTemp(m.coffeeTemp, m.coffeeTarget)) +
      kvs('Dampfkessel', m.steamOn === false ? t('aus') : fmtTemp(m.steamTemp, m.steamTarget)) +
      `<span>${t('Wasser')}: <b${m.waterOk === false ? ' style="color:var(--err)"' : ''}>${m.waterOk === undefined ? '–' : m.waterOk ? 'ok' : t('leer')}</b></span>` +
      (m.brewing ? kvs('Jetzt', t(m.backflush ? 'Rückspülen' : 'Bezug')) : '') +
      (m.lastShotS !== undefined ? kvs('Letzter Bezug', m.lastShotS.toFixed(1) + ' s') : '') : '') +
    (m.result ? kvs('Zuletzt', esc(m.result)) : '');
  $('maControls').classList.toggle('hidden', !m.connected);
  $('maPowerBtn').textContent = t(m.on ? 'Standby' : 'Einschalten');
  $('maSteamBtn').textContent = t(m.steamOn ? 'Dampf aus' : 'Dampf an');
  $('maTokenState').textContent = t('Token') + ' ' + t(m.hasToken ? 'gespeichert' : 'fehlt') + ' · ' + t('Konto') + ' ' +
    t(!m.hasCloud ? 'nicht hinterlegt' : m.cloudLoginBad ? 'Passwort abgelehnt' : 'hinterlegt');
  $('maCloudBtn').disabled = !!m.cloudBusy;
  $('maCloudBtn').textContent = t(m.cloudBusy ? 'Token wird geholt …' : 'Token aus der Cloud holen');
  $('maBackflushBtn').disabled = !!m.backflushBusy || !m.hasCloud;
  $('maBackflushBtn').textContent = t(m.backflushBusy ? 'Rückspülen startet …' : 'Rückspülen starten');

  const bound = m.boundAddr || '';
  $('maBound').textContent = bound ? `${m.boundName || t('Maschine')} (${bound})` : t('keine – erste passende Maschine');
  $('maUnbind').classList.toggle('hidden', !bound);
  $('maForget').classList.toggle('hidden', !bound && !m.hasToken && !m.cloudUser);
  $('maSearchBtn').disabled = !!m.searching;
  $('maSearchBtn').textContent = t(m.searching ? 'Suche läuft …' : 'Maschinen suchen');
  const list = m.found || [];
  const key = JSON.stringify(list) + bound;
  if (key !== maFoundKey) {
    maFoundKey = key;
    $('maFound').innerHTML = list.map((f, i) => {
      const isBound = bound && f.addr.toLowerCase() === bound.toLowerCase();
      return `<tr><td><b>${esc(f.name)}</b><br><small style="color:var(--muted)">${esc(f.addr)} · ${f.rssi ? f.rssi + ' dBm' : t('verbunden')}</small></td>` +
        `<td>${isBound ? '✓ ' + t('gekoppelt')
          : `<button style="min-width:0;padding:6px 10px" onclick="bindMachine(${i})">${t('Koppeln')}</button>`}</td></tr>`;
    }).join('');
  }

  if (!machineLoaded) {
    $('maEnabled').checked = m.enabled; $('maShotSource').checked = m.shotSource;
    $('maCloudUser').value = m.cloudUser || '';
    machineLoaded = true;
  }
  // Steuerfelder einmalig je Verbindung mit den Werten der Maschine füllen
  if (m.connected && !machineFilled) {
    if (m.coffeeTarget !== undefined) $('maCoffee').value = m.coffeeTarget.toFixed(1);
    if (m.steamTarget !== undefined) $('maSteamLevel').value = m.steamTarget < 128 ? 1 : m.steamTarget <= 130 ? 2 : 3;
    if (m.standbyEnabled !== undefined) {
      $('maStandby').checked = m.standbyEnabled; $('maStandbyMin').value = m.standbyMinutes;
      $('maStandbyMode').value = m.standbyAfterBrew ? 1 : 0;
    }
    machineFilled = m.coffeeTarget !== undefined;
  }
  if (!m.connected) machineFilled = false;
}
// --- Reiter ------------------------------------------------------------------
/// Setups ist wie am Tab5 eine Unterseite, erreichbar über die Titelseite und Kaffee
function leaveSetups() { if (setupsFrom === 'shot') location.hash = 'shot'; }
function showTab(name) {
  const known = name === 'setups' || [...document.querySelectorAll('nav [data-go]')].some(b => b.dataset.go === name);
  if (!known) name = 'shot';
  if (name === 'setups') scrollTo(0, 0);
  else setupsFrom = name === 'shot' ? 'shot' : 'brew';
  document.querySelectorAll('[data-tab]').forEach(e => e.classList.toggle('off', e.dataset.tab !== name));
  document.querySelectorAll('nav [data-go]').forEach(b => b.classList.toggle('sel', b.dataset.go === (name === 'setups' ? 'brew' : name)));
  if (name === 'brew' || name === 'setups') fetch('/api/brewdb/setup', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{"refresh":true}' }).catch(() => {});
}
document.querySelectorAll('nav [data-go]').forEach(b => b.onclick = () => { location.hash = b.dataset.go; scrollTo(0, 0); });
addEventListener('hashchange', () => showTab(location.hash.slice(1)));
showTab(location.hash.slice(1));

// --- Kaffee, Brühprofil und Mahlgrad von brewdb ------------------------------------
let brewdbImporting = false;
let bdPickKind = '', bdListSeq = -1, bdResultSeq = -1, bdNow = {}, bdSetupsKey;
const bdNum = v => LANG === 'en' ? v.toFixed(1) : v.toFixed(1).replace('.', ',');
const bdSec = v => { const s = v.toFixed(2).replace(/0$/, ''); return LANG === 'en' ? s : s.replace('.', ','); };  // Mahldauer: 8,5 oder 2,25
const bdTarget = o => [[o.dose, o.yield].filter(v => v !== undefined).map(v => bdNum(v) + ' g').join(' → '),
                       o.time !== undefined ? (isGuided(brewKind) ? fmtClock(o.time * 1000) : o.time.toFixed(0) + ' s') : ''].filter(Boolean).join(' · ');
function renderBrewdbSetup(b) {
  const off = !(b.enabled && b.hasKey);  // ohne brewdb bleibt nur die Wahl des Setups
  for (const id of ['bdRows', 'bdHint']) $(id).classList.toggle('hidden', off);
  const s = bdNow = b.setup, none = `<span style="color:var(--muted)">${t(s.known ? 'nicht gewählt' : 'lädt …')}</span>`;
  const cell = (v, sub) => (v ? `<b>${esc(v)}</b>` : none) + (sub ? `<small>${esc(sub)}</small>` : '');
  if (s.setupsKey !== bdSetupsKey) { bdSetupsKey = s.setupsKey; loadProfiles(); }
  $('bdRowTarget').classList.toggle('hidden', isGuided(brewKind) || !bdTarget(s));
  const mineHere = s.recipe && !s.recipeElsewhere;  // Mahlgrade gelten nur für ihre Mühle
  const html = { bdRig: cell(!off && s.setupName || profileName, off ? '' : s.setupSub), bdGoal: `<b>${bdTarget(s)}</b>`, bdCoffee: cell(s.coffee, s.roaster), bdRecipe: cell(s.recipe, s.recipeElsewhere ? t('gehört zu einem anderen Setup, am Tab5 oder auf Open Coffee Lab kopieren') : s.portafilter || s.basket), bdGrind: cell(s.grind, mineHere && s.grind && s.grind === s.recipeGrind ? t('wie im Brühprofil') : mineHere && s.recipeGrind ? t('im Brühprofil: {0}', s.recipeGrind) : s.grinder) };
  const sec = v => v === undefined ? '' : bdSec(v) + ' s', gt = sec(s.grindTime), rt = mineHere ? sec(s.recipeGrindTime) : '', mt = sec(s.measuredGrind);
  html.bdGrindTime = cell(gt, [rt && (gt === rt ? t('wie im Brühprofil') : t('im Brühprofil: {0}', rt)), mt && t('zuletzt gemessen: {0}', mt)].filter(Boolean).join(' · '));
  $('bdGrindTimeSave').classList.toggle('hidden', !(mineHere && s.recipeMine && gt && gt !== rt));
  $('bdMeasured').classList.toggle('hidden', !mt || Math.abs(s.measuredGrind - s.grindTime) < 0.08);
  $('bdGrindSave').classList.toggle('hidden', !(mineHere && s.recipeMine && s.grind && s.grind !== s.recipeGrind));
  for (const k in html) if ($(k)._html !== html[k]) $(k).innerHTML = $(k)._html = html[k];
  if (bdResultSeq >= 0 && b.resultSeq !== bdResultSeq && b.result) toast(b.result);
  bdResultSeq = b.resultSeq;
  if (bdPickKind && b.listSeq !== bdListSeq) { bdListSeq = b.listSeq; loadBrewdbList(); }
}
async function loadBrewdbList() {
  try {
    const l = await (await fetch('/api/brewdb/choices', { cache: 'no-store' })).json();
    if (l.kind !== bdPickKind) return;
    const empty = l.loading ? 'lädt …' : bdPickKind === 'recipe' ? 'Noch keine Brühprofile. Lege auf opencoffeelab.com eines an oder merke dir eines.'
      : $('bdSearch').value.trim() ? 'Nichts gefunden' : 'Suche nach einem Kaffee. Danach stehen hier deine zuletzt verwendeten.';
    const cur = o => o.id === (bdPickKind === 'recipe' ? bdNow.recipeId : bdNow.coffeeId);
    const here = o => cur(o) ? 0 : o.coffeeId && o.coffeeId === bdNow.coffeeId ? 1 : 2;  // das eingestellte oben, dann die desselben Kaffees
    l.items.sort((a, b) => here(a) - here(b));
    $('bdList').innerHTML = l.items.length
      ? l.items.map(o => `<tr class="click" onclick="chooseBrewdb(${o.id})"><td>${esc(o.coffee || o.title)}<small>${cur(o) ? t('eingestellt') + ' · ' : ''}${esc([o.coffee && o.title, o.sub, o.basket].filter(Boolean).join(' · '))}</small></td><td>${bdTarget(o)}</td></tr>`).join('')
      : `<tr><td>${t(empty)}</td></tr>`;
  } catch (e) { bdListSeq = -1; }  // beim nächsten Status noch einmal
}
const bdPost = async body => { const j = await post('/api/brewdb/setup', body); return !!(j && j.ok); };
async function pickBrewdb(kind) {
  $('bdSearch').value = '';
  if (!await bdPost(kind === 'recipe' ? { load: 'recipes' } : { search: '' })) return;
  bdPickKind = kind;
  bdListSeq = -1;
  $('bdList').innerHTML = '';
  $('bdSearchForm').classList.toggle('hidden', kind === 'recipe');
  $('bdPick').classList.remove('hidden');
}
function searchBrewdb() { bdPost({ search: $('bdSearch').value.trim() }); }
function closeBrewdbPick() { bdPickKind = ''; $('bdPick').classList.add('hidden'); }
async function chooseBrewdb(id) { if (await bdPost({ [bdPickKind]: id })) closeBrewdbPick(); }
function grindBrewdb() {
  const v = prompt(t('Mahlgrad für alle neuen Bezüge'), bdNow.grind || '');
  if (v !== null) bdPost({ grind: v.trim() });
}
function grindTimeBrewdb() {
  const old = bdNow.grindTime !== undefined ? bdNow.grindTime : bdNow.measuredGrind;
  const v = prompt(t('Mahldauer in Sekunden, wie an der Mühle eingestellt'), old !== undefined ? bdSec(old) : '');
  if (v === null) return;
  const n = v.trim() ? Number(v.trim().replace(',', '.')) : 0;
  if (v.trim() && !(n >= 0.1 && n <= 600)) return toast(t('Bitte eine Zahl eingeben, z. B. 8,5'));
  bdPost({ grindTime: n });
}
function renderBrewdb(b, sd) {
  if (!b) return;
  renderBrewdbSetup(b);
  $('bdInfo').innerHTML = kvs('Status', esc(b.state)) + (b.pending ? kvs('Warten auf Versand', b.pending) : '') +
    (b.import.total ? kvs('Von der SD-Karte', b.import.done + ' / ' + b.import.total +
      (b.import.skipped ? ` (${b.import.skipped} ${t('ohne Uhrzeit übersprungen')})` : '')) : '');
  brewdbImporting = b.import.running;
  $('bdImport').classList.toggle('hidden', !(b.enabled && b.hasKey && sd && sd.available));
  $('bdImportBtn').textContent = t(brewdbImporting ? 'Hochladen anhalten' : 'Vergangene Bezüge hochladen');
  $('bdKey').placeholder = b.hasKey ? t('gespeichert – nur zum Ändern eintragen') : 'bdb_…';
  $('bdRemove').classList.toggle('hidden', !b.hasKey);
  $('bdSwitch').classList.toggle('hidden', !b.hasKey);
  $('bdEnabled').checked = b.enabled || !b.hasKey;  // ein erster Schlüssel schaltet ein
}
async function saveBrewdb() {
  const body = { enabled: $('bdEnabled').checked }, key = $('bdKey').value.trim();
  if (key) body.key = key;
  const j = await post('/api/brewdb', body);
  if (j && j.ok) $('bdKey').value = '';
}
function importBrewdb() {
  if (brewdbImporting) return post('/api/brewdb/import', { stop: true });
  if (confirm(t('Alle Bezüge der SD-Karte hochladen? Kaffee und Setup kommen von dem, was zu ihrer Zeit auf Open Coffee Lab eingestellt war. Für ältere gelten die von jetzt, ohne Mahlgrad.'))) post('/api/brewdb/import');
}
function removeBrewdbKey() {
  if (confirm(t('Schlüssel entfernen? Neue Bezüge werden dann nicht mehr hochgeladen.'))) post('/api/brewdb', { enabled: false, key: '' });
}
function saveMachine() {
  const body = { enabled: $('maEnabled').checked, shotSource: $('maShotSource').checked };
  body.cloudUser = $('maCloudUser').value.trim();
  if ($('maCloudPass').value) body.cloudPass = $('maCloudPass').value;
  post('/api/machine', body).then(() => { $('maCloudPass').value = ''; });
}
async function cloudMachineToken() {
  // Eingetippte Zugangsdaten zuerst speichern – „Übernehmen“ ist dafür nicht nötig.
  const user = $('maCloudUser').value.trim(), pass = $('maCloudPass').value;
  if (!user) { toast(t('Zuerst die E-Mail des La-Marzocco-Kontos eintragen')); return; }
  if (!pass && !lastMachine.hasCloud) { toast(t('Zuerst das Passwort eintragen')); return; }
  if (pass || user !== (lastMachine.cloudUser || '') || !lastMachine.enabled) {
    const body = { enabled: true, cloudUser: user };
    if (pass) body.cloudPass = pass;
    const j = await post('/api/machine', body);
    if (!j || !j.ok) return;
    $('maCloudPass').value = '';
    $('maEnabled').checked = true;
  }
  post('/api/machine/cloud-token');
}
function machineBackflush() {
  if (confirm(t('Rückspülen starten? Danach Blindsieb mit Reiniger einsetzen und den Hebel betätigen.'))) post('/api/machine/backflush');
}
function searchMachines() { post('/api/machine/search'); }
function bindMachine(i) {
  const f = (lastMachine.found || [])[i];
  if (f) post('/api/machine/bind', { addr: f.addr, name: f.name });
}
function unbindMachine() { post('/api/machine/unbind'); }
async function forgetMachine() {
  if (!confirm(t('Maschine vergessen? Kopplung, Token und La-Marzocco-Konto samt Passwort werden vom Gerät gelöscht.'))) return;
  const j = await post('/api/machine/forget');
  if (!j || !j.ok) return;
  $('maCloudPass').value = '';
  machineLoaded = false;  // Formular mit dem nächsten Status neu füllen
}
function machinePower() {
  const on = !lastMachine.on;
  if (!on && !confirm(t('Maschine in den Standby schalten?'))) return;
  post('/api/machine/power', { on });
}
function machineSteam() { post('/api/machine/steam', { on: !lastMachine.steamOn }); }
function machineCoffee() { post('/api/machine/coffee-temp', { value: parseFloat($('maCoffee').value) }); }
function machineSteamLevel() { post('/api/machine/steam-level', { level: parseInt($('maSteamLevel').value) }); }
function machineStandby() {
  post('/api/machine/standby', { enabled: $('maStandby').checked, minutes: parseInt($('maStandbyMin').value) || 30,
                                 afterBrew: $('maStandbyMode').value === '1' });
}
function updateVibLabel() { $('v_vib').textContent = '+' + $('vibTh').value + ' dB'; }
$('vibTh').addEventListener('input', updateVibLabel);
function saveVib() {
  post('/api/vibration', { mode: parseInt($('vibMode').value), thresholdDb: parseFloat($('vibTh').value) });
}
function saveMic() { post('/api/mic', { gain: parseInt($('micGain').value) }); }
function saveDisplay() {
  // Am Display geänderter Wert soll danach wieder übernommen werden
  post('/api/display', { offMin: parseInt($('screenOff').value) }).then(() => { displayLoaded = false; });
}

function saveTeach(mode) {
  // Ausschaltverzögerung wird beim Speichern ggf. verlängert -> Formular neu laden
  post('/api/teach/save', { mode }).then(() => { settingsLoaded = false; });
}
async function loadDiag() {
  try { $('diagText').value = await (await fetch('/api/diag', { cache: 'no-store' })).text(); }
  catch (e) { toast(t('Fehler') + ': ' + e); }
}
/** Kopieren – navigator.clipboard ist über http meist gesperrt, daher execCommand als Fallback. */
async function copyDiag() {
  const ta = $('diagText');
  if (!ta.value) await loadDiag();
  try { await navigator.clipboard.writeText(ta.value); }
  catch (e) { ta.select(); document.execCommand('copy'); }
  toast(t('Bericht kopiert'));
}
/** Lädt firmware.bin hoch (XHR wegen Fortschrittsanzeige). */
let updateVersion;
function installUpdate() {
  if (confirm(t('Version {0} installieren? Das Gerät startet danach neu.', updateVersion))) post('/api/firmware/install');
}
// In Stücken mit Bestätigung: Auf einmal gesendet liefe dem Tab5 der WLAN-Speicher über.
async function sendFirmware(f) {
  let pos = 0, tries = 0;
  while (true) {
    const fd = new FormData(); fd.append('firmware', f.slice(pos, pos + 16384), f.name);
    let j;
    try {
      const r = await fetch('/api/update', { method: 'POST', headers: { 'X-File-Size': f.size, 'X-File-Offset': pos },
                                             body: fd, signal: AbortSignal.timeout(8000) });
      j = await r.json();
    } catch (e) {  // WLAN kurz weg: das Gerät nennt danach die Stelle, an der es weitergeht
      if (++tries > 3) throw new Error(t('Upload fehlgeschlagen'));
      await new Promise(done => setTimeout(done, 1000));
      continue;
    }
    if (j.next === undefined) {
      if (!j.ok) throw new Error(j.message);
      return j.message;
    }
    if (j.next >= f.size) return t('Update erfolgreich – Gerät startet neu');
    if (j.next > pos) tries = 0;
    else if (!j.next || ++tries > 3) throw new Error(t('Upload fehlgeschlagen'));
    pos = j.next;
    $('fwProg').style.width = (pos / f.size * 100) + '%';
  }
}
async function uploadFirmware() {
  const f = $('fwFile').files[0];
  if (!f) { toast(t('Bitte zuerst firmware.bin auswählen')); return; }
  if (!f.name.endsWith('.bin')) { toast(t('Nur .bin-Dateien')); return; }
  if (!confirm(t('Firmware „{0}“ ({1} kB) installieren?', f.name, (f.size / 1024).toFixed(0)))) return;
  $('fwProgWrap').classList.remove('hidden'); $('fwBtn').disabled = true;
  busy = true;  // Statusabfragen pausieren
  try {
    toast(await sendFirmware(f));
    $('fwProg').style.width = '100%';
    setTimeout(() => location.reload(), 8000);
  } catch (e) { toast(e.message); }
  busy = false; $('fwBtn').disabled = false;
}
function forgetWifi(i) {
  if (confirm(t('WLAN „{0}“ vergessen?', netKnown[i]))) post('/api/wifi', { forget: netKnown[i] });
}
function saveWifi() {
  if (!confirm(t('WLAN-Daten speichern und Gerät neu starten?'))) return;
  post('/api/wifi', { ssid: $('ssid').value, password: $('pass').value });
}

// --- Abfrage-Schleife --------------------------------------------------------
let busy = false;
async function poll() {
  if (busy) return; busy = true;
  try {
    const r = await fetch('/api/status', { cache: 'no-store' });
    render(await r.json());
    lastOk = Date.now();
  } catch (e) { /* Verbindung kurz weg – nächster Versuch */ }
  busy = false;
  $('offline').classList.toggle('hidden', Date.now() - lastOk < 3000);
}
setInterval(poll, 250);
poll();
</script>
</body>
</html>
)HTML";
