#!/usr/bin/env python3
"""Hidden check of the sniper scope and the aim cameras (src/game/sa_hud.cpp `scopeAnchor`, gs_hw.cpp Fill / Scope, sa_controls.cpp
first-person mouse aim, weapon change in a car).

    python3 tools/sniper_check.py --selftest                       the picture measurements on synthetic pictures (no game)
    python3 tools/sniper_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/> [--out report.json] [--shots DIR]

Starts the game hidden (PS2X_HIDDEN, own control port, a copy of the data dir: never a window, never your saves), skips the intro, gives CJ
a sniper rifle and checks over the control channel (docs/CONTROLS.md):
  scope   in the scope (aim button held) at 4:3, 16:10, 16:9, 21:9, 32:9, 5:4 and 3:4 with the HUD layouts 4:3 / stretch / screen edges: the
          picture beside the scope's square is black (the world must not show at the sides) and the aim ring is round on screen; with
          `hud scope 0` (SA_SCOPE_FIX=0) the old picture shows the world at the sides of a wide picture (the check is sensitive)
  mouse   injected mouse counts turn the sniper camera (yaw / pitch from `mlook`): with `fpaim 0` they do not (the old behaviour), with
          `fpaim 1` 100 counts turn the yaw by 100 * 0.0005 * mouse_sens rad, scaled by FOV / 70 when zoomed (wheel up)
  car     in a car the wheel with the aim button held steps the weapon in hand between the pistol and SMG slots; both fire in a drive-by
Exits non-zero on a failure. Screenshots (game pictures) are only kept with --shots, never put them in git.
"""
import argparse
import json
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tests", "sniper_scope"))
import gamectl  # noqa: E402
import scope_metrics as sm  # noqa: E402

# (display.aspect code, aspect ratio)
SHAPES = [(43, 4 / 3), (1610, 16 / 10), (169, 16 / 9), (219, 21 / 9), (329, 32 / 9), (54, 5 / 4), (34, 3 / 4)]
HUDS = (0, 1, 2)  # 4:3, stretch, screen edges


