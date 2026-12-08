#!/usr/bin/env python3
"""Hidden check of where traffic and pedestrians spawn and despawn (src/game/sa_popspawn.cpp, `popwatch` command).

    python3 tools/popwatch_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/> \
        --density 300 --policy off --scenario drive --seconds 180 --out result.json

Starts the game hidden (PS2X_HIDDEN, own control port, never a window), skips the intro, teleports to a busy part of Los
Santos, drives a car along a loop (cruise) or walks, and reads the watcher's counters: spawns and despawns of vehicles and
peds, how many happened inside the camera's view within 30 / 60 / 100 / 150 / 250 units (narrow = the game's frustum,
wide = widened by the policy's margin), how many generated vehicles overlapped another vehicle, and what the policy
rejected / deferred. --policy off = the game's own tests (SA_REALISTIC_SPAWN=0), on = realistic spawning.
Also in the result: head (heading snaps of traffic cars and frames they travelled against their forward axis: the path-curve
time fix, SA_CAR_CURVE_TIME) and los (the line-of-sight test behind "out of sight": calls, blocked, its self-check).

The numbers are from the game's memory (pools + camera matrix), not from the picture. "in view" means inside the frustum;
gen_sight splits generator spawns into in the picture and in sight / in the picture behind the map (line of sight blocked) /
in front outside the picture / behind the camera.
"""
import argparse
import json
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

# a loop through Ganton / Idlewood / Jefferson (public map coordinates; the car follows it kinematically at constant speed)
ROUTE = [(2495, -1688, 14.5), (2229, -1721, 14.0), (2105, -1806, 14.0), (1970, -1740, 13.5), (1960, -1480, 13.5),
         (2240, -1470, 14.0), (2500, -1470, 14.5), (2495, -1688, 14.5)]
START = {"drive": (2495.0, -1688.0, 14.5), "walk": (2105.3, -1806.5, 14.0)}


def parse(line):
    """`ok policy=on frames=N ... veh{k=v ...} ped{...} ...` -> nested dict (slash lists become int lists)."""
    out = {}
    for name, body in re.findall(r"(veh|ped|head|los)\{([^}]*)\}", line):
        d = {}
        for k, v in re.findall(r"([a-z_]+)=([0-9./]+)", body):
            d[k] = [int(x) for x in v.split("/")] if "/" in v else (float(v) if "." in v else int(v))
        out[name] = d
    m = re.search(r"frames=(\d+)", line)
    out["frames"] = int(m.group(1)) if m else 0
    for k in ("check_car", "check_ped", "carsite"):
        m = re.search(k + r"[^=]*=([0-9/]+)", line)
        if m:
            out[k] = [int(x) for x in m.group(1).split("/")]
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47931, keep=False, data_help="a data dir with cache/ mc0/ mc1/ (copied: the original stays untouched)")
    ap.add_argument("--density", type=int, default=300, help="traffic and ped density percent (default 300)")
    ap.add_argument("--spawn-dist", type=int, default=200)
    ap.add_argument("--view-dist", type=int, default=300)
    ap.add_argument("--lod-dist", type=int, default=300)
    ap.add_argument("--policy", choices=("on", "off"), default="on")
    ap.add_argument("--scenario", choices=("drive", "walk"), default="drive")
    ap.add_argument("--seconds", type=float, default=180.0, help="measured time, wall clock")
    ap.add_argument("--warmup", type=float, default=25.0)
    ap.add_argument("--speed", type=float, default=13.0, help="drive speed, m/s")
    ap.add_argument("--spin", action="store_true", help="also turn the camera all the time (mouse injection), like a player looking around")
    ap.add_argument("--cap", type=int, help="frame cap (timing cap N: 30 / 60 / 120 / 0): game logic runs at it")
    ap.add_argument("--step", type=float, help="every frame exactly STEP ms of game time, unpaced (timing step): 33.3 = 30 fps, 16.7 = 60, 8.3 = 120 - independent of how fast the machine is")
    ap.add_argument("--out", help="write the result as JSON")
    ap.add_argument("--log", help="write every spawn / despawn event here (SA_POPWATCH_LOG)")
    ap.add_argument("--keep", action="store_true", help="leave the game running at the end")
    a = ap.parse_args()

    env = {"PS2X_CAPTURE_SIZE": "960x672", "SA_CAR_DENSITY": str(a.density), "SA_PED_DENSITY": str(a.density),
           "SA_SPAWN_DIST": str(a.spawn_dist), "SA_VIEW_DIST": str(a.view_dist), "SA_LOD_DIST": str(a.lod_dist),
           "SA_REALISTIC_SPAWN": "1" if a.policy == "on" else "0"}
    if a.log:
        env["SA_POPWATCH_LOG"] = os.path.abspath(a.log)
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, prefix="popwatch_", skip=("mods*", "recordings"), start=False)
    route = os.path.join(g.work, "route.txt")
    with open(route, "w") as f:
        for p in ROUTE:
            f.write("%g %g %g\n" % p)
    g.start()
    cmd = g.send

    try:
        g.boot(1500.0)  # a hidden run can queue for a game slot behind other agents (tools/slots.py)
        cmd("trainer god 1")
        cmd("trainer time 12 0 freeze")
        cmd("trainer weather 1")
        x, y, z = START[a.scenario]
        cmd("trainer tp %g %g %g" % (x, y, z))
        time.sleep(8)
        if a.scenario == "drive":
            for attempt in range(4):  # the trainer job can take a while on a loaded machine
                try:
                    cmd("trainer veh 411 drive", 60.0)
                    break
                except OSError:
                    time.sleep(5)
            time.sleep(4)
            cmd("popwatch drive %s %g" % (route, a.speed))
        else:
            cmd("key W down")
        if a.step:
            cmd("timing cap 60")
            cmd("timing step %g" % a.step)
        if a.cap is not None:
            cmd("timing cap %d" % a.cap)
        time.sleep(a.warmup)
        cmd("popwatch reset")
        t0 = time.time()
        samples = []
        while time.time() - t0 < a.seconds:
            if a.spin:
                for _ in range(5):
                    cmd("mouse 60 0 120")
                    time.sleep(2.5)
            else:
                time.sleep(min(15.0, max(1.0, a.seconds - (time.time() - t0))))
            line = cmd("popwatch")
            samples.append(line)
            print("[%4.0fs] %s" % (time.time() - t0, line[:200]), flush=True)
        final = samples[-1]
        gt = re.search(r"gametime_s=([0-9.]+)", final)
        res = {"gametime_s": float(gt.group(1)) if gt else 0.0, "args": vars(a), "popwatch": parse(final), "density": cmd("density"), "cam": cmd("popwatch cam"), "perf": cmd("perf")[:120]}
        print(json.dumps(res["popwatch"], indent=1))
        if a.out:
            with open(a.out, "w") as f:
                json.dump(res, f, indent=1)
    finally:
        if not a.keep:
            g.close()


if __name__ == "__main__":
    main()
