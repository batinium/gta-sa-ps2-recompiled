#!/usr/bin/env python3
"""Hidden-run check of DOORSEE (src/game/sa_moddraw.cpp, SA_MODDRAW_ZWRITE): an HD car door drawn while the game's ZBUF_1 has
depth writes off. The door of an HD car is two shells drawn in material order (painted outside, then the trim inside); without
depth writes the trim covers the paint and the door looks see-through from outside (inner trim visible, outer panel gone).
Starts the game hidden on its own control port with a scratch copy of the data and of the car mod folder(s), puts the player
in the car and points a fixed camera at its left door, then:

  1 door as drawn (`moddraw nozw off`)                               the reference
  2 the door part forced to no depth writes, fix off                 must differ from 1 (the bug is reproduced)
    (`moddraw nozw door_lf_ok`, `moddraw zwrite off`)
  3 the same forced state, fix on (`moddraw zwrite on`)              must match 1 again

    python3 tools/doorsee_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> \\
        --mods "<mods dir>/HD Universe GTA Vehicles - HD GTA Vehicles" "<mods dir>/HD Universe GTA Vehicles - HD vehiclestxd" \\
        [--car majestic --id 517 --part door_lf_ok] [--port 48970] [--shots DIR]

Measure: mean absolute difference (0..255, grey) of the door's screen region between the shots. Exits non-zero on a failure.
"""
import argparse
import math
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    sys.exit("needs Pillow (pip install pillow)")


def door_region(path, box):
    """The door area of a screenshot as a small grey image (box: fractions of the frame)."""
    im = Image.open(path).convert("L")
    w, h = im.size
    return im.crop((int(box[0] * w), int(box[1] * h), int(box[2] * w), int(box[3] * h))).resize((96, 48))


def mad(a, b):
    pa, pb = a.tobytes(), b.tobytes()  # mode L: one byte a pixel
    return sum(abs(x - y) for x, y in zip(pa, pb)) / len(pa)


# flag, default, type, help
ARGS = (("--car", "majestic", str, "model name the mod replaces"), ("--id", "517", str, "its vehicle model id"),
        ("--part", "door_lf_ok", str, "the PC door frame forced to no depth writes"), ("--shots", None, str, "keep the three screenshots here"),
        ("--min-bug", 2.5, float, "step 2 must differ from step 1 by at least this much"),
        ("--max-fixed", 1.0, float, "step 3 must match step 1 within this"))


def doorsee_args():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 48970, mods=True)
    for flag, default, kind, text in ARGS:
        ap.add_argument(flag, default=default, type=kind, help=text)
    a = ap.parse_args()
    if not a.mods:
        sys.exit("give the car mod folder(s) with --mods")
    return a


def main():
    a = doorsee_args()
    check = gamectl.Checks()
    shots = os.path.abspath(a.shots) if a.shots else None
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=a.mods, keep=a.keep, timeout=120) as g:
        def s(command, settle=0.0):
            r = g.send(command)
            time.sleep(settle)
            return r

        if not g.wait(900):
            sys.exit("game did not answer")
        if not g.wait_player(500):
            sys.exit("no player")
        work = shots or os.path.join(g.work, "doorsee")
        os.makedirs(work, exist_ok=True)
        s("trainer god 1")
        s("trainer neverwanted 1")
        s("trainer tp 2480 -1665 13.4", 8)  # Grove Street, outdoors
        s("native 00C0 8 0", 1)  # SET_TIME_OF_DAY 08:00
        check(s("trainer veh " + a.id, 8).startswith("ok"), "spawn %s with the player in it" % a.car)
        m = re.match(r"ok (-?\d+)", s("native 03C0 1 $"))  # STORE_CAR_PLAYER_IS_IN
        if not check(m is not None, "car handle"):
            sys.exit("FAILED: no car")
        h = m.group(1)
        x, y, z = [float(v) for v in re.findall(r"-?\d+\.\d+", s("native 00AA %s $ $ $" % h))[:3]]
        heading = float(re.findall(r"-?\d+\.\d+", s("native 0174 %s $" % h))[0])
        # 4.5 m out from the car's left side, 20 degrees towards the front (the car's local -x is (-cos h, -sin h))
        ang = math.radians(heading + 180.0 - 20.0)
        s("native 015F %.2ff %.2ff %.2ff 0.0f 0.0f 0.0f" % (x + 4.5 * math.cos(ang), y + 4.5 * math.sin(ang), z + 0.8))
        s("native 0160 %.2ff %.2ff %.2ff 2" % (x, y, z + 0.1), 1.5)  # POINT_CAMERA_AT_POINT
        steps = (("1_door", "moddraw nozw off;moddraw zwrite on"), ("2_nowrite_fixoff", "moddraw nozw %s;moddraw zwrite off" % a.part),
                 ("3_nowrite_fixon", "moddraw nozw %s;moddraw zwrite on" % a.part))
        files = {}
        for tag, commands in steps:
            for c in commands.split(";"):
                s(c)
            time.sleep(1.0)
            files[tag] = os.path.join(work, tag + ".png")
            s("screenshot " + files[tag], 0.5)
        s("moddraw nozw off")
        s("moddraw zwrite on")
        s("native 02EB")  # RESTORE_CAMERA_JUMPCUT
        box = (0.33, 0.47, 0.55, 0.70)  # the left door's panel in this framing (handle / armrest when broken)
        ok_ = all(os.path.exists(f) for f in files.values())
        if not check(ok_, "screenshots taken"):
            sys.exit("FAILED: no screenshots")
        r1, r2, r3 = (door_region(files[t], box) for t, _ in steps)
        d12, d13 = mad(r1, r2), mad(r1, r3)
        check(d12 >= a.min_bug, "2 no depth writes, fix off: the door differs from step 1 (%.2f >= %.1f; the trim shows through)" % (d12, a.min_bug))
        check(d13 <= a.max_fixed, "3 no depth writes, fix on: the door matches step 1 (%.2f <= %.1f)" % (d13, a.max_fixed))
        if shots:
            print("     shots: %s" % shots)
    if check.fails:
        sys.exit("FAILED: %d" % len(check.fails))
    print("all ok")


if __name__ == "__main__":
    main()
