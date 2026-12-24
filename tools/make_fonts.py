#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 uc-david
"""
Erzeugt die kantengeglätteten Schriften (VLW) für die Tab5-Oberfläche als
Binärdateien in assets/tab5/. Sie werden über board_build.embed_files
(platformio.ini) in die Firmware gelinkt; src/fonts_tab5.h deklariert sie.

Schrift: Inter (SIL Open Font License 1.1, https://github.com/rsms/inter).
Die variable Schriftdatei wird nicht im Repo mitgeführt:

    curl -L -o Inter.ttf "https://github.com/google/fonts/raw/main/ofl/inter/Inter%5Bopsz,wght%5D.ttf"
    python3 -m venv venv && venv/bin/pip install pillow
    venv/bin/python tools/make_fonts.py Inter.ttf

VLW-Format (Processing / TFT_eSPI / LovyanGFX), alle Werte int32 big-endian:
    Kopf:   Glyphenzahl, Version (11), Größe, 0, Oberlänge, Unterlänge
    je Glyphe: Unicode, Höhe, Breite, Vorschub, Abstand Oberkante über der
               Grundlinie, linker Abstand, 0
    danach die Glyphen als 8-Bit-Alpha-Bitmaps (Zeile für Zeile).
"""
import os
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

ASCII = "".join(chr(c) for c in range(0x20, 0x7F))
# Sonderzeichen, die in den Texten der Firmware vorkommen (plus etwas Reserve),
# dazu Latin-1 für Englisch, Französisch, Spanisch und Italienisch (é, ç, ñ, ¿ …)
LATIN1 = "".join(chr(c) for c in range(0xA1, 0x100) if c != 0xAD)
EXTRA = "°±·ÄÖÜßäöü–“„…→×²³€" + LATIN1 + "ŒœŸ‘’”«»"
TEXT = ASCII + EXTRA
DIGITS = " 0123456789.-:"

# Dateiname, Größe (px), Gewicht, Zeichensatz
FONTS = [
    ("small", 20, 400, TEXT),   # Hinweise, Zusatzinfos
    ("text", 26, 400, TEXT),    # Fließtext, Werte
    ("bold", 26, 600, TEXT),    # Beschriftungen, Buttons
    ("title", 34, 600, TEXT),   # Überschriften
    ("value", 60, 600, ASCII + "°–"),  # große Werte in Karten
    ("huge", 330, 600, DIGITS),  # Timer / Gewicht
    ("big", 220, 600, DIGITS),   # dasselbe, wenn die Zahl zu breit ist (z. B. 123.4 s)
]


def glyph(font, ch):
    """Rendert ein Zeichen. Liefert (Metrikwerte, Bitmap-Bytes)."""
    adv = int(round(font.getlength(ch)))
    l, t, r, b = font.getbbox(ch, anchor="ls")
    w, h = max(0, r - l), max(0, b - t)
    if ch == " " or w == 0 or h == 0:
        return (ord(ch), 0, 0, adv, 0, 0, 0), b""
    img = Image.new("L", (w, h), 0)
    ImageDraw.Draw(img).text((-l, -t), ch, font=font, fill=255, anchor="ls")
    if w > 255 or adv > 255 or not -128 <= l <= 127:
        raise SystemExit(f"Zeichen {ch!r} zu groß für VLW ({w}x{h}, Vorschub {adv})")
    return (ord(ch), h, w, adv, -t, l, 0), img.tobytes()


def make_vlw(path, size, weight, chars):
    font = ImageFont.truetype(path, size)
    font.set_variation_by_axes([min(32, max(14, size)), weight])
    ascent, descent = font.getmetrics()
    chars = sorted(set(chars), key=ord)
    metrics, bitmaps = [], []
    for ch in chars:
        m, bmp = glyph(font, ch)
        metrics.append(m)
        bitmaps.append(bmp)
    out = struct.pack(">6i", len(chars), 11, size, 0, ascent, descent)
    for m in metrics:
        out += struct.pack(">7i", *m)
    return out + b"".join(bitmaps)


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    ttf = sys.argv[1]
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    dst = os.path.join(root, "assets", "tab5")
    os.makedirs(dst, exist_ok=True)
    total = 0
    for name, size, weight, chars in FONTS:
        data = make_vlw(ttf, size, weight, chars)
        total += len(data)
        with open(os.path.join(dst, name + ".vlw"), "wb") as f:
            f.write(data)
        print(f"{name:6s} {size:4d} px  {len(set(chars)):4d} Zeichen  {len(data):8d} Byte")
    print(f"gesamt {total} Byte -> {dst}")


if __name__ == "__main__":
    main()
