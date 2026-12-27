#!/usr/bin/env python3
"""Drives car, bike, truck, boat and plane in one hidden game while EE checkpoints cut the vehicles' controls short: does the game go on?

    python3 tools/checkpoint_drive_check.py --exe build/sa --iso ISO --data EMPTY_DIR [--step 7] [--minutes 10] [--cut] [--off] [--only plane]

--cut: a checkpoint is due in every control (`timing phys cuttest 1`). --off: as before the return pad and the uncut calls (SA_TIMING_PHYS_PAD=0). The pad's input is
drawn from a fixed seed. Exit 1: the game's clock stood still for 15 s, the game ended, a vehicle's place is no number, or --cut cut less than half of them."""
import math
import os
import random
import re
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from school_check import PED_VEHICLE, PLAYER_PED, TIMER_MS, guest_bytes  # noqa: E402

PLACES = {"car": (445, (2050.0, 1000.0, 11.5)), "bike": (522, (2050.0, 1100.0, 11.5)), "truck": (403, (2050.0, 900.0, 12.5)),
          "boat": (446, (300.0, -2300.0, 1.0)), "plane": (476, (300.0, 2502.3, 18.0))}
TURN = 10000  # ms of the game per piece of input


TAKE_OFF = "0:4000:0:0,7000:4000:0:0.6,8500:4000:0:0.1"


def word(g, address):
    return struct.unpack("<I", guest_bytes(g, address, 4))[0]


def pad(rng, kind):
    """a piece of input: gas most of the time, corners, brakes, the handbrake, the stick up and down"""
    steps, at = [], 0
    while at < TURN:
        gas = rng.choice((0x4000,) * 5 + (0x8000, 0x4800, 0)) if kind != "plane" else 0x4000
        steps.append("%d:%x:%g:%g" % (at, gas, rng.choice((0, 0, -1, 1, -0.6, 0.6)), rng.choice((0, 0, 0.6, -0.4) if kind in ("bike", "plane") else (0,))))
        at += rng.randrange(700, 2500)
    return ",".join(steps)


def control_counts(g):
    return {k: int(v) for k, v in re.findall(r"(controls|cut|lost|inputscut)=(\d+)", g.send("timing phys"))}


def to_start(g, kind):
    g.send("trainer tp %g %g %g" % PLACES[kind][1])
    vehicle = word(g, word(g, PLAYER_PED) + PED_VEHICLE)
    if kind == "plane" and vehicle:  # on the runway, facing west, standing
        time.sleep(2)  # the teleport sets him down a moment later
        g.send("poke 0x%x %s" % (word(g, vehicle + 0x14), struct.pack("<16f", 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, *PLACES[kind][1], 1).hex()))
        g.send("poke 0x%x %s" % (vehicle + 0x44, struct.pack("<6f", *[0.0] * 6).hex()))


def drive(g, kind, ms, rng):
    """None, or what went wrong"""
    model, place = PLACES[kind]
    g.send("timing script")
    g.send("trainer tp %g %g %g" % place)
    time.sleep(3)
    g.send("trainer veh %d drive" % model)
    time.sleep(4)
    if "vmodel=%d " % model not in g.send("trainer status"):
        return "not in his %s: %s" % (kind, g.send("trainer status")[:120])
    to_start(g, kind)
    begin = last = word(g, TIMER_MS)
    moved, turn, far, high = time.time(), 0, 0.0, 0.0
    here = None
    while last - begin < ms:
        now = word(g, TIMER_MS)
        if now != last:
            last, moved = now, time.time()
        elif time.time() - moved > 15:
            return "the game's clock stands still at %d (%s)" % (now, g.send("timing phys")[-90:])
        if now - begin >= turn * TURN:
            turn += 1
            if turn % 3 == 1 and turn > 1:  # out of whatever he drove into
                to_start(g, kind)
                if "vmodel=-1" in g.send("trainer status"):  # thrown off, or it burnt
                    time.sleep(2)
                    g.send("trainer veh %d drive" % model)
                    time.sleep(2)
                    to_start(g, kind)
            g.send("timing script " + (TAKE_OFF if kind == "plane" and turn % 3 == 1 else pad(rng, kind)))
            g.send("timing trace 100000 v:44")  # the pad script runs with a trace
            here = None
        ped = word(g, PLAYER_PED)
        spot = struct.unpack("<3f", guest_bytes(g, word(g, (word(g, ped + PED_VEHICLE) or ped) + 0x14) + 0x30, 12))
        if not all(math.isfinite(v) for v in spot):
            return "his place is no number"
        far += math.dist(spot, here) if here and math.dist(spot, here) < 100 else 0.0
        here = spot
        high = max(high, spot[2] - place[2])
        time.sleep(0.2)
    seat = word(g, word(g, PLAYER_PED) + PED_VEHICLE)
    print("  %-6s %3d s of the game, %5.0f m, %3.0f m up, %s %s" % (kind, (last - begin) / 1000, far, high, "still in it" if seat else "on foot", control_counts(g)), flush=True)
    return None


def main():
    ap = gamectl.hidden_parser(__doc__, 47910, save="outside")
    ap.add_argument("--step", type=float, default=7)
    ap.add_argument("--minutes", type=float, default=10)
    ap.add_argument("--only", default=",".join(PLACES), help="of " + ", ".join(PLACES))
    ap.add_argument("--cut", action="store_true")
    ap.add_argument("--off", action="store_true")
    a = ap.parse_args()
    env = {"SA_TRAINER_DEBUG": "1", "SA_TIMING_PHYS_PAD": "0" if a.off else "1"}
    if a.cut:
        env["SA_PARDRAW"] = "0"  # while a second core draws no checkpoint is taken: few controls would be cut
    wrong = None
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, prefix="checkpoint_drive_", save=a.save) as g:
        g.boot()
        print(g.save_state(), flush=True)
        g.send("trainer god 1")
        g.send("trainer neverwanted 1")
        g.send("timing phys cuttest %d" % a.cut)
        g.send("timing step %g" % a.step)
        rng = random.Random(24)
        kinds = a.only.split(",")
        for kind in kinds:
            wrong = wrong or drive(g, kind, a.minutes * 60000 / len(kinds), rng)
        if not wrong:
            end = control_counts(g)
            if a.cut and end["cut"] < end["controls"] / 2:
                wrong = "only %(cut)d of %(controls)d controls were cut" % end
    print("step %g ms, cut test %s, pad %s: %s" % (a.step, "on" if a.cut else "off", "off" if a.off else "on", wrong or "ok"))
    sys.exit(1 if wrong else 0)


if __name__ == "__main__":
    main()
