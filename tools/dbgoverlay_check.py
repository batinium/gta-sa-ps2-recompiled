#!/usr/bin/env python3
"""Hidden check of the F3 debug overlay pages (src/game/sa_dbgoverlay.cpp, docs/CONTROLS.md "Debug overlay (F3)").

    python3 tools/dbgoverlay_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/> [--size 1280x720] [--shots DIR]

Starts the game hidden (own control port, a copy of the data dir: never a window, never your saves, mods left out), skips the intro, puts CJ
on the street with a ped and a car in front and checks over the control channel (`dbg`):
  pages      the F3 key cycles off -> perf -> target -> info -> boxes -> off; Settings > Expert > Debug overlay and the
             Stats overlay switch follow
  info       player, pools (used / limit), mods and scripts, memory lines are there
  boxes      boxes were made for the spawned ped and car
  target     the camera is steered (mouse counts) until the crosshair is on the ped, then on the car: model id, name, source, health
A picture of every page is saved in --shots (default: a scratch folder, deleted). Exits non-zero on a failure. Never put pictures in git.
Run it twice for the two shapes: --size 1280x720 (16:9) and --size 844x390 (a phone held sideways).
"""
import argparse
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47966, keep=False)
    ap.add_argument("--size", default="1280x720", help="the hidden window's size: 1280x720 (16:9), 844x390 (a phone)")
    ap.add_argument("--shots")
    a = ap.parse_args()

    # SA_TRAINER_DRIVE_IN=0: the spawned car stays empty: the camera stays on foot and can aim at it
    # SA_TOOL_KEYS=2: the plain F-keys (a new install defaults to Ctrl+Shift+F3, docs/CONTROLS.md); this check presses plain F3
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env={"PS2X_HIDDEN_WINDOW": a.size, "SA_TRAINER_DRIVE_IN": "0", "SA_TOOL_KEYS": "2"},
                           keep=bool(a.shots), prefix="dbgoverlay_check_", unset=("SA_DBG_PAGE", "SA_PERF_OVERLAY", "SA_AUTO_LOCK"),
                           skip=("mods*", "recordings", "backups"), stop="kill", kept_note=None)
    shots = a.shots or os.path.join(g.work, "shots")
    os.makedirs(shots, exist_ok=True)
    c = g.send
    check = gamectl.Checks("  ")
    fails = check.fails

    def state():
        return c("dbg state")

    def shot(name):
        c("screenshot " + os.path.join(shots, "dbg_%s_%s.png" % (name, a.size)))

    def steer(want):
        """Turns the camera with mouse counts (sideways and up / down) until the Target page names `want` (a text in the state); returns
        the state. The third-person camera starts looking well down at CJ, so the pitch matters as much as the bearing."""
        s = state()
        ysign = 1.0  # mouse y: counts per degree sign, learned from the first move (the error must shrink)
        lastup = None
        for _ in range(20):
            if want in s:
                return s
            m = re.search(r"nearest (\w+)\s+(-?[\d.]+) deg right\s+(-?[\d.]+) deg up", s)
            if not m:
                break
            err = float(m.group(2)) * 3.14159 / 180.0
            up = float(m.group(3))
            if lastup is not None and abs(up) > abs(lastup) + 0.5:
                ysign = -ysign
            lastup = up
            counts = int(max(-300, min(300, 0.9 * err / 0.0025)))
            ycounts = int(max(-300, min(300, ysign * 0.9 * (up * 3.14159 / 180.0) / 0.0025)))
            per = counts // 10 if abs(counts) >= 10 else (1 if counts > 0 else (-1 if counts < 0 else 0))
            pery = ycounts // 10 if abs(ycounts) >= 10 else (1 if ycounts > 0 else (-1 if ycounts < 0 else 0))
            c("mouse %d %d 10" % (per, pery))
            time.sleep(0.7)
            s = state()
        return s

    with g:
        g.boot(600.0)
        c("trainer god 1")
        c("trainer weather 1")
        c("trainer time 12 0 freeze")
        c("trainer tp 2510 -1672 13.5")
        time.sleep(8)
        ped = c("trainer ped 105").split()[-1]
        print("  ped", ped, flush=True)
        time.sleep(3)
        veh = c("trainer veh 411")
        print("  veh", veh, flush=True)
        time.sleep(4)

        # ---- pages ----
        check(state().startswith("ok page=off"), "starts off: " + state()[:40])
        c("press F3 100")
        time.sleep(0.8)
        check(state().startswith("ok page=perf"), "F3 key: off -> perf")
        shot("perf")
        for want in ("target", "info", "boxes", "off"):
            c("press F3 100")
            time.sleep(0.8)
            check(state().startswith("ok page=" + want), "F3 key -> " + want + " (" + state()[:30] + ")")
        c("setting debug.overlay_page 3")
        time.sleep(0.5)
        check(state().startswith("ok page=info"), "Settings > Debug overlay = Info")
        c("setting graphics.perf_overlay 1")
        time.sleep(0.5)
        check(state().startswith("ok page=perf"), "the Stats overlay switch shows the perf page")
        c("setting graphics.perf_overlay 0")
        time.sleep(0.5)
        check(state().startswith("ok page=off"), "the Stats overlay switch off: off")

        # ---- info ----
        c("dbg f3 info")
        time.sleep(1.0)
        s = state()
        print("  info:", s, flush=True)
        for w in ("pos ", "heading", "area", "peds ", "vehicles ", "objects ", "buildings ", "active mods", "CLEO scripts", "Lua mod scripts", "models "):
            check(w in s, "info has '%s'" % w)
        m = re.search(r"peds\s+(\d+)\s*/\s*(\d+)", s)
        check(bool(m) and int(m.group(1)) >= 1, "peds pool: used >= 1 (%s)" % (m.group(0) if m else "-"))
        shot("info")

        # ---- boxes ----
        c("dbg f3 boxes")
        time.sleep(1.0)
        s = state()
        print("  boxes:", s, flush=True)
        m = re.search(r"boxes=(\d+)", s)
        check(bool(m) and int(m.group(1)) >= 2, "boxes made (%s)" % (m.group(0) if m else "-"))
        shot("boxes")

        # ---- target: the ped, then the car ----
        c("dbg f3 target")
        ped = c("trainer ped 105").split()[-1]  # a fresh one: the first has often walked off or been replaced in its pool slot by now
        print("  ped (target)", ped, flush=True)
        time.sleep(2)
        c("dbg only " + ped)
        time.sleep(1.0)
        s = steer("Ped")
        print("  target(ped):", s, flush=True)
        check("Ped" in s and "(id 105)" in s, "target: the ped (model id 105)")
        check("source  disc" in s and "health  " in s and "pos " in s, "target: source disc, health and position shown")
        shot("target_ped")
        vm = re.match(r"^ok\s+(?:vehicle\s+)?([0-9a-fA-F]{6,8})\b", veh.strip())
        vaddr = vm.group(1) if vm else ""
        if vaddr:
            c("dbg only " + vaddr)
            time.sleep(1.0)
            s = steer("Vehicle")
            print("  target(veh):", s, flush=True)
            check("Vehicle" in s and "Infernus" in s and "(id 411)" in s, "target: the car (Infernus, id 411)")
            check("health  " in s and "/ 1000" in s, "target: vehicle health of 1000")
            shot("target_veh")
        else:
            print("  (the vehicle spawn did not report an address: car target skipped: %r)" % veh, flush=True)
        c("dbg only 0")
    print("FAILED %d" % len(fails) if fails else "all ok")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
