#!/usr/bin/env python3
"""Missions ask "has it stopped?" (01C1 for a car, 00EF and its like for CJ): is the answer the same at every frame rate?

    python3 tools/stopped_check.py --exe build/sa --iso ISO --data EMPTY_DIR [--rates s33.33,30,s7,s4] [--off] [--out DIR]

A script (tests/cleo/stopped.txt) asks both on every turn of a hidden game while a car rolls out, brakes, stands on a slope and is
pushed, and while CJ runs and stops. Rates: a frame cap, or s<ms> for a fixed step. The answers must be those of the first rate, in its order, and
the one about the car may be 50 ms at most behind its speed: when it comes to rest differs a little from run to run. --off: without the repair
(SA_TIMING_PHYS_STOPPED). Exit 1: a difference."""
import math
import os
import re
import struct
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cleo_asm  # noqa: E402
import gamectl  # noqa: E402
from school_check import PED_VEHICLE, PLAYER_PED, TIMER_MS, guest_bytes, load  # noqa: E402

SCRIPT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "cleo", "stopped.txt")
SCRIPT_SPACE, CJ, CAR = 0x6B1FF0, 43700, 43704
# standing on its wheels: a car set down higher falls asleep in the air
RUNWAY, SLOPE = (200.0, 2502.3, 16.37), (-2005.0, 1000.0, 60.0)
GAS, BRAKE, HAND = 0x4000, 0x8000, 0x0800
# name: (in a car, where, the pad by game time, how long, a push at this time)
COURSES = {
    "CJ runs": (False, None, "0:4000:0:-1,2500:0:0:0", 6000, 0),  # first: he never leaves the car again
    "rolls out": (True, None, "0:4000:0:0,2000:0:0:0", 9000, 0),
    "brakes": (True, None, "0:4000:0:0,2500:8000:0:0,3700:800:0:0,7000:0:0:0", 9000, 0),
    "on a slope": (True, SLOPE, "0:0:0:0", 6000, 0),
    "slope, handbrake": (True, SLOPE, "0:800:0:0", 4000, 0),
    "is pushed": (True, None, "0:0:0:0", 8000, 2000),
}


def stopped_mod(folder):
    mod = os.path.join(folder, "Stopped Test")
    os.makedirs(mod)
    with open(os.path.join(mod, "mod.ini"), "w") as fh:
        fh.write("[mod]\nname=Stopped Test\n")
    with open(SCRIPT) as src, open(os.path.join(mod, "stopped.cs"), "wb") as out:
        out.write(cleo_asm.assemble(src.read()))
    return mod


def word(g, address):
    return struct.unpack("<I", guest_bytes(g, address, 4))[0]


def play_course(g, name, rate, out):
    in_car, where, pad, last, push = COURSES[name]
    g.send("timing script")
    g.send("timing step 33.33")
    g.send("trainer tp %g %g %g" % (where or (RUNWAY[0] + 10, RUNWAY[1] + 8, RUNWAY[2] + 1)))
    time.sleep(2.5)
    ped = word(g, PLAYER_PED)
    if in_car:
        if "vmodel=-1" in g.send("trainer status"):  # one car for all: it moves with him, and no old one stands in its way
            g.send("trainer veh 445 drive")
        time.sleep(3)
    veh = word(g, ped + PED_VEHICLE)
    if in_car and not where:  # facing west, 300 m free ahead
        g.send("poke 0x%x %s" % (word(g, veh + 0x14), struct.pack("<16f", 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, *RUNWAY, 1).hex()))
        g.send("poke 0x%x %s" % (veh + 0x44, struct.pack("<6f", *[0.0] * 6).hex()))
        time.sleep(1.5)
    g.send("timing step 0")
    g.send("timing step " + rate[1:] if rate[0] == "s" else "timing cap " + rate)
    time.sleep(1)
    before = g.send("timing phys")
    g.send("timing script " + pad)
    g.send("timing trace 100000 v:d4,a:%x,a:%x,a:%x" % tuple(SCRIPT_SPACE + v for v in (CJ, CAR, CAR + 4)))
    pushed, begin = False, word(g, TIMER_MS)
    while (now := word(g, TIMER_MS) - begin) < last:
        if push and not pushed and now >= push:  # as another car's bumper would
            g.send("poke 0x%x %s" % (veh + 0x44, struct.pack("<2f", 0.05, 0.0).hex()))
            pushed = True
        time.sleep(0.004)
    path = os.path.join(out, "%s_%s.csv" % (name.replace(" ", "_").replace(",", ""), rate))
    g.send("timing tracedump " + path)
    g.send("timing trace 0")
    g.send("timing script")
    counts = [[int(v) for v in re.search(r"asked=(\d+) other=(\d+)", s).groups()] for s in (before, g.send("timing phys"))]
    return load(path), [b - a for a, b in zip(*counts)]


