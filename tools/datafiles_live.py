#!/usr/bin/env python3
"""Hidden-run check of PC data files in a mod (docs/MODS.md "PC data files the console reads differently"): a mod with a PC-layout
timecyc.dat (58 columns, the midday sky of weather 0 made red) and a melee.dat (the first unarmed hit made 10x stronger).
Boots the game hidden on its own control port with a scratch copy of the data, twice (`--mod 0` = no mod, `--mod 1` = the mod),
forces weather 0 at 12:00, saves a screenshot and prints the mean colour of the top of the picture (the sky) and `mods report`.
Both files are made from the disc image given (read only); nothing is written outside the scratch folder / --out.

    python3 tools/datafiles_live.py --exe build/sa --iso DISC.iso --data DIR_WITH_cache_mc0 --mod 0|1 [--out shot.png] [--port 47971]
"""
import argparse
import os
import re
import struct
import sys
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402
import pngio  # noqa: E402  PNG chunks / filters (tools/pngio.py)
import sa_disc  # noqa: E402
from datafiles_check import edit_row, pc_variant  # noqa: E402


def png_top_mean(path, fraction=0.2):
    d = open(path, "rb").read()
    idat, w, h, bd, ct = b"", 0, 0, 0, 0
    for t, body in pngio.chunks(d):
        if t == b"IHDR":
            w, h, bd, ct = struct.unpack(">IIBB", body[:10])
        elif t == b"IDAT":
            idat += body
    bpp = {2: 3, 6: 4}[ct]
    raw = zlib.decompress(idat)
    stride = w * bpp
    prev = bytearray(stride)
    sums, cnt, p = [0, 0, 0], 0, 0
    for y in range(int(h * fraction)):
        f = raw[p]
        line = bytearray(raw[p + 1:p + 1 + stride])
        p += 1 + stride
        pngio.unfilter_row(f, line, prev, bpp)
        prev = line
        for x in range(0, w, 4):
            for k in range(3):
                sums[k] += line[x * bpp + k]
            cnt += 1
    return tuple(round(s / cnt) for s in sums)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47971)
    ap.add_argument("--mod", type=int, default=1)
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    if gamectl.available(a.port):
        sys.exit("port %d already answers: pick a free --port" % a.port)
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env={"PS2X_CAPTURE_SIZE": "1280x960"}, keep=a.keep,
                           prefix="datafiles_live_", skip=("mods*", "recordings", "backups"), start=False, stop="terminate_wait",
                           grace=20.0, quit_timeout=None, kept_note="kept")
    work, data = g.work, g.data
    if a.mod:
        img = sa_disc.IsoImage(a.iso)
        tc = img.read_file(img.find("DATA/TIMECYC.DAT"))
        me = img.read_file(img.find("DATA/MELEE.DAT"))
        d = os.path.join(data, "mods", "Red Sky PC data", "data")
        os.makedirs(d)
        # midday (hour 4) of weather 0: sky top and bottom columns 9-14 -> 255 0 0 / 255 0 0
        t = tc
        for col, v in zip(range(9, 15), ("255", "0", "0", "255", "0", "0")):
            t = edit_row(t, 0, 4, col, v)
        open(os.path.join(d, "timecyc.dat"), "wb").write(pc_variant(t, extra=(1, 1, 1, 2, 2, 2)))
        m = re.sub(rb"(ATTACK1\s+5\.0\s+10\.0\s+0\.4\s+H\s+)6(\s)", rb"\g<1>60\2", me, count=1)
        assert m != me
        open(os.path.join(d, "melee.dat"), "wb").write(m)
        open(os.path.join(data, "mods", "Red Sky PC data", "mod.ini"), "w").write("[mod]\nname=Red Sky PC data\n")
    g.start()

    def cmd(c, t=60.0):
        return g.send(c, t)

    try:
        if not g.wait(240.0):
            sys.exit("game did not answer")
        if not g.wait_player(500):
            sys.exit("no player ped")
        time.sleep(3)
        cmd("trainer god 1")
        print(cmd("native 01B5 0"))   # FORCE_WEATHER_NOW: extra sunny LA
        print(cmd("native 00C0 12 0"))  # SET_TIME_OF_DAY 12:00
        time.sleep(6)
        shot = a.out or os.path.join(work, "shot.png")
        cmd("screenshot " + shot)
        print("sky top mean RGB:", png_top_mean(shot))
        print(cmd("mods report", 60.0).replace(" ;; ", "\n")[:1500])
        merged = os.path.join(data, "mods", ".cache", "merged", "DATA")
        for n in ("TIMECYC.DAT", "MELEE.DAT"):
            print(n, "merged file:", os.path.exists(os.path.join(merged, n)))
    finally:
        g.close()


if __name__ == "__main__":
    main()
