#!/usr/bin/env python3
"""Summarise a popwatch event log (SA_POPWATCH_LOG / tools/popwatch_check.py --log) for generator-car spawns.

    python3 tools/popspawn_report.py run.log [run2.log ...]

Per file: generator car spawns (src=1) by distance from the camera, bearing (0 = straight ahead of the camera, 180 = behind),
front / behind / side counts, how many are inside the game's 70 degree frustum, near the screen corners (bearing 30..60 deg,
< 120 units) or closer than 70 units, and the heading check ("VH" lines: the car's forward vector against its velocity and
against the camera's forward, 1 / 30 / 90 frames after the spawn).
"""
import math
import re
import statistics
import sys


def pct(a, b):
    return "%.0f%%" % (100.0 * a / b) if b else "-"


def report(path):
    sp, vh = [], []
    for line in open(path):
        m = re.match(r"(\d+) VS src=1 model=(\d+) d=([0-9.]+) pd=([0-9.-]+) view=(\d)/(\d) cam=([-0-9.]+),([-0-9.]+),([-0-9.]+)", line)
        if m:
            f, model, d, pd, vn, vw, cx, cy, cz = m.groups()
            cx, cy, cz = float(cx), float(cy), float(cz)
            sp.append({"d": float(d), "pd": float(pd), "vn": vn == "1", "vw": vw == "1", "bear": math.degrees(math.atan2(abs(cx), cy)), "x": cx, "y": cy})
            continue
        m = re.match(r"(\d+) VH model=(\d+) age=(\d+) moved=([-0-9.]+) along=([-0-9.]+) camfwd=([-0-9.]+) d=([-0-9.]+)", line)
        if m:
            vh.append({"age": int(m.group(3)), "moved": float(m.group(4)), "along": float(m.group(5)), "camfwd": float(m.group(6)), "d": float(m.group(7))})
    n = len(sp)
    print("== %s: %d generator car spawns" % (path, n))
    if n:
        ds = sorted(s["d"] for s in sp)
        pds = sorted(s["pd"] for s in sp)
        print("  camera dist  min %.0f  p10 %.0f  median %.0f  p90 %.0f  max %.0f" % (ds[0], ds[n // 10], statistics.median(ds), ds[n * 9 // 10], ds[-1]))
        print("  player dist  min %.0f  median %.0f" % (pds[0], statistics.median(pds)))
        front = sum(1 for s in sp if s["y"] > 0 and s["bear"] < 60)
        behind = sum(1 for s in sp if s["y"] <= 0 or s["bear"] >= 120)
        side = n - front - behind
        print("  ahead (bearing < 60) %d (%s)  side %d  behind (>= 120) %d (%s)" % (front, pct(front, n), side, behind, pct(behind, n)))
        print("  in game frustum (wide) %d  in picture %d" % (sum(s["vw"] for s in sp), sum(s["vn"] for s in sp)))
        print("  < 45 from camera %d  < 70 from camera %d  < 70 from player %d" % (sum(s["d"] < 45 for s in sp), sum(s["d"] < 70 for s in sp), sum(s["pd"] < 70 for s in sp)))
        corner = [s for s in sp if s["y"] > -20 and 25 <= s["bear"] <= 75 and s["d"] < 120]
        print("  near a screen corner / edge (bearing 25..75, < 120 units): %d" % len(corner))
        ring = {}
        for s in sp:
            k = "<100" if s["d"] < 100 else "<150" if s["d"] < 150 else "<200" if s["d"] < 200 else "<250" if s["d"] < 250 else ">=250"
            ring[k] = ring.get(k, 0) + 1
        print("  distance rings:", ", ".join("%s: %d" % (k, ring.get(k, 0)) for k in ("<100", "<150", "<200", "<250", ">=250")))
    for age in (1, 30, 90):
        h = [v for v in vh if v["age"] >= age and v["age"] < age + 25]
        if not h:
            continue
        moving = [v for v in h if v["moved"] > 2.0]
        back = [v for v in moving if v["along"] < -0.5]
        fast = [v for v in back if v["moved"] > 15.0]
        print("  heading @%3d frames: n=%d moving=%d backwards(along<-0.5)=%d (%s) backwards & moved > 15 m=%d  median moved %.1f m" %
              (age, len(h), len(moving), len(back), pct(len(back), len(moving)), len(fast), statistics.median([v["moved"] for v in h])))


for p in sys.argv[1:]:
    report(p)
