#!/usr/bin/env python3
"""Makes a texture mod for testing texture replacement (docs/MODS.md "Textures"): plainly recognisable images, made here
(no game data), named after textures of the game.

    python3 tools/tests/make_texmod_test.py <mods folder> NAME [NAME ...] [--mod texmod-test] [--size 256]
        [--dict DICT] [--format png|tga|dds] [--alpha]

Each NAME becomes <mods folder>/<mod>/NAME.<format> (with --dict: <mod>/DICT.txd/NAME.<format>, which replaces NAME only in
that dictionary). The picture: a magenta / yellow checkerboard with a cyan diagonal cross and a black border, one colour
set per NAME (the n-th name shifts the hues), so each replaced texture is told apart in a screenshot. --alpha makes the
left half 50% transparent (alpha tests). PNGs are written with zlib only (standard library).

Find texture names with the control command `texmod find <dictionary or texture>` (`texmod probe on` / `texmod probe`
lists the dictionaries drawn now).
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import pngio  # noqa: E402  PNG writer (tools/pngio.py)


def colours(n):
    sets = [((255, 0, 255), (255, 230, 0), (0, 230, 255)),
            ((0, 200, 0), (255, 255, 255), (255, 0, 0)),
            ((255, 120, 0), (0, 0, 255), (255, 255, 255)),
            ((255, 0, 0), (255, 255, 255), (0, 0, 0))]
    return sets[n % len(sets)]


def picture(size, n, alpha):
    a, b, line = colours(n)
    px = []
    cell = max(4, size // 8)
    for y in range(size):
        row = []
        for x in range(size):
            c = a if ((x // cell) + (y // cell)) % 2 == 0 else b
            if abs(x - y) < size // 32 + 1 or abs(x + y - size + 1) < size // 32 + 1:
                c = line
            if x < size // 32 + 1 or y < size // 32 + 1 or x >= size - size // 32 - 1 or y >= size - size // 32 - 1:
                c = (0, 0, 0)
            al = 128 if alpha and x < size // 2 else 255
            row.append((c[0], c[1], c[2], al))
        px.append(row)
    return px


def write_png(path, px):
    h, w = len(px), len(px[0])
    raw = b"".join(b"\x00" + bytes(v for p in row for v in p) for row in px)

    data = pngio.encode(w, h, raw, colour=6)
    open(path, "wb").write(data)


def write_tga(path, px):
    h, w = len(px), len(px[0])
    head = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, w, h, 32, 0x28)  # top-left origin, 8 alpha bits
    body = bytes(v for row in px for (r, g, b, a) in row for v in (b, g, r, a))
    open(path, "wb").write(head + body)


def write_dds(path, px):
    h, w = len(px), len(px[0])
    pf = struct.pack("<IIIIIIII", 32, 0x41, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)  # RGB + alpha, BGRA order
    head = struct.pack("<4sIIIIIII", b"DDS ", 124, 0x100F, h, w, w * 4, 0, 1) + b"\0" * 44 + pf + struct.pack("<IIIII", 0x1000, 0, 0, 0, 0)
    body = bytes(v for row in px for (r, g, b, a) in row for v in (b, g, r, a))
    open(path, "wb").write(head + body)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mods")
    ap.add_argument("names", nargs="+")
    ap.add_argument("--mod", default="texmod-test")
    ap.add_argument("--size", type=int, default=256)
    ap.add_argument("--dict", default="")
    ap.add_argument("--format", choices=("png", "tga", "dds"), default="png")
    ap.add_argument("--alpha", action="store_true")
    a = ap.parse_args()
    folder = os.path.join(a.mods, a.mod, a.dict + ".txd") if a.dict else os.path.join(a.mods, a.mod)
    os.makedirs(folder, exist_ok=True)
    ini = os.path.join(a.mods, a.mod, "mod.ini")
    if not os.path.exists(ini):
        open(ini, "w").write("name=Texture mod test\ncategory=texture\ndescription=Generated test pictures\n")
    for i, name in enumerate(a.names):
        px = picture(a.size, i, a.alpha)
        path = os.path.join(folder, name + "." + a.format)
        {"png": write_png, "tga": write_tga, "dds": write_dds}[a.format](path, px)
        print(path)


if __name__ == "__main__":
    main()
