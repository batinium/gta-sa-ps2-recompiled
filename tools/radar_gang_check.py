#!/usr/bin/env python3
"""Hidden check of the minimap's gang territory overlay (src/game/sa_hud.cpp `elementOf`, the flat ZTST-2 polygons of the radar).

    python3 tools/radar_gang_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/> [--out report.json] [--shots DIR]

Starts the game hidden (PS2X_HIDDEN, SA_TRAINER_DEBUG=1, own control port, a copy of the data dir), stands CJ in Grove Street and forces the
overlay on: byte 0x6FF98D (the overlay's switch; 0 in a fresh run) and the rectangle of zone 151 (GAN1, a Grove Street zone with a colour,
type 1) put around the radar's own centre (the radar centre $gp+0x860 / +0x864; the game's in-view test compares zone rectangles with
the 3x3 radar tiles around it). Then for 4:3, 16:9 and 21:9 with the HUD layouts 4:3 / stretch / screen edges it takes three pictures:
four pictures: overlay on, `hud radargang 0` (the old rule: overlay left at the 4:3 spot), overlay switched off (0x6FF98D = 0) and
`hud hide radar`. Checks: the overlay's pixels (on vs off) lie inside the radar's pixel rectangle (off vs radar hidden) in every cell,
and with `hud radargang 0` they do not where the radar has moved (layout 2 at 16:9 / 21:9; the check can fail).
Exits non-zero on a failure. Screenshots (game pictures) are only kept with --shots, never put them in git.
"""
import argparse
import json
import os
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

ASPECTS = [(43, 4 / 3), (169, 16 / 9), (219, 21 / 9)]  # display.aspect code, ratio
HUDS = (0, 1, 2)  # 4:3, stretch, screen edges
ZONE_GAN1 = 151
ZONE_TABLE = 0x7B7800  # x 32 bytes; +0x10 x1, +0x12 y1, +0x16 x2, +0x18 y2 (shorts)


def bbox_of(mask, w, h):
    xs0, ys0, xs1, ys1 = w, h, -1, -1
    n = 0
    for y in range(h):
        row = mask[y]
        for x in range(w):
            if row[x]:
                n += 1
                xs0, xs1 = min(xs0, x), max(xs1, x)
                ys0, ys1 = min(ys0, y), max(ys1, y)
    return (xs0, ys0, xs1, ys1, n) if n else None


def diff_mask(a, b, w, h, thr=40):
    # only the lower-left of the picture (the radar's corner at every layout); CJ's idle animation moves in the middle
    pa, pb = a.load(), b.load()
    return [[x < 0.36 * w and y > 0.62 * h and (abs(pa[x, y][0] - pb[x, y][0]) + abs(pa[x, y][1] - pb[x, y][1]) + abs(pa[x, y][2] - pb[x, y][2])) > thr for x in range(w)] for y in range(h)]


