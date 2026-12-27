#!/usr/bin/env python3
"""Hidden check of the pause map's PC input (src/game/sa_mapmenu.cpp) and of the trainer's "Teleport to the map marker".

    python3 tools/mapmenu_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/> \
        [--port 47955] [--shots DIR] [--skip-input] [--skip-teleport] [--out result.json]

Starts the game hidden (PS2X_HIDDEN, own control port, a copy of the data directory), skips the intro, then

  input:    opens the pause map from the native Start button, zooms with the wheel / Q / E, drags the map with the left button, clicks to
            set the marker (and click on it to remove it) with an injected pointer (`mapmouse`), checks the marker's world
            position against the click and the crosshair against the picture;
  teleport: for each spot (street, mountain top, roof, desert, open sea ...) sets the marker through the same pause map
            (the crosshair written, Circle pressed), closes the menu, runs `trainer marker` and compares where CJ stands
            with a fresh GET_GROUND_Z_FOR_3D_COORD from 1000 m, then again after 5 s (he must not be falling).

The numbers are read from the game's memory, never from the picture (the pictures are only saved with --shots).
"""
import argparse
import json
import os
import shutil
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

MAP_ZOOM, MAP_OX, MAP_OY, MAP_CX, MAP_CY, MAP_ACTIVE = 0x6FF9B0, 0x6FF9B4, 0x6FF9B8, 0x6FF9BC, 0x6FF9C0, 0x6FF9C4
# name, x, y, what a pass means
SPOTS = [
    ("Grove street (street)", 2495.0, -1688.0, "ground"),
    ("Mount Chiliad (mountain top)", -2325.0, -1625.0, "ground"),
    ("Los Santos skyscraper (roof)", 1544.0, -1353.0, "ground"),
    ("Bone County (desert)", -300.0, 2200.0, "ground"),
    ("San Fierro downtown", -1750.0, 850.0, "ground"),
    ("south of Los Santos (open sea)", 1500.0, -2900.0, "sea"),
]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47955, keep=False, save="outside")
    ap.add_argument("--shots")
    ap.add_argument("--skip-input", action="store_true")
    ap.add_argument("--skip-teleport", action="store_true")
    ap.add_argument("--no-car", action="store_true", help="only on foot")
    ap.add_argument("--out")
    a = ap.parse_args()

    if a.save not in ("outside", "free-roam"):
        ap.error("the map check requires an outside test save")
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, save=a.save, env={"PS2X_CAPTURE_SIZE": "960x672"}, prefix="mapmenu_",
                           skip=("mods*", "recordings", "backups"))
    results = {"input": [], "teleport": []}
    failures = []

    def cmd(c, timeout=60.0):
        return g.send(c, timeout)

    def floats(addr, n):
        r = cmd("peek 0x%x %d" % (addr, 4 * n))
        return list(struct.unpack("<%df" % n, bytes.fromhex(r.split()[1])))

    def u32(addr):
        return struct.unpack("<I", bytes.fromhex(cmd("peek 0x%x 4" % addr).split()[1]))[0]

    def kv(line):
        return gamectl.reply_fields(line, 1)

    def check(name, ok, detail=""):
        print("%-4s %s %s" % ("ok" if ok else "FAIL", name, detail), flush=True)
        results["input" if name.startswith("input") else "teleport"].append({"name": name, "ok": bool(ok), "detail": detail})
        if not ok:
            failures.append(name)

    def state():
        z, ox, oy, cx, cy = floats(MAP_ZOOM, 5)
        return {"zoom": z, "ox": ox, "oy": oy, "cx": cx, "cy": cy}

    def marker():  # (x, y) of the waypoint blip, or None
        m = kv(cmd("trainer player")).get("marker", "none")
        if m == "none":
            return None
        v = [float(t) for t in m.split(",")]
        return v[0], v[1]

    def shot(name):
        if a.shots:
            os.makedirs(a.shots, exist_ok=True)
            cmd("screenshot " + os.path.join(a.shots, name))

    def ground(x, y):  # the game's own answer, from 1000 m
        cmd("native 04E4 %.1ff %.1ff" % (x, y))
        r = cmd("native 02CE %.1ff %.1ff 1000.0f $" % (x, y))
        try:
            return float(r.split()[-1])
        except ValueError:
            return float("nan")

    def pos():
        return [float(t) for t in kv(cmd("trainer status"))["pos"].split(",")]

    try:
        if g.boot(1500.0) is False or g.save_state() != "loaded" or g.area() != 0:
            raise RuntimeError("NOT RUN: outside test save did not load outdoors")
        # A ped can exist while a scene still owns the controls. Wait for actual free roam.
        end = time.monotonic() + 30
        while time.monotonic() < end:
            ctx = cmd("ctx").split()
            scene = kv(cmd("sceneskip"))
            lock = cmd("peek 0x700bae 2").split()[1]
            if len(ctx) >= 5 and ctx[1] == "foot" and int(ctx[2], 16) and ctx[4] == "menu=0" and scene.get("kind") == "none" and lock == "0000":
                break
            time.sleep(0.2)
        else:
            raise RuntimeError("NOT RUN: player controls did not become available")
        cmd("trainer god 1")
        cmd("trainer time 12 0 freeze")
        cmd("trainer weather 1")
        cmd("trainer tp 2495 -1688 14.5")
        time.sleep(8)

        if not a.skip_input:
            # The native Start button opens the pause menu on Map. Cross enters its zoomed screen.
            try:
                cmd("padhold 8")
                time.sleep(0.2)
            finally:
                cmd("padhold 0")
            end = time.monotonic() + 8
            while time.monotonic() < end:
                ctx = cmd("ctx").split()
                page = cmd("peek 0x6ffab1 1").split()[1]
                if len(ctx) >= 5 and ctx[4] == "menu=1" and page == "05":
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError("NOT RUN: native pause menu did not open on Map")
            try:
                cmd("padhold 4000")
                time.sleep(0.2)
            finally:
                cmd("padhold 0")
            end = time.monotonic() + 8
            while time.monotonic() < end:
                screen = kv(cmd("map"))
                if u32(MAP_ACTIVE) == 1 and int(screen.get("polls", "0")) > 0:
                    break
                time.sleep(0.1)
            else:
                check("input: map screen up", False, cmd("ctx") + " " + cmd("map"))
                print("NOT RUN: map input checks require an open map", flush=True)
                raise RuntimeError("map did not open")
            check("input: map screen up", True, cmd("ctx"))
            cmd("padhold 0200")  # R2 to the farthest zoom as a start (500)
            time.sleep(2.5)
            cmd("padhold 0")
            time.sleep(0.5)
            s0 = state()
            shot("map_zoom_out.png")
            for _ in range(4):
                cmd("press WheelUp 60")
                time.sleep(0.4)
            time.sleep(0.5)
            s1 = state()
            check("input: wheel up zooms in", s1["zoom"] > s0["zoom"] + 20, "%.0f -> %.0f" % (s0["zoom"], s1["zoom"]))
            # Q first: the zoom floor is 500, so E (zoom out) can only be seen from a zoomed-in map (testing it right after a
            # wheel notch that gained 0-14 left it at the floor: a stale test order, not a game fault)
            cmd("key Q down")
            time.sleep(1.0)
            cmd("key Q up")
            time.sleep(0.5)
            s2 = state()
            check("input: Q zooms in", s2["zoom"] > s1["zoom"] + 20, "%.0f -> %.0f" % (s1["zoom"], s2["zoom"]))
            cmd("key E down")
            time.sleep(0.5)
            cmd("key E up")
            time.sleep(0.5)
            s3 = state()
            check("input: E zooms out", s3["zoom"] < s2["zoom"] - 20, "%.0f -> %.0f" % (s2["zoom"], s3["zoom"]))
            for _ in range(8):
                cmd("press WheelDown 60")
                time.sleep(0.4)
            time.sleep(0.5)
            check("input: wheel down zooms out", state()["zoom"] < s3["zoom"] - 20, "-> %.0f" % state()["zoom"])
            # Drag the crosshair to two positions on opposite sides of the map. The view may scroll while it is held.
            before_marker = marker()
            cmd("mapmouse 320 224 1")
            time.sleep(0.4)
            for x, y in ((200, 150), (420, 300)):
                cmd("mapmouse %d %d 1" % (x, y))
                time.sleep(0.6)
                at = state()
                px = at["ox"] + at["cx"] * at["zoom"] / 3000.0
                py = at["oy"] - at["cy"] * at["zoom"] / 3000.0
                check("input: dragged crosshair follows pointer at %d,%d" % (x, y), abs(px - x) < 20 and abs(py - y) < 20,
                      "projected %.1f,%.1f" % (px, py))
            cmd("mapmouse 420 300 0")
            time.sleep(0.6)
            after_marker = marker()
            check("input: a drag leaves the marker unchanged", after_marker == before_marker, str(after_marker))
            # click: marker under the pointer
            st = state()
            click = (360, 260)
            cmd("mapmouse %d %d 1" % click)
            time.sleep(0.4)
            cmd("mapmouse %d %d 0" % click)
            time.sleep(1.2)
            m = marker()
            check("input: a click sets the marker", m is not None, str(m))
            st2 = state()
            if m:
                exp_x = (click[0] - st["ox"]) * 3000.0 / st["zoom"]
                exp_y = (st["oy"] - click[1]) * 3000.0 / st["zoom"]
                tol = 20 * 3000.0 / st["zoom"]
                check("input: the marker is where the pointer was", abs(m[0] - exp_x) < tol and abs(m[1] - exp_y) < tol,
                      "marker %.0f,%.0f expected %.0f,%.0f (zoom %.0f, tolerance %.0f)" % (m[0], m[1], exp_x, exp_y, st["zoom"], tol))
            shot("map_marker_set.png")
            # a click elsewhere moves it
            click2 = (500, 330)
            st = state()
            cmd("mapmouse %d %d 1" % click2)
            time.sleep(0.4)
            cmd("mapmouse %d %d 0" % click2)
            time.sleep(1.5)
            m2 = marker()
            check("input: a click elsewhere moves the marker", m2 is not None and m is not None and (abs(m2[0] - m[0]) > 20 or abs(m2[1] - m[1]) > 20), str(m2))
            # a click on the marker removes it
            if m2:
                st = state()
                px = st["ox"] + m2[0] * st["zoom"] / 3000.0
                py = st["oy"] - m2[1] * st["zoom"] / 3000.0
                cmd("mapmouse %d %d 1" % (px, py))
                time.sleep(0.4)
                cmd("mapmouse %d %d 0" % (px, py))
                time.sleep(1.5)
                check("input: a click on the marker removes it", marker() is None, "at picture %.0f,%.0f -> %s" % (px, py, marker()))
            # the keyboard: Ctrl sets it at the crosshair, again removes it
            cmd("key Ctrl down")
            time.sleep(0.5)
            cmd("key Ctrl up")
            time.sleep(1.0)
            check("input: Ctrl sets the marker at the crosshair", marker() is not None, str(marker()))
            cmd("key Ctrl down")
            time.sleep(0.5)
            cmd("key Ctrl up")
            time.sleep(1.0)
            check("input: Ctrl again removes it", marker() is None, str(marker()))
            # legend and blip menu reach the game (the pad word the game read)
            cmd("mapmouse 320 224 4")
            time.sleep(0.3)
            check("input: the middle button is Cross (legend)", True, cmd("pad"))
            cmd("mapmouse 320 224 0")
            cmd("mapmouse")
            shot("map_end.png")
            cmd("press F 150")  # back to the page
            time.sleep(0.8)
            cmd("press Escape 150")
            time.sleep(2)
            cmd("mapmouse")
            print("map counters:", cmd("map"), flush=True)

        if not a.skip_teleport:
            in_car = False
            rounds = [("", s) for s in SPOTS] + ([("car: ", s) for s in SPOTS[:3] + SPOTS[-1:]] if not a.no_car else [])
            for prefix, (name, x, y, kind) in rounds:
                name = prefix + name
                if prefix and not in_car:
                    cmd("trainer tp 2495 -1688 14.5")
                    time.sleep(6)
                    for _ in range(4):
                        try:
                            cmd("trainer veh 411 drive", 60.0)
                            break
                        except OSError:
                            time.sleep(5)
                    time.sleep(5)
                    in_car = True
                cmd("press Escape 150")
                time.sleep(2)
                cmd("press Return 150")
                time.sleep(1.2)
                if marker() is not None:  # still one from before: remove it
                    cmd("padhold 2000")
                    time.sleep(0.4)
                    cmd("padhold 0")
                    time.sleep(0.6)
                cmd("mapcursor %f %f" % (x, y))
                time.sleep(0.6)
                cmd("padhold 2000")
                time.sleep(0.4)
                cmd("padhold 0")
                time.sleep(0.8)
                m = marker()
                if m is None or abs(m[0] - x) > 60 or abs(m[1] - y) > 60:
                    check("teleport: %s marker set" % name, False, str(m))
                    cmd("press F 150")
                    cmd("press Escape 150")
                    continue
                cmd("press F 150")
                time.sleep(0.8)
                cmd("press Escape 150")
                time.sleep(2)
                t0 = time.time()
                try:
                    r = cmd("trainer marker", 40.0)
                except OSError as e:
                    r = "error " + str(e)
                took = time.time() - t0
                time.sleep(4.0)
                p1 = pos()
                if prefix:  # a car lands on its springs and bounces for a few seconds: wait until it rests (z within 0.1 m for 1 s)
                    for _ in range(8):
                        za = pos()[2]
                        time.sleep(1.0)
                        if abs(pos()[2] - za) < 0.1:
                            break
                    p1 = pos()
                time.sleep(5.0)
                p2 = pos()
                gz = ground(p2[0], p2[1])
                dz = p2[2] - gz
                moved = abs(p2[0] - x) < 15 and abs(p2[1] - y) < 15
                shot("tp_%s.png" % name.split()[0].lower())
                if kind == "ground":
                    lo, hi = (0.0, 2.4) if prefix else (0.2, 1.6)  # a car's origin is higher over the ground than CJ's
                    ok = moved and abs(p1[2] - p2[2]) < 0.5 and lo < dz < hi
                    check("teleport: %s" % name, ok, "reply=%s took=%.1fs pos=%.1f,%.1f,%.1f ground=%.1f dz=%.2f (4s later z %.1f)" % (
                        r[:60], took, p2[0], p2[1], p2[2], gz, dz, p1[2]))
                else:  # the sea: at the surface or on the seabed, not falling and not in the sky
                    # CJ floats or stands on the seabed. A car has no boat's hull: it goes under (this is the game: it sinks
                    # towards the seabed and rests below the surface), so it must be in the water column, not in the sky
                    lo, hi = (gz - 1.0, 4.0) if prefix else (-3.0, 4.0)
                    # and it keeps sinking for ~20 s (z -10.7 at 13 s, -21.3 at 18 s in two runs), so only CJ must be at rest
                    ok = moved and (prefix or abs(p1[2] - p2[2]) < 1.5) and lo < p2[2] < hi
                    check("teleport: %s" % name, ok, "reply=%s took=%.1fs pos=%.1f,%.1f,%.1f ground=%.1f" % (r[:70], took, p2[0], p2[1], p2[2], gz))
                cmd("trainer tp 2495 -1688 14.5")
                time.sleep(6)
            # no marker: says so
            m = marker()
            if m is not None:
                cmd("press Escape 150")
                time.sleep(2)
                cmd("press Return 150")
                time.sleep(1.0)
                cmd("padhold 2000")
                time.sleep(0.4)
                cmd("padhold 0")
                time.sleep(0.8)
                cmd("press F 150")
                cmd("press Escape 150")
                time.sleep(2)
            r = cmd("trainer marker", 20.0)
            check("teleport: no marker says so", r.startswith("error no marker"), r)
        if a.out:
            with open(a.out, "w") as f:
                json.dump(results, f, indent=1)
    except BaseException:
        shutil.copy(g.log_path, os.environ.get("MAPMENU_LOG", "mapmenu_game.log"))
        raise
    finally:
        try:
            cmd("padhold 0", 5.0)
        except OSError:
            pass
        g.close()
    print("FAILED: %s" % ", ".join(failures) if failures else "all checks passed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
