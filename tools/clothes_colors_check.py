#!/usr/bin/env python3
"""The clothes builder's colour tree (src/game/sa_clothes_colors.h) against the game's own code, without a game: tests/clothes_colors/check.cpp runs
the machine code of your disc in a small interpreter and compares every answer and all memory. Then the builder's loops that mix three pictures and a
tattoo, and the order of a texture's pixels (src/game/sa_clothes_mix.h). The pixels: every texture of PLAYER.IMG (clothes, hair,
tattoos, faces) as it is and mixed out of three as the builder mixes thin, fat and muscle, then noise. Nothing from the disc is kept.

    python3 tools/clothes_colors_check.py [--iso SA.iso | --files DIR]     # some minutes; DIR: SLUS_209.46, CLOTHES.NM, PLAYER.IMG
    python3 tools/clothes_colors_check.py --quick                          # every eighth texture
    python3 tools/clothes_colors_check.py --break                          # ours with one step wrong: must be found

Exit: 0 all the same, 1 something differs, 2 the check itself failed."""
import argparse
import os
import random
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import toolchain  # noqa: E402
from sa_disc import IsoImage  # noqa: E402

RAM = 32 << 20
FILES = ("SLUS_209.46", "CLOTHES.NM", "PLAYER.IMG")
# how much of the thin, fat and muscle picture goes into the mix: all of one, and some between
MIXES = ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0), (0.5, 0.25, 0.25), (0.1, 0.7, 0.2), (0.37, 0.0, 0.63))


def disc_files(iso, folder):
    if folder:
        found = {n.upper(): n for n in os.listdir(folder)}
        missing = [n for n in FILES if n not in found]
        if missing:
            sys.exit("clothes_colors_check: not in %s: %s" % (folder, ", ".join(missing)))
        out = []
        for name in FILES:
            with open(os.path.join(folder, found[name]), "rb") as f:
                out.append(f.read())
        return out
    img = IsoImage(toolchain.find_iso(iso))
    at = {path.replace("\\", "/").rsplit("/", 1)[-1].split(";")[0].upper(): r for path, r in img.walk() if not r["dir"]}
    return [img.read_file(at[name]) for name in FILES]


def memory(elf, overlay):
    """What is in the game's memory with the builder loaded: the program's segments and the overlay."""
    ram = bytearray(RAM)
    start, count = struct.unpack_from("<I", elf, 28)[0], struct.unpack_from("<H", elf, 44)[0]
    for i in range(count):
        kind, off, addr, _, size = struct.unpack_from("<5I", elf, start + 32 * i)
        if kind == 1 and addr + size <= RAM:
            ram[addr:addr + size] = elf[off:off + size]
    magic, _, base, text, data = struct.unpack_from("<5I", overlay)
    if magic != 0x336F574D:
        sys.exit("clothes_colors_check: CLOTHES.NM is not an overlay")
    ram[base:base + 0x40 + text + data] = overlay[:0x40 + text + data]
    return bytes(ram)


def rwChunks(d, at, end):
    while at + 12 <= end:
        kind, size, _ = struct.unpack_from("<III", d, at)
        if at + 12 + size > end:
            return
        yield kind, at + 12, at + 12 + size
        at += 12 + size


def firstPicture(d, at, end):
    """The bytes the console is sent for one picture, headers aside: the first IMAGE packet of the data."""
    while at + 16 <= end:
        lo, hi = struct.unpack_from("<QQ", d, at)
        loops, form, regs = lo & 0x7FFF, lo >> 58 & 3, lo >> 60 or 16
        at += 16
        if form == 2:
            return d[at:min(end, at + 16 * loops)]
        at += 16 * loops * regs if form == 0 else (loops * regs * 8 + 15) & ~15
    return b""


def textures(img):
    """(name, 256 palette indices or so many, palette) for each texture with a palette of 256 colours."""
    for i in range(struct.unpack_from("<I", img, 4)[0]):
        off, a, b = struct.unpack_from("<IHH", img, 8 + 32 * i)
        name = img[16 + 32 * i:40 + 32 * i].split(b"\0")[0].decode("latin1").lower()
        if not name.endswith(".txd"):
            continue
        d = img[off * 2048:(off + max(a, b)) * 2048]
        for kind, s, e in rwChunks(d, 0, len(d)):
            if kind != 0x16:
                continue
            for native, ns, ne in rwChunks(d, s, e):
                raster = [c for c in rwChunks(d, ns, ne) if c[0] == 1] if native == 0x15 else []
                if len(raster) < 2:
                    continue
                parts = list(rwChunks(d, raster[1][1], raster[1][2]))
                w, h, depth, form = struct.unpack_from("<4I", d, parts[0][1])
                size, colours = struct.unpack_from("<2I", d, parts[0][1] + 48)
                at = parts[1][1]
                if depth != 8 or not colours:
                    continue
                if form & 0x20000:
                    idx, pal = firstPicture(d, at, at + size)[:w * h], firstPicture(d, at + size, at + size + colours)
                else:
                    idx, pal = d[at:at + w * h], d[at + size:at + size + colours]
                if len(pal) >= 1024 and idx:
                    yield name, idx, pal[:1024]


