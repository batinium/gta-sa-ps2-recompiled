#!/usr/bin/env python3
"""Hidden check: on foot the mouse wheel changes CJ's weapon every notch, with no shot in between (MOUSESTUCK, 2026-11-28).

    python3 tools/weaponwheel_check.py --exe build/final_lto11/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/>
        [--mods MODFOLDER ...] [--port 48510] [--cap 30] [--out report.json]

Starts the game hidden (gamectl.HiddenGame: its own port, a copy of the data dir without its mods; --mods copies the named mod
folders in, read only, e.g. an animation pack that replaces ped.ifp), skips the intro until CJ is under control, gives him a
pistol, a shotgun and an SMG, then plays wheel notches as the platform does (held 50 ms) at the frame cap and reads the active
slot (`trainer ammo` hand=) after each. Every notch must change the slot; then one shot and the notches again. A hidden run has
no mouse capture (injected keys always count): this checks the game side (the pad edge reaching the game, the switch
completing, a replaced animation file); the capture itself is tools/mousecap_check.py. Exits non-zero on a failure.
"""
import argparse
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

WEAPONS = (22, 25, 29)  # pistol (slot 2), shotgun (3), MP5 (4)
NOTCHES = ("WheelDown", "WheelDown", "WheelUp", "WheelUp", "WheelUp")


def run(g, a, report, check):
    c = g.send

    def hand():
        m = re.search(r"hand=(\d+)", c("trainer ammo"))
        return int(m.group(1)) if m else -1

    if not gamectl.wait(a.port, 600.0):
        sys.exit("game did not answer")
    for _ in range(8):  # the intro movies
        c("press Shift 150")
        time.sleep(1.2)
    # the first mission's cutscene: `ctx` says foot in it, but CJ is not under control. Skip until the look-left key (Q,
    # not the wheel) changes the weapon.
    for i in range(25):
        c("press Shift 150")
        time.sleep(2.0)
        if i % 4 == 0:
            c("trainer god 1")
            c("trainer tp 2495 -1688 14.5")
            time.sleep(4)
            for w in WEAPONS:
                c("trainer weapon %d 300" % w)
            time.sleep(1.0)
        h = hand()
        c("press Q 150")
        time.sleep(0.8)
        if hand() != h:
            break
    else:
        sys.exit("CJ never came under control (Q never changed the weapon)")
    report["ready_after_skips"] = i + 1
    c("setting display.frame_cap %d" % a.cap)
    time.sleep(1.5)
    for phase in ("before a shot", "after a shot"):
        if phase == "after a shot":
            c("press MouseLeft 120")
            time.sleep(1.5)
        for key in NOTCHES:
            before = hand()
            c("key %s down" % key)
            time.sleep(a.press_ms / 1000.0)
            c("key %s up" % key)
            time.sleep(0.9)
            after = hand()
            report["steps"].append({"phase": phase, "key": key, "from": before, "to": after})
            check(after != before and after >= 0, "%s: %s changes the slot (%d -> %d)" % (phase, key, before, after))
    report["perf"] = c("perf")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 48510, mods=True)
    ap.add_argument("--cap", type=int, default=30, help="display.frame_cap")
    ap.add_argument("--press-ms", type=int, default=50, help="how long a notch is held (the platform: 50)")
    ap.add_argument("--out")
    a = ap.parse_args()
    if not 48500 <= a.port <= 48519:
        ap.error("use a port in 48500-48519")
    fails = []
    report = {"mods": [os.path.basename(m.rstrip("/")) for m in a.mods], "cap": a.cap, "steps": []}

    def check(ok, what):
        print(("  ok   " if ok else "  FAIL ") + what, flush=True)
        if not ok:
            fails.append(what)

    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=a.mods, keep=a.keep, prefix="weaponwheel_check_") as g:
        run(g, a, report, check)
    if a.out:
        with open(a.out, "w") as f:
            json.dump(report, f, indent=1)
    print("%d failure(s)" % len(fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
