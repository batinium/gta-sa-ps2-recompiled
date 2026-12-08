#!/usr/bin/env python3
"""Hidden check of the health bar over the ped under the crosshair in free aim (src/game/sa_aimbar.cpp, docs/CONTROLS.md).

    python3 tools/aimbar_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/> [--shots DIR]

Starts the game hidden (own control port, a copy of the data dir: never a window, never your saves), skips the intro, gives CJ a pistol,
spawns a ped in front and checks over the control channel (`aimbar`):
  free aim   aim button held, the ped is found (target, model, health, distance, bar visible), and the picture shows the bar's red at the
             reported place at 4:3 and 16:9
  hurt       shots lower the ped's health: the bar's fraction follows (drains)
  switch off controls.aim_health_bar 0: still found, never visible; back on: visible
  lock-on    controls.auto_lock 1 (the game's own lock-on): free aim off, no second bar
  look away  the aim button let go: the bar fades out
Exits non-zero on a failure. Screenshots are only kept with --shots (never put them in git).
"""
import argparse
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402


def parse(line):
    d = {}
    for m in re.finditer(r'(\w+)=("[^"]*"|\S+)', line):
        d[m.group(1)] = m.group(2).strip('"')
    return d


def red_near(img, sx, sy, rect, radius=0.12):
    """Number of 'bar red' pixels (176,21,25 .. 88,11,13) within a box around the reported place on the picture."""
    x0, y0, w, h = rect
    cx, cy = x0 + sx * w, y0 + sy * h
    n = 0
    r = int(radius * h)
    px = img.load()
    for y in range(max(0, int(cy - r)), min(img.height, int(cy + r))):
        for x in range(max(0, int(cx - r * 1.6)), min(img.width, int(cx + r * 1.6))):
            p = px[x, y]
            if p[0] > 70 and p[1] < 40 and p[2] < 45 and p[0] > 3 * p[1]:
                n += 1
    return n