def coloursOf(pal):
    """The palette in the order of the indices (the console swaps bits 3 and 4 of them)."""
    return [pal[4 * k:4 * k + 4] for k in ((i & 0xE7) | (i & 8) << 1 | (i & 16) >> 1 for i in range(256))]


def streams(img, quick):
    every = list(textures(img))
    take = every[::8] if quick else every
    print("%d textures with a palette in PLAYER.IMG, %d used" % (len(every), len(take)))
    if not take:
        sys.exit("clothes_colors_check: no textures found")
    done = set()
    for name, idx, pal in take:
        if (idx, pal) not in done:
            done.add((idx, pal))
            c = coloursOf(pal)
            yield name, b"".join(c[i] for i in idx)
    rng = random.Random(1)
    for k in range(6 if quick else 60):
        a, (x, y, z) = rng.choice(every), MIXES[k % len(MIXES)]
        b, c = (rng.choice([t for t in every if len(t[1]) == len(a[1])]) for _ in range(2))
        pa, pb, pc = coloursOf(a[2]), coloursOf(b[2]), coloursOf(c[2])
        out = bytearray()
        for i, j, m in zip(a[1], b[1], c[1]):
            p, q, r = pa[i], pb[j], pc[m]
            out += bytes((int(p[0] * x + q[0] * y + r[0] * z) & 255, int(p[1] * x + q[1] * y + r[1] * z) & 255, int(p[2] * x + q[2] * y + r[2] * z) & 255, p[3]))
        yield "mix %s" % a[0], bytes(out)
    for k in range(4): # more colours than any texture has: the tree is full all the time
        yield "noise %d" % k, bytes(rng.randrange(256) for _ in range(4 * 32768))
    yield "one colour", bytes((9, 8, 7, 128)) * 300
    yield "all clear", bytes(4 * 300)


def mixes(img, quick):
    """three pictures of one size and a tattoo, how much of each, how many colours to keep"""
    sizes = {}
    for name, idx, pal in textures(img):
        if len(idx) % 1024 == 0:
            sizes.setdefault(len(idx), []).append((name, idx, pal))
    rng = random.Random(2)
    for k in range(16 if quick else 160):
        some = sizes[rng.choice(sorted(s for s in sizes if len(sizes[s]) > 3))]
        four = [rng.choice(some) for _ in range(4)]
        size, tattoo = len(four[0][1]), k & 1
        weights = MIXES[k % len(MIXES)] if k < 12 else [w / 1000.0 for w in (lambda f, m: (1000 - f - m, f, m))(*(rng.randrange(501) for _ in range(2)))]
        colours = b"".join(t[2] for t in four)
        if k % 5 == 4: # a palette and a tattoo of anything
            colours = bytes(rng.randrange(256) for _ in range(4096))
        yield struct.pack("<32s4I3f", four[0][0].encode()[:31], 128, size // 128, rng.choice((0x6C, 0xFF, 0x3C)), tattoo, *weights) + colours + b"".join(t[1] for t in four)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--iso")
    p.add_argument("--files")
    p.add_argument("--quick", action="store_true")
    p.add_argument("--break", dest="wrong", action="store_true")
    p.add_argument("--every", type=int, default=1024, help="pixels between two looks at all memory")
    a = p.parse_args()
    elf, overlay, img = disc_files(a.iso, a.files)
    exe = headless.build_test("clothes_colors_check", ["tests/clothes_colors/check.cpp"], exe_name="broken" if a.wrong else None, deps=["src/game/sa_clothes_colors.h", "src/game/sa_clothes_mix.h"],
                              flags=tuple(headless.FLAGS) + (("-DCLOTHES_COLORS_BREAK",) if a.wrong else ()))
    with tempfile.TemporaryDirectory(prefix="clothes_colors_") as tmp: # (the disc's bytes, gone afterwards)
        ram, pixels = os.path.join(tmp, "ram"), os.path.join(tmp, "pixels")
        with open(ram, "wb") as f:
            f.write(memory(elf, overlay))
        with open(pixels, "wb") as f:
            for name, rgba in streams(img, a.quick):
                f.write(struct.pack("<32sI", name.encode()[:31], len(rgba) // 4) + rgba)
        mixed = os.path.join(tmp, "mixes")
        with open(mixed, "wb") as f:
            for one in mixes(img, a.quick):
                f.write(one)
        code = subprocess.run([exe, ram, pixels, str(a.every), mixed]).returncode
    if a.wrong:
        print("the mistake was found" if code == 1 else "THE MISTAKE WAS NOT FOUND")
        return 0 if code == 1 else 1
    return code


if __name__ == "__main__":
    sys.exit(main())