def inside(inner, outer, tol):
    return inner[0] >= outer[0] - tol and inner[1] >= outer[1] - tol and inner[2] <= outer[2] + tol and inner[3] <= outer[3] + tol


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47975, keep=False, required=False)
    ap.add_argument("--out")
    ap.add_argument("--shots")
    a = ap.parse_args()
    if not (a.exe and a.iso and a.data):
        ap.error("--exe, --iso and --data are needed")
    from PIL import Image

    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env={"PS2X_CAPTURE_SIZE": "1280x720", "SA_TRAINER_DEBUG": "1"},
                           keep=bool(a.shots), prefix="radar_gang_", skip=("mods*", "recordings"), stop="kill", grace=1.0,
                           kept_note=None, timeout=60.0)
    shots = a.shots or os.path.join(g.work, "shots")
    os.makedirs(shots, exist_ok=True)
    c = g.send
    check = gamectl.Checks("  ")
    fails, report = check.fails, []

    try:
        g.boot(3000.0)
        c("trainer god 1")
        c("trainer weather 1")
        c("trainer time 12 0 freeze")
        c("trainer tp 2488 -1666 13")
        time.sleep(8)
        c("trainer poke 0x6FF98C 0x01000101")  # the overlay's switch on
        # a Grove zone rectangle around the radar's own centre (the radar's space: $gp+0x860 / +0x864 as floats)
        ws = [int(x, 16) for x in c("trainer peek 0x66B950 2").split()[1:]]
        gx, gy = struct.unpack("<ff", struct.pack("<II", *ws))
        base = ZONE_TABLE + 32 * ZONE_GAN1 + 0x10
        w = [int(x, 16) for x in c("trainer peek 0x%X 3" % base).split()[1:]]
        b = bytearray(b"".join(struct.pack("<I", x) for x in w))
        half = 2000  # covers the whole radar: the overlay then fills the radar disc
        struct.pack_into("<hhhh", b, 0, int(gx - half), int(gy - half), 0, int(gx + half))  # x1 y1 (z1 kept below) x2
        # layout of the 12 bytes: +0 x1, +2 y1, +4 z1, +6 x2, +8 y2
        old = bytearray(b"".join(struct.pack("<I", x) for x in w))
        struct.pack_into("<h", b, 4, struct.unpack_from("<h", old, 4)[0])
        struct.pack_into("<h", b, 6, int(gx + half))
        struct.pack_into("<h", b, 8, int(gy + half))
        for i in range(3):
            c("trainer poke 0x%X 0x%X" % (base + 4 * i, struct.unpack_from("<I", b, 4 * i)[0]))
        time.sleep(1.5)
        print("zone 151 forced around (%.0f, %.0f)" % (gx, gy))
        for code, ratio in ASPECTS:
            for hud in HUDS:
                c("setting display.aspect %d" % code)
                c("setting display.hud %d" % hud)
                time.sleep(1.5)
                paths = {}
                # on: overlay on, fix on; old: overlay on, fix off; off: overlay switched off (0x6FF98D = 0); nor: radar hidden
                for tag, sw, rg, hide in (("on", 1, 1, "none"), ("old", 1, 0, "none"), ("off", 0, 1, "none"), ("nor", 1, 1, "radar")):
                    c("trainer poke 0x6FF98C 0x%s" % ("01000101" if sw else "01000001"))
                    c("hud radargang %d" % rg)
                    c("hud hide %s" % hide)
                    time.sleep(1.0)
                    p = os.path.join(shots, "rg_%d_%d_%s.png" % (code, hud, tag))
                    c("screenshot " + p)
                    paths[tag] = p
                c("hud hide none")
                c("hud radargang 1")
                c("trainer poke 0x6FF98C 0x01000101")
                im = {k: Image.open(v).convert("RGB") for k, v in paths.items()}
                w_, h_ = im["on"].size
                ov = bbox_of(diff_mask(im["on"], im["off"], w_, h_), w_, h_)  # the overlay with the fix
                oldov = bbox_of(diff_mask(im["old"], im["off"], w_, h_), w_, h_)  # the overlay with the old rule
                rad = bbox_of(diff_mask(im["off"], im["nor"], w_, h_), w_, h_)  # the radar's rectangle
                entry = {"aspect": code, "hud": hud, "overlay_fixed": ov, "overlay_old": oldov, "radar": rad}
                report.append(entry)
                print("aspect %d hud %d: radar %s, overlay (fix) %s, overlay (old rule) %s" % (code, hud, rad, ov, oldov))
                check(rad is not None and rad[4] > 500, "aspect %d hud %d: the radar is on the picture" % (code, hud))
                check(ov is not None and ov[4] > 200, "aspect %d hud %d: the overlay is drawn (%s)" % (code, hud, ov))
                if rad and ov:
                    check(inside(ov, rad, 2), "aspect %d hud %d: the overlay lies inside the radar's rectangle (overlay %s, radar %s)" % (code, hud, ov, rad))
                if hud == 2 and code != 43 and rad and oldov:
                    check(not inside(oldov, rad, 2), "aspect %d hud 2: with `hud radargang 0` the overlay is outside the radar (%s; the check can fail)" % (code, oldov))
    finally:
        g.stop()
        if a.out:
            with open(a.out, "w") as f:
                json.dump(report, f, indent=1)
        g.cleanup()
    print("FAILED: %d" % len(fails) if fails else "all ok")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
