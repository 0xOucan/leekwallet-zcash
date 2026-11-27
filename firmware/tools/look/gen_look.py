#!/usr/bin/env python3
"""The RP2350 touch board's look: the boot logo and the pixel icons, as C.

    python3 -I tools/look/gen_look.py                 regenerate the C files
    python3 -I tools/look/gen_look.py --check         exit 1 if they are stale
    python3 -I tools/look/gen_look.py --import-logo "<Vasija abierta con llave y tapa suspendida.png>"

Inputs, both committed beside this script:

  logo-grid.txt  the LeekWallet pot with its key, as a grid of characters:
                 '.' background, '+' glow, '#' pot and lid, 'k' the key.
                 --import-logo makes it from the source picture (a white
                 logo on transparent, never copied into the repo): luminance
                 x alpha -> threshold -> drop specks -> crop -> box-downsample
                 to LOGO_W wide -> the key is the connected white part under
                 KEY_SEED -> a one-cell glow ring around everything lit.
                 It needs Pillow; regenerating the C does not.
  icons.txt      the icons as ASCII art, 12x12 at most, '#' lit: drawn at 2x
                 on the panel, so one art pixel is a 2-px stroke, the stroke
                 of Spleen 16x32.

Outputs (ports/rp2350/look/): look-art.h (the icon enum, sizes) and
look-art.c (the logo at 2 bits a pixel, the icons at 1 bit a pixel, rows
MSB first).
"""
import sys
from collections import deque
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE.parent.parent / "ports" / "rp2350" / "look"
LOGO_TXT = HERE / "logo-grid.txt"
ICONS_TXT = HERE / "icons.txt"

LOGO_W = 72                 # grid cells across; 144 px at 2x
WORK_W = 576                # the picture is reduced to this first (8 per cell)
KEY_SEED = (0.55, 0.505)    # a point on the key's shaft, as fractions of the picture
SPECK = 40                  # connected parts smaller than this (work px) are noise
GLOW = 1                    # glow ring, in cells


