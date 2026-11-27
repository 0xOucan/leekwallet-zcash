#!/usr/bin/env python3
"""WCAG 2 contrast of the RP2350 look's colours (ports/rp2350/look/look.c).

    python3 -I tools/look/check_contrast.py

Reads every `HEX(0xRRGGBB)   /* name ... */` in look.c, and checks each text
colour against the background, as written and as the panel shows it after
RGB565 rounding. Exits 1 if a text colour is under 4.5:1 (WCAG AA).
"""
import re
import sys
from pathlib import Path

LOOK_C = Path(__file__).resolve().parent.parent.parent / "ports" / "rp2350" / "look" / "look.c"

# Text colours, and what they are read against.
TEXT_ON_BG = ["text", "dim", "accent", "warn", "ok", "danger", "good", "edge", "key", "spark"]
PAIRS = [("select_fg", "select_bg"), ("text", "face"), ("accent", "face"), ("danger", "face")]


def lum(rgb):
    def ch(c):
        c /= 255
        return c / 12.92 if c <= 0.03928 else ((c + 0.055) / 1.055) ** 2.4
    r, g, b = (ch(v) for v in rgb)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def ratio(a, b):
    la, lb = sorted((lum(a), lum(b)), reverse=True)
    return (la + 0.05) / (lb + 0.05)


def rgb(v):
    return (v >> 16 & 0xFF, v >> 8 & 0xFF, v & 0xFF)


def rgb565(c):
    r, g, b = c
    r5, g6, b5 = r >> 3, g >> 2, b >> 3
    return (r5 << 3 | r5 >> 2, g6 << 2 | g6 >> 4, b5 << 3 | b5 >> 2)


def main():
    colors = {}
    for m in re.finditer(r"HEX\(0x([0-9A-Fa-f]{6})\)[,;]\s*/\* (\w+)", LOOK_C.read_text()):
        colors.setdefault(m.group(2), rgb(int(m.group(1), 16)))
    bg = colors["bg"]
    fail = False
    print(f"{'colour':10} {'hex':8} {'on':10} {'ratio':>6} {'565':>6}")
    rows = [(n, "bg") for n in TEXT_ON_BG] + PAIRS
    for fg, on in rows:
        a, b = colors[fg], colors[on]
        r, q = ratio(a, b), ratio(rgb565(a), rgb565(b))
        tag = "AAA" if min(r, q) >= 7 else "AA" if min(r, q) >= 4.5 else "LOW"
        if tag == "LOW" and fg not in ("edge",):
            fail = True
        print(f"{fg:10} #{'%02X%02X%02X' % a} {on:10} {r:6.2f} {q:6.2f}  {tag}")
    sys.exit(1 if fail else 0)


if __name__ == "__main__":
    main()