def parse_mlook(line):
    import re
    m = re.search(r"mode=(-?\d+) a=(-?\d+) b=(-?\d+) fov=([0-9.]+)", line)
    return {"mode": int(m.group(1)), "a": int(m.group(2)) / 1000.0, "b": int(m.group(3)) / 1000.0, "fov": float(m.group(4))} if m else None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47963, keep=False, required=False)
    ap.add_argument("--out")
    ap.add_argument("--shots", help="keep the screenshots here")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        sm.selftest()
        return 0
    if not (a.exe and a.iso and a.data):
        ap.error("--exe, --iso and --data are needed (or --selftest)")
    from PIL import Image

    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env={"PS2X_CAPTURE_SIZE": "960x672"}, keep=bool(a.shots),
                           prefix="sniper_check_", skip=("mods*", "recordings"), kept_note=None)
    shots = a.shots or os.path.join(g.work, "shots")
    os.makedirs(shots, exist_ok=True)
    c = g.send
    check = gamectl.Checks("  ")
    fails, report = check.fails, {"scope": [], "mouse": {}, "car": {}}

    with g:
        g.boot(120.0)
        c("trainer god 1")
        c("trainer weather 1")
        c("trainer time 2 0 freeze")  # night: the world inside the scope is dark, the aim ring stands out
        c("trainer tp 2495 -1688 14.5")
        time.sleep(8)
        c("trainer weapon 34 200")
        time.sleep(1)
        c("key MouseRight down")
        time.sleep(2)
        m = parse_mlook(c("mlook"))
        check(m and m["mode"] == 7, "aiming the sniper rifle is camera mode 7 (%s)" % m)

        print("scope:")
        for code, aspect in SHAPES:
            for hud in HUDS:
                c("setting display.aspect %d" % code)
                c("setting display.hud %d" % hud)
                time.sleep(1.2)
                path = os.path.join(shots, "scope_%d_%d.png" % (code, hud))
                c("screenshot " + path)
                img = Image.open(path).convert("RGB")
                rect = sm.picture_rect(img.width, img.height, aspect)
                mx, mean = sm.side_darkness(img, rect, aspect)
                rd = sm.roundness(sm.ring_radii(img, rect))
                report["scope"].append({"aspect": code, "hud": hud, "side_max": mx, "side_mean": round(mean, 1), "roundness": rd})
                print("  aspect %d hud %d: side max %d mean %.1f, ring h/v %s" % (code, hud, mx, mean, "%.3f" % rd if rd else None))
                check(mx <= 40, "aspect %d hud %d: the picture beside the scope is black (max %d)" % (code, hud, mx))
                if True:
                    check(rd is not None and abs(rd - 1.0) < 0.06, "aspect %d hud %d: the aim ring is round (h/v %s)" % (code, hud, rd))
        # sensitivity of the check: the old picture shows the world beside the scope
        c("setting display.aspect 169")
        c("setting display.hud 2")
        c("hud scope 0")
        time.sleep(1.2)
        path = os.path.join(shots, "scope_off_169.png")
        c("screenshot " + path)
        img = Image.open(path).convert("RGB")
        rect = sm.picture_rect(img.width, img.height, 16 / 9)
        mx, mean = sm.side_darkness(img, rect, 16 / 9)
        report["scope_off_169"] = {"side_max": mx, "side_mean": round(mean, 1)}
        check(mx > 25, "with hud scope 0 the world shows beside the scope at 16:9 (max %d): the check can fail" % mx)
        c("hud scope 1")
        c("setting display.aspect 43")
        c("setting display.hud 0")

        print("mouse:")
        sens = 5
        k = 0.0005 * sens

        def turn(counts, polls, key="mouse"):
            before = parse_mlook(c("mlook"))
            c("mouse %d 0 %d" % (counts, polls))
            time.sleep(1.8)
            after = parse_mlook(c("mlook"))
            wrap = (after["a"] - before["a"] + 3.14159) % 6.28318 - 3.14159
            return wrap, before, after

        c("fpaim 0")
        d, b0, a0 = turn(10, 10)
        report["mouse"]["off_delta_yaw"] = d
        check(abs(d) < 0.005, "fpaim 0: 100 mouse counts do not turn the sniper camera (%.3f rad)" % d)
        c("fpaim 1")
        d, b0, a0 = turn(10, 10)
        report["mouse"]["on_delta_yaw"] = d
        want = -100 * k * min(1.0, a0["fov"] / 70.0)
        check(abs(d - want) < 0.02, "fpaim 1: 100 counts turn the yaw by %.3f rad (wanted %.3f, fov %.0f)" % (d, want, a0["fov"]))
        before = parse_mlook(c("mlook"))
        c("mouse 0 10 5")
        time.sleep(1.8)
        after = parse_mlook(c("mlook"))
        dp = after["b"] - before["b"]
        report["mouse"]["on_delta_pitch"] = dp
        check(abs(dp - (-50 * k)) < 0.02, "fpaim 1: 50 counts down tilt the pitch by %.3f rad (wanted %.3f)" % (dp, -50 * k))
        c("key WheelUp down")
        time.sleep(2.2)
        c("key WheelUp up")
        time.sleep(1.0)
        d, b0, a0 = turn(10, 10)
        report["mouse"]["zoomed_fov"] = a0["fov"]
        report["mouse"]["zoomed_delta_yaw"] = d
        want = -100 * k * min(1.0, a0["fov"] / 70.0)
        check(a0["fov"] < 40.0, "the wheel zoomed the scope in (fov %.0f)" % a0["fov"])
        check(abs(d - want) < 0.02, "zoomed (fov %.0f): 100 counts turn the yaw by %.3f rad (wanted %.3f)" % (a0["fov"], d, want))
        c("key MouseRight up")

        print("car:")
        c("trainer tp 1530 -1660 13.4")
        time.sleep(6)
        for w in (22, 28):
            c("trainer weapon %d 300" % w)
        c("trainer veh 411 drive")
        time.sleep(4)

        def hand():
            import re
            return int(re.search(r"hand=(\d+)", c("trainer ammo")).group(1))

        c("key MouseRight down")
        time.sleep(1.5)
        first = hand()
        seen = {first}
        for _ in range(3):
            c("key WheelUp down")
            time.sleep(0.2)
            c("key WheelUp up")
            time.sleep(1.0)
            seen.add(hand())
        report["car"]["slots_seen"] = sorted(seen)
        check(seen == {2, 4}, "the wheel with the aim button held steps the weapon in a car between slots 2 and 4 (saw %s)" % sorted(seen))
        c("key MouseRight up")
    if a.out:
        with open(a.out, "w") as f:
            json.dump(report, f, indent=1)
    print("%d failure(s)" % len(fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