def import_logo(png):
    from PIL import Image  # only here: the build never needs Pillow

    im = Image.open(png).convert("RGBA")
    sx, sy = int(KEY_SEED[0] * WORK_W), int(KEY_SEED[1] * im.height * WORK_W / im.width)
    im = im.resize((WORK_W, im.height * WORK_W // im.width), Image.BOX)
    w, h = im.size
    px = im.load()
    lit = [[(px[x, y][0] + px[x, y][1] + px[x, y][2]) / 3 * px[x, y][3] / 255 > 128
            for x in range(w)] for y in range(h)]

    # Connected white parts: drop specks, find the key.
    label = [[-1] * w for _ in range(h)]
    sizes = []
    for y in range(h):
        for x in range(w):
            if not lit[y][x] or label[y][x] >= 0:
                continue
            n = len(sizes)
            q = deque([(x, y)])
            label[y][x] = n
            count = 0
            while q:
                a, b = q.popleft()
                count += 1
                for c, d in ((a + 1, b), (a - 1, b), (a, b + 1), (a, b - 1)):
                    if 0 <= c < w and 0 <= d < h and lit[d][c] and label[d][c] < 0:
                        label[d][c] = n
                        q.append((c, d))
            sizes.append(count)
    key = -1
    for r in range(12):
        for dy in range(-r, r + 1):
            for dx in range(-r, r + 1):
                x, y = sx + dx, sy + dy
                if key < 0 and 0 <= x < w and 0 <= y < h and label[y][x] >= 0:
                    key = label[y][x]
    if key < 0:
        sys.exit("no key under KEY_SEED")
    for y in range(h):
        for x in range(w):
            if lit[y][x] and sizes[label[y][x]] < SPECK:
                lit[y][x] = False

    xs = [x for y in range(h) for x in range(w) if lit[y][x]]
    ys = [y for y in range(h) for x in range(w) if lit[y][x]]
    x0, x1, y0, y1 = min(xs), max(xs) + 1, min(ys), max(ys) + 1
    cell = (x1 - x0) / LOGO_W
    gh = round((y1 - y0) / cell)
    grid = []
    for gy in range(gh):
        row = []
        for gx in range(LOGO_W):
            ax, bx = x0 + int(gx * cell), x0 + int((gx + 1) * cell)
            ay, by = y0 + int(gy * cell), min(y1, y0 + int((gy + 1) * cell))
            n = on = k = 0
            for y in range(ay, max(by, ay + 1)):
                for x in range(ax, max(bx, ax + 1)):
                    n += 1
                    if lit[y][x]:
                        on += 1
                        k += label[y][x] == key
            row.append("." if on * 2 < n else ("k" if k * 2 >= on else "#"))
        grid.append(row)

    # The glow: GLOW cells around everything lit, except in the thin dark
    # lines that draw the pot's bands and the key's ring (a cell with lit
    # cells close on two opposite sides), which stay dark.
    pad = GLOW
    gw, gh = LOGO_W + 2 * pad, gh + 2 * pad
    big = [["."] * gw for _ in range(gh)]
    for y, row in enumerate(grid):
        for x, c in enumerate(row):
            big[y + pad][x + pad] = c

    def lit_at(x, y):
        return 0 <= y < gh and 0 <= x < gw and big[y][x] != "."

    def in_line(x, y):
        for dx, dy in ((1, 0), (0, 1), (1, 1), (1, -1)):
            if (any(lit_at(x + k * dx, y + k * dy) for k in (1, 2, 3)) and
                    any(lit_at(x - k * dx, y - k * dy) for k in (1, 2, 3))):
                return True
        return False

    out = [r[:] for r in big]
    for y in range(gh):
        for x in range(gw):
            if big[y][x] != "." or in_line(x, y):
                continue
            if any(lit_at(x + dx, y + dy) for dy in range(-GLOW, GLOW + 1)
                   for dx in range(-GLOW, GLOW + 1)):
                out[y][x] = "+"
    LOGO_TXT.write_text(
        "# The LeekWallet pot and key for the RP2350 boot screen, made by\n"
        "# gen_look.py --import-logo from \"Vasija abierta con llave y tapa suspendida.png\".\n"
        "# '.' background, '+' glow, '#' pot and lid, 'k' key. Do not edit by hand.\n"
        + "\n".join("".join(r) for r in out) + "\n")
    print(f"{LOGO_TXT.name}: {gw}x{gh}")


def read_grid(path):
    return [l.rstrip("\n") for l in path.read_text().splitlines() if l and not l.startswith("#")]


def read_icons(path):
    icons, name = {}, None
    for line in path.read_text().splitlines():
        line = line.rstrip()
        if not line or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]"):
            name = line[1:-1]
            icons[name] = []
        else:
            icons[name].append(line)
    for n, rows in icons.items():
        w = max(len(r) for r in rows)
        if w > 12 or len(rows) > 12:
            sys.exit(f"icon {n} is {w}x{len(rows)}, more than 12x12")
        if any(set(r) - set(".#") for r in rows):
            sys.exit(f"icon {n}: only '.' and '#'")
    return icons


def c_bytes(data, indent="    ", per=16):
    lines = []
    for i in range(0, len(data), per):
        lines.append(indent + ", ".join(f"0x{b:02x}" for b in data[i:i + per]) + ",")
    return "\n".join(lines)


def generate():
    logo = read_grid(LOGO_TXT)
    lw, lh = len(logo[0]), len(logo)
    if any(len(r) != lw for r in logo):
        sys.exit("logo-grid.txt rows differ in length")
    code = {".": 0, "+": 1, "#": 2, "k": 3}
    stride = (lw + 3) // 4
    logo_bytes = []
    for row in logo:
        vals = [code[c] for c in row] + [0] * (stride * 4 - lw)
        for i in range(0, len(vals), 4):
            logo_bytes.append(vals[i] << 6 | vals[i + 1] << 4 | vals[i + 2] << 2 | vals[i + 3])

    icons = read_icons(ICONS_TXT)
    names = list(icons)
    icon_bytes = []
    table = []
    for n in names:
        rows = icons[n]
        w, h = max(len(r) for r in rows), len(rows)
        table.append((n, w, h, len(icon_bytes)))
        for r in rows:
            r = r.ljust(w, ".")
            v = 0
            for i, c in enumerate(r):
                if c == "#":
                    v |= 0x800 >> i
            icon_bytes += [v >> 4, (v & 0xF) << 4]

    hdr = f"""/* Generated by tools/look/gen_look.py from logo-grid.txt and icons.txt.
 * Do not edit by hand. */
#ifndef LEEK_LOOK_ART_H
#define LEEK_LOOK_ART_H

#include <stdint.h>

/* The boot logo, LOOK_LOGO_W x LOOK_LOGO_H cells, 2 bits a cell, four cells a
 * byte, the leftmost in the top bits: 0 background, 1 glow, 2 pot, 3 key. */
#define LOOK_LOGO_W      {lw}
#define LOOK_LOGO_H      {lh}
#define LOOK_LOGO_STRIDE {stride}
extern const uint8_t look_logo[LOOK_LOGO_H * LOOK_LOGO_STRIDE];

/* The icons: up to 12x12, a row in two bytes, MSB the leftmost pixel. */
typedef enum {{
{chr(10).join(f"    LOOK_ICON_{n}," for n in names)}
    LOOK_ICON_COUNT,
    LOOK_ICON_NONE = -1,
}} LookIcon;

typedef struct {{ uint8_t w, h; uint16_t offset; }} LookIconInfo;
extern const LookIconInfo look_icon_info[LOOK_ICON_COUNT];
extern const uint8_t look_icon_bits[{len(icon_bytes)}];

#endif
"""
    src = f"""/* Generated by tools/look/gen_look.py from logo-grid.txt and icons.txt.
 * Do not edit by hand. */
#include "look-art.h"

const uint8_t look_logo[LOOK_LOGO_H * LOOK_LOGO_STRIDE] = {{
{c_bytes(logo_bytes)}
}};

const LookIconInfo look_icon_info[LOOK_ICON_COUNT] = {{
{chr(10).join(f"    [LOOK_ICON_{n}] = {{{w}, {h}, {off}}}," for n, w, h, off in table)}
}};

const uint8_t look_icon_bits[{len(icon_bytes)}] = {{
{c_bytes(icon_bytes)}
}};
"""
    return {"look-art.h": hdr, "look-art.c": src}


def main():
    args = sys.argv[1:]
    if args[:1] == ["--import-logo"]:
        import_logo(args[1])
        args = args[2:]
    files = generate()
    if args == ["--check"]:
        stale = [n for n, t in files.items() if not (OUT / n).exists() or (OUT / n).read_text() != t]
        if stale:
            print("stale:", ", ".join(stale))
            sys.exit(1)
        return
    OUT.mkdir(parents=True, exist_ok=True)
    for n, t in files.items():
        (OUT / n).write_text(t)
        print(f"wrote {OUT / n}")


if __name__ == "__main__":
    main()