def changes(rows, key):
    """[(game time, answer)]: when the answer became another. The trace writes a whole number as the float of its bits"""
    raw = [(r["t"], struct.unpack("<I", struct.pack("<f", r[key]))[0]) for r in rows]
    return [v for i, v in enumerate(raw) if not i or v[1] != raw[i - 1][1]]


def answer_delay(rows, key):
    """the longest the answer went against the vehicle's speed (0.5 m/s is the game's limit), ms of the game"""
    worst, since = 0.0, None
    for a, b in zip(rows, rows[1:]):
        slow = math.dist([a[c] for c in "xyz"], [b[c] for c in "xyz"]) * 1000 <= 0.5 * max(b["t"] - a["t"], 1)
        yes = struct.unpack("<I", struct.pack("<f", b[key]))[0] == 1
        since = None if slow == yes else a["t"] if since is None else since
        worst = max(worst, b["t"] - since if since is not None else 0.0)
    return worst


def main():
    ap = gamectl.hidden_parser(__doc__, 47910, save="outside")
    ap.add_argument("--rates", default="s33.33,30,s7,s4")
    ap.add_argument("--courses", default=",".join(k.replace(",", "") for k in COURSES))
    ap.add_argument("--off", action="store_true")
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    bad = 0
    with tempfile.TemporaryDirectory(prefix="stopped_") as tmp:
        out = os.path.abspath(a.out or tmp)
        os.makedirs(out, exist_ok=True)
        with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=[stopped_mod(tmp)], env={"SA_TRAINER_DEBUG": "1"}, prefix="stopped_", save=a.save) as g:
            g.boot()
            print(g.save_state(), flush=True)
            g.send("trainer god 1")
            g.send("trainer neverwanted 1")  # an arrest takes him out of the car
            for density in ("01EB", "03DE"):  # no traffic, nobody: they drive into the car
                g.send("native %s 0f" % density)
            if a.off:
                g.send("timing phys stopped 0")
            for name in COURSES:
                if name.replace(",", "") not in a.courses.split(","):
                    continue
                reference = None
                for rate in a.rates.split(","):
                    rows, (asked, other) = play_course(g, name, rate, out)
                    seen = changes(rows, "w2" if COURSES[name][0] else "w1")
                    reference = reference or seen
                    late = [round(b[0] - c[0]) for b, c in zip(seen, reference)]
                    slow = answer_delay(rows, "w2") if COURSES[name][0] else 0.0  # on foot the game asks his animations
                    good = slow <= 50 and [v[1] for v in seen] == [v[1] for v in reference] and all(v[1] for v in seen)
                    bad += not good
                    print("%-17s %6s fps %5.1f %s  answers %s  against the first %s  behind the car's speed %d ms, asked %d, corrected %d" % (
                        name, rate, 1000 * len(rows) / max(rows[-1]["t"], 1), "ok   " if good else "OTHER",
                        " ".join("%d:%s" % (t, "-yn"[v] if 0 <= v < 3 else v) for t, v in seen[:12]), late[:12], slow, asked, other), flush=True)
            print(g.send("timing phys"))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
