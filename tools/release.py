#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 uc-david
"""Firmware für das Online-Update bauen, signieren und als GitHub-Release veröffentlichen.

  tools/release.py --init-key                          einmalig: Schlüsselpaar anlegen
  tools/release.py --de "Neues" --en "What's new"      bauen und signieren, nur lokal in dist/
  tools/release.py --de … --en … --publish             zusätzlich auf GitHub veröffentlichen

Die Version steht in src/config.h (COFFEE_VERSION). Der private Schlüssel liegt außerhalb des
Projekts. Geht er verloren, nehmen Geräte keine Online-Updates mehr an und brauchen einmal USB:
unbedingt sichern. Nur Python-Standardbibliothek, dazu openssl, PlatformIO und (zum
Veröffentlichen) gh.
"""
import argparse
import base64
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DIST = ROOT / "dist"
KEY = Path.home() / ".config/coffeetimer/firmware-key.pem"
PUBLIC = ROOT / "src/update_key.h"
REPO = "opencoffeelab/coffeetimer"
BOARDS = {"tab5": "m5stack-tab5", "cores3": "m5stack-cores3"}
MAX_SIZE = 0x640000  # App-Slot in default_16MB.csv
MAX_NOTES = 599      # Bytes je Sprache, Puffer in fw_update.cpp


def run(*cmd, **kw):
    return subprocess.run([str(c) for c in cmd], check=True, cwd=ROOT, **kw)


def output(*cmd):
    return run(*cmd, stdout=subprocess.PIPE, text=True).stdout.strip()


def init_key():
    if KEY.exists():
        sys.exit(f"{KEY} gibt es schon. Ein neuer Schlüssel würde alle Geräte vom Update ausschließen.")
    KEY.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    pem = output("openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout")
    with os.fdopen(os.open(KEY, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w") as f:
        f.write(pem + "\n")
    public = output("openssl", "ec", "-in", KEY, "-pubout")
    lines = "\n".join(f'    "{line}\\n"' for line in public.splitlines())
    PUBLIC.write_text(f"""// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file update_key.h
 * @brief Öffentlicher Schlüssel, mit dem das Gerät Online-Updates prüft (erzeugt mit tools/release.py --init-key).
 *
 * Wer eine eigene Variante verteilt, erzeugt ein eigenes Schlüsselpaar und passt die Adresse in fw_update.cpp an.
 */
#pragma once

constexpr const char* kUpdateKey =
{lines};
""")
    print(f"Privater Schlüssel: {KEY}\nBitte sichern (z. B. in Bitwarden) und nie ins Repo legen.\nÖffentlicher Schlüssel: {PUBLIC}")


def signed_text(m):
    """Derselbe Text wie signedText() in src/fw_manifest.h."""
    return f"coffeetimer-firmware\n{m['board']}\n{m['version']}\n{m['size']}\n{m['sha256']}\n".encode()


def sign(text):
    return base64.b64encode(run("openssl", "dgst", "-sha256", "-sign", KEY, input=text, stdout=subprocess.PIPE).stdout).decode()


def verify(text, signature):
    """Mit dem Schlüssel prüfen, der in der Firmware steckt."""
    public = "\n".join(re.findall(r'"(.*)\\n"', PUBLIC.read_text())) + "\n"
    with tempfile.TemporaryDirectory() as tmp:
        key, sig = Path(tmp, "key.pem"), Path(tmp, "sig")
        key.write_text(public)
        sig.write_bytes(base64.b64decode(signature))
        r = subprocess.run(["openssl", "dgst", "-sha256", "-verify", str(key), "-signature", str(sig)], input=text, capture_output=True)
    return r.returncode == 0


def version():
    v = re.search(r'#define COFFEE_VERSION "([^"]*)"', (ROOT / "src/config.h").read_text())[1]
    if not re.fullmatch(r"\d{1,3}\.\d{1,3}(\.\d{1,3})?", v):
        sys.exit(f"Ungültige Version in src/config.h: {v}")
    return v


def check_git(v):
    """Veröffentlicht wird nur, was auch als Quelltext auf GitHub liegt (GPL)."""
    if output("git", "status", "--porcelain"):
        sys.exit("Es gibt Änderungen, die nicht committet sind.")
    head = output("git", "rev-parse", "HEAD")
    if output("gh", "api", f"repos/{REPO}/commits/main", "--jq", ".sha") != head:
        sys.exit("HEAD ist nicht der Stand von main auf GitHub, bitte erst pushen.")
    if subprocess.run(["gh", "release", "view", f"v{v}", "--repo", REPO], capture_output=True).returncode == 0:
        sys.exit(f"v{v} gibt es schon. Bitte COFFEE_VERSION in src/config.h erhöhen.")
    return head


def build(v, notes):
    pio = shutil.which("pio") or str(Path.home() / ".platformio/penv/bin/pio")
    shutil.rmtree(DIST, ignore_errors=True)
    DIST.mkdir()
    files = []
    for board, env in BOARDS.items():
        run(pio, "run", "-s", "-e", env)
        data = (ROOT / f".pio/build/{env}/firmware.bin").read_bytes()
        if len(data) > MAX_SIZE:
            sys.exit(f"{board}: Firmware ist zu groß ({len(data)} Bytes)")
        m = {"board": board, "version": v, "size": len(data), "sha256": hashlib.sha256(data).hexdigest(), "notes": notes}
        m["sig"] = sign(signed_text(m))
        if not verify(signed_text(m), m["sig"]):
            sys.exit(f"{KEY} passt nicht zum öffentlichen Schlüssel in {PUBLIC}")
        firmware, manifest = DIST / f"{board}-{v}.bin", DIST / f"{board}.json"
        firmware.write_bytes(data)
        manifest.write_text(json.dumps(m, ensure_ascii=False, indent=1) + "\n")
        files += [firmware, manifest]
        print(f"{board}: {len(data)} Bytes, Signatur geprüft")
    return files


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--init-key", action="store_true")
    p.add_argument("--de", help="Neuerungen auf Deutsch")
    p.add_argument("--en", help="Neuerungen auf Englisch")
    p.add_argument("--publish", action="store_true")
    a = p.parse_args()
    if a.init_key:
        return init_key()
    if not a.de or not a.en:
        p.error("--de und --en fehlen")
    if max(len(a.de.encode()), len(a.en.encode())) > MAX_NOTES:
        p.error(f"Neuerungen: höchstens {MAX_NOTES} Bytes je Sprache")
    if not KEY.exists():
        sys.exit(f"{KEY} fehlt: aus der Sicherung holen, beim ersten Mal --init-key")
    v = version()
    head = check_git(v) if a.publish else None
    files = build(v, {"de": a.de, "en": a.en})
    if not a.publish:
        return print(f"Version {v} liegt in {DIST}. Veröffentlichen mit --publish.")
    # gh legt erst einen Entwurf an und schaltet ihn mit allen Dateien frei: Geräte sehen nie ein halbes Release
    run("gh", "release", "create", f"v{v}", "--repo", REPO, "--target", head, "--title", f"Coffee Timer {v}", "--notes", f"{a.de}\n\n{a.en}", *files)
    print(f"Veröffentlicht: https://github.com/{REPO}/releases/tag/v{v}")


if __name__ == "__main__":
    main()
