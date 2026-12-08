#!/usr/bin/env python3
"""Frame-time tour of a running game (phone through `adb forward`, or a desktop hidden run): puts the player at
trainer places and reads `perf` for a while at each, per performance profile.

    adb forward tcp:51031 localabstract:sa_control      (phone; env.txt needs PS2X_CONTROL=1)
    python3 tools/android_perf.py --port 51031 --profiles battery,balanced,high --out results.csv
    python3 tools/android_perf.py --port 51031 --places 5,0,24 --settle 12 --samples 8 --keep-profile

Scenes are trainer place indexes (`trainer place list`). The profile is applied with the same `setting` keys as
src/game/sa_profile_pick.cpp. Output: one CSV row per (profile, scene) with medians of the 1 s readings, plus a table.
"""
import argparse
import csv
import statistics
import subprocess
import sys
import time
import os

HERE = os.path.dirname(os.path.abspath(__file__))
GAMECTL = os.path.join(HERE, "gamectl.py")

PROFILES = {
    "battery": dict(frame_cap=30, vsync=1, scale=1, msaa=1, aniso=0, view=100, lod=100, traffic=100, ped=100, spawn=100),
    "balanced": dict(frame_cap=30, vsync=1, scale=2, msaa=1, aniso=2, view=100, lod=100, traffic=125, ped=125, spawn=100),
    "high": dict(frame_cap=60, vsync=1, scale=2, msaa=1, aniso=4, view=125, lod=125, traffic=175, ped=150, spawn=125),
}
KEYS = dict(frame_cap="display.frame_cap", vsync="display.vsync", scale="display.scale", msaa="display.msaa",
            aniso="display.aniso", view="graphics.view_distance", lod="graphics.lod_distance",
            traffic="game.traffic_density", ped="game.ped_density", spawn="game.spawn_distance")
# default tour: dense city, city street, countryside, desert, interior x2, water, big city (SF), LV strip
SCENES = [(5, "city hall"), (0, "grove street"), (59, "downtown SF"), (65, "LV casino"), (31, "blueberry (country)"),
          (24, "mt chiliad"), (45, "CJ house (int)"), (35, "burger shot (int)"), (10, "santa maria pier (water)")]
FIELDS = ["game_fps", "frame_ms", "host_fps", "game_ms", "render_ms", "worker_ms", "gs_ms", "wait_ms", "draws", "native_draws"]


def ctl(port, *args, timeout=15):
    p = subprocess.run([sys.executable, GAMECTL, "--port", str(port), *args], capture_output=True, text=True, timeout=timeout)
    return (p.stdout + p.stderr).strip()


def perf(port):
    out = ctl(port, "perf")
    d = {}
    for tok in out.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            try:
                d[k] = float(v)
            except ValueError:
                pass
    return d


def apply_profile(port, name):
    for k, v in PROFILES[name].items():
        ctl(port, "setting", KEYS[k], str(v))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=51031)
    ap.add_argument("--profiles", default="battery,balanced,high")
    ap.add_argument("--places", default="", help="comma list of trainer place indexes (default: the built-in tour)")
    ap.add_argument("--settle", type=float, default=15, help="seconds after a teleport before sampling")
    ap.add_argument("--samples", type=int, default=8, help="1 s readings per scene")
    ap.add_argument("--out", default="")
    ap.add_argument("--label", default="", help="build label written into the CSV")
    ap.add_argument("--keep-profile", action="store_true", help="no profile applied: whatever the game has now")
    a = ap.parse_args()
    scenes = SCENES if not a.places else [(int(i), "place %s" % i) for i in a.places.split(",")]
    profiles = ["current"] if a.keep_profile else a.profiles.split(",")
    rows = []
    ctl(a.port, "trainer", "god", "1")           # the tour must not die (a hospital respawn moves the player)
    ctl(a.port, "trainer", "neverwanted", "1")
    ctl(a.port, "trainer", "time", "12", "0", "freeze")  # same light in every run
    for prof in profiles:
        if prof != "current":
            apply_profile(a.port, prof)
            time.sleep(3)
        for idx, nm in scenes:
            ctl(a.port, "trainer", "place", "#%d" % idx)
            time.sleep(a.settle)
            ctl(a.port, "trainer", "stop")
            time.sleep(1)
            pos = ctl(a.port, "trainer", "status").split("pos=")[-1].split()[0]
            rd = []
            for _ in range(a.samples):
                rd.append(perf(a.port))
                time.sleep(1)
            row = dict(label=a.label, profile=prof, scene=nm, pos=pos)
            for f in FIELDS:
                vals = [r[f] for r in rd if f in r]
                row[f] = round(statistics.median(vals), 1) if vals else ""
            vals = [r["frame_ms"] for r in rd if "frame_ms" in r]
            row["frame_ms_max"] = round(max(vals), 1) if vals else ""
            rows.append(row)
            print("%-9s %-26s %-16s fps %5s host %5s frame %5sms (max %5s) game %5s worker %5s gs %5s wait %5s" % (
                prof, nm, pos, row["game_fps"], row["host_fps"], row["frame_ms"], row["frame_ms_max"], row["game_ms"],
                row["worker_ms"], row["gs_ms"], row["wait_ms"]), flush=True)
    if a.out:
        with open(a.out, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=["label", "profile", "scene", "pos"] + FIELDS + ["frame_ms_max"])
            w.writeheader()
            w.writerows(rows)


if __name__ == "__main__":
    main()