def acquire(c, state):
    """Turns the camera with injected mouse counts until the crosshair is on the nearest ped (the spawn is not exactly on the aim line):
    steers by the state's `rel` (the nearest ped in camera space: right; ahead; up)."""
    import math
    sign, last = 1, None  # positive counts turn the camera to the right
    s = state()
    for _ in range(16):
        if s.get("seen") == "1":
            break
        try:
            rx, ry, _z = [float(v) for v in s["rel"].split(";")]
        except (KeyError, ValueError):
            break
        err = math.atan2(rx, ry)
        last = err
        counts = int(max(-300, min(300, 0.9 * err / 0.0025)) * sign)
        polls = 10
        print("  steer: err %.2f rad, mouse %d x %d, before %s" % (err, counts // polls, polls, c("mlook")[:60]), flush=True)
        c("mouse %d 0 %d" % (counts // polls, polls))
        time.sleep(0.6)
        print("   after", c("mlook")[:60], flush=True)
        s = state()
    return s


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47965, keep=False)
    ap.add_argument("--shots")
    a = ap.parse_args()
    from PIL import Image

    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env={"PS2X_CAPTURE_SIZE": "960x672"}, keep=bool(a.shots),
                           prefix="aimbar_check_", unset=("SA_AUTO_LOCK", "SA_AIM_HEALTHBAR", "SA_FREEAIM"),
                           skip=("mods*", "recordings", "backups"), stop="kill", kept_note=None)
    shots = a.shots or os.path.join(g.work, "shots")
    os.makedirs(shots, exist_ok=True)
    c = g.send
    check = gamectl.Checks("  ")
    fails = check.fails

    def state():
        return parse(c("aimbar"))

    with g:
        g.boot(600.0)
        c("trainer god 1")
        c("trainer weather 1")
        c("trainer time 12 0 freeze")
        c("trainer tp 2510 -1672 13.5")
        time.sleep(8)
        c("trainer weapon 22 500")
        c("setting controls.auto_lock 0")
        c("setting controls.aim_health_bar 1")
        time.sleep(1)
        r = c("trainer ped 105")
        print(r)
        c("aimbar only " + r.split()[-1])
        time.sleep(4)
        c("key MouseRight down")
        time.sleep(2.5)
        s = acquire(c, state)
        print("  state", c("aimbar"))
        check(s.get("freeaim") == "1", "aim button on foot with a pistol and free aim: free aim active")
        check(s.get("seen") == "1", "the ped under the crosshair is found (ped %s dist %s)" % (s.get("ped"), s.get("dist")))
        check(s.get("visible") == "1", "the bar is visible (alpha %s)" % s.get("alpha"))
        check(float(s.get("health", 0)) > 0 and s.get("model") not in (None, "-1"), "health %s, model %s %s %s" % (s.get("health"), s.get("model"), s.get("name"), s.get("source")))
        full = float(s.get("frac", 0))
        for ar, code in (("4:3", "43"), ("16:9", "169")):
            c("setting display.aspect " + code)
            n, sx, sy = 0, 0.0, 0.0
            for _try in range(4):  # the ped walks: steer, and take the picture with the state read just before and after it
                acquire(c, state)
                s0 = state()
                path = os.path.join(shots, "aimbar_%s.png" % code)
                c("screenshot " + path)
                s = state()
                if not (s0.get("visible") == "1" and s.get("visible") == "1"):
                    continue
                img = Image.open(path).convert("RGB")
                aspect = 4 / 3 if code == "43" else 16 / 9
                h = img.height if img.width / img.height >= aspect else img.width / aspect
                w = h * aspect
                rect = ((img.width - w) / 2, (img.height - h) / 2, w, h)
                sx, sy = [float(v) for v in s0["screen"].split(",")]
                n = red_near(img, sx, sy, rect)
                if n > 40:
                    break
            check(n > 40, "%s: the bar's red is on the picture at the reported place (%d px at %.2f,%.2f)" % (ar, n, sx, sy))
        c("setting display.aspect 43")
        # hurt: shoot while the crosshair is on the ped (steered again before each shot: it walks)
        for _ in range(8):
            s = acquire(c, state)
            if s.get("seen") == "1":
                c("key MouseLeft down")
                time.sleep(0.25)
                c("key MouseLeft up")
                time.sleep(0.5)
            if float(state().get("health", 100)) < 90 or state().get("seen") == "0" and float(s.get("health", 100)) < 90:
                break
        time.sleep(0.3)
        s = state()
        print("  after shots", c("aimbar"))
        if s.get("visible") == "1":
            check(float(s["frac"]) < full - 0.05, "health drained after shots (%.2f -> %.2f, health %s)" % (full, float(s["frac"]), s.get("health")))
        else:
            check(float(s.get("health", 0)) < 1.0 or s.get("seen") == "0", "the ped died or was lost after the shots (health %s): the bar is gone" % s.get("health"))
        # toggle off
        c("setting controls.aim_health_bar 0")
        time.sleep(1.0)
        s = state()
        check(s.get("enabled") == "0" and s.get("visible") == "0", "the setting off: no bar (visible %s)" % s.get("visible"))
        c("setting controls.aim_health_bar 1")
        # lock-on mode
        c("setting controls.auto_lock 1")
        c("key MouseRight up")
        time.sleep(1.0)
        c("key MouseRight down")
        time.sleep(2.0)
        s = state()
        check(s.get("freeaim") == "0" and s.get("visible") == "0", "game lock-on: free aim off, no second bar (freeaim %s visible %s)" % (s.get("freeaim"), s.get("visible")))
        c("setting controls.auto_lock 0")
        # letting go
        c("key MouseRight up")
        time.sleep(1.5)
        s = state()
        check(s.get("visible") == "0" and float(s.get("alpha", 1)) == 0.0, "aim button let go: the bar faded out (alpha %s)" % s.get("alpha"))
    print("FAILED %d" % len(fails) if fails else "all ok")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
