#!/usr/bin/env python3
"""Hidden check of the steady camera (controls.steady_camera, src/game/sa_controls.cpp "STEADYCAM").

    python3 tools/steadycam_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/> \
        [--port 48322] [--out result.json]

Starts the game hidden, puts CJ on the open ground of the LS airport and, with the setting off and then on, reads the
rendered camera (TheCamera's matrix) while walking and while driving with no look input: how far the heading and the pitch
move, the widest FOV and the camera's distance to its target. Then, with it on: the look keys (the right stick), the mouse,
a vehicle's look-back key, a scripted camera shake, the idle camera's counter and a wall behind the camera.
Pass: with the setting on the view stays put while walking and driving, and the player's own look still turns it.
"""
import argparse
import json
import math
import os
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

CAM_MATRIX = 0x006FEEB0  # src/game/sa_addr.h kCameraMatrix: right, forward, up, position
THE_CAMERA = 0x006FE530  # kTheCamera; +0x59 active cam, CCam[3] at +0x174, 0x238 apart
PAD0 = 0x00700B40        # kPad0
TP = "1900 -2490 13.6"
WALL = "2059.544 -1094.043 24.810"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 48322)
    ap.add_argument("--out")
    a = ap.parse_args()
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env={"PS2X_CAPTURE_SIZE": "960x672"}, keep=a.keep, prefix="steadycam_",
                           unset=("SA_STEADY_CAMERA", "SA_CAR_RECENTER_MS", "SA_CAM_EXACT"), skip=("mods*", "recordings", "backups"),
                           timeout=60.0)
    cmd = g.send

    def raw(addr, n):
        return bytes.fromhex(cmd("peek 0x%x %d" % (addr, n)).split()[1])

    def floats(addr, n):
        return struct.unpack("<%df" % n, raw(addr, 4 * n))

    def look():
        m = floats(CAM_MATRIX, 15)
        right, fwd, pos = m[0:3], m[4:7], m[12:15]
        cam = THE_CAMERA + 0x174 + 0x238 * raw(THE_CAMERA + 0x59, 1)[0]
        mode = struct.unpack("<h", raw(cam + 0xC, 2))[0]
        src, tgt = floats(cam + 0x19C, 3), floats(cam + 0x148, 3)
        return {"yaw": math.degrees(math.atan2(fwd[1], fwd[0])), "pitch": math.degrees(math.asin(max(-1, min(1, fwd[2])))),
                "roll": math.degrees(math.asin(max(-1, min(1, right[2])))), "pos": pos, "mode": mode,
                "fov": floats(cam + 0xB4, 1)[0], "dist": math.dist(src, tgt), "tgt": tgt}

    def sample(seconds):
        out, end = [], time.time() + seconds
        while time.time() < end:
            out.append(look())
            time.sleep(0.05)
        return out

    def turned(a_, b_):
        return abs((b_ - a_ + 180.0) % 360.0 - 180.0)

    def summary(s):
        return {"samples": len(s), "mode": s[-1]["mode"],
                "yaw_max_deg": round(max(turned(s[0]["yaw"], x["yaw"]) for x in s), 2),
                "pitch_range_deg": round(max(x["pitch"] for x in s) - min(x["pitch"] for x in s), 2),
                "roll_max_deg": round(max(abs(x["roll"]) for x in s), 2),
                "fov_max": round(max(x["fov"] for x in s), 2),
                "dist_range_m": [round(min(x["dist"] for x in s), 2), round(max(x["dist"] for x in s), 2)],
                "moved_m": round(math.dist(s[0]["tgt"], s[-1]["tgt"]), 1)}

    def held(keys, seconds):
        for k in keys:
            cmd("key %s down" % k)
        s = sample(seconds)
        for k in keys:
            cmd("key %s up" % k)
        return s

    def place(where, wait=4.0):
        cmd("trainer tp " + where)
        time.sleep(wait)
        cmd("native 015A")  # the camera behind the player again
        time.sleep(2.0)

    r = {}
    try:
        g.boot(600.0)
        for c in ("trainer god 1", "trainer time 12 0 freeze", "trainer weather 1", "timing cap 60"):
            cmd(c)
        place(TP, 8.0)
        for on in (0, 1):
            cmd("setting controls.steady_camera %d" % on)
            place(TP)
            w = held(["A"], 3.0) + held(["S"], 2.0) + held(["D"], 3.0)
            r["walk_%s" % ("on" if on else "off")] = summary(w)
        cmd("setting controls.steady_camera 0")
        cmd("trainer veh 411 drive", 60.0)
        time.sleep(5)
        for on in (0, 1):
            cmd("setting controls.steady_camera %d" % on)
            place(TP, 3.0)
            time.sleep(2)
            d = held(["W"], 3.0) + held(["W", "A"], 2.5) + held(["W"], 2.0)
            r["drive_%s" % ("on" if on else "off")] = summary(d)
            held(["S"], 2.0)
        # the player's own look, steady camera on
        time.sleep(3)
        for name, keys in (("stick_x", ["L"]), ("stick_y", ["I"])):
            before = look()
            for k in keys:
                cmd("key %s down" % k)
            time.sleep(1.0)
            r[name + "_pad_words"] = struct.unpack("<2h", raw(PAD0 + 4, 4))
            for k in keys:
                cmd("key %s up" % k)
            time.sleep(0.5)
            after = look()
            later = sample(2.0)
            r[name] = {"yaw": round(turned(before["yaw"], after["yaw"]), 2), "pitch": round(after["pitch"] - before["pitch"], 2),
                       "yaw_after_release": summary(later)["yaw_max_deg"], "pitch_after_release": summary(later)["pitch_range_deg"]}
        before = look()
        cmd("mouse 8 0 40")
        time.sleep(1.5)
        r["mouse_car_yaw"] = round(turned(before["yaw"], look()["yaw"]), 2)
        # the view turned far from behind the car, then driving on
        r["drive_held_far"] = summary(held(["W"], 2.5) + held(["W", "D"], 2.0))
        held(["S"], 2.0)
        time.sleep(2)
        for name, k in (("look_left", "Q"), ("look_right", "E")):
            before = look()
            cmd("key %s down" % k)
            time.sleep(1.0)
            words = struct.unpack("<20h", raw(PAD0, 40))
            r[name] = {"pad_words_set": [hex(2 * i) for i, w in enumerate(words) if w], "yaw": round(turned(before["yaw"], look()["yaw"]), 2)}
            cmd("key %s up" % k)
            time.sleep(1.0)
            r[name]["yaw_after"] = round(turned(before["yaw"], look()["yaw"]), 2)
        # on foot: shake, idle counter, wall
        cmd("setting controls.steady_camera 0")
        cmd("key F down")
        time.sleep(0.3)
        cmd("key F up")
        time.sleep(5)
        r["ctx_after_exit"] = cmd("ctx")
        for on in (0, 1):
            cmd("setting controls.steady_camera %d" % on)
            place(TP)
            time.sleep(2)
            cmd("native 0003 900")  # SHAKE_CAM
            s = sample(0.8)
            cmd("timing idlecam reset")
            time.sleep(3)
            idle = gamectl.numbers(cmd("timing idlecam"))
            r["shake_%s" % ("on" if on else "off")] = {
                "pos_range_m": round(max(math.dist(s[0]["pos"], x["pos"]) for x in s), 4), "idle_frames": idle.get("idle_frames")}
        place(WALL, 8.0)
        dists = []
        for _ in range(8):
            cmd("mouse %.1f 0 20" % (math.pi / 4 / 0.0025 / 20))
            time.sleep(1.2)
            dists.append(round(look()["dist"], 2))
        r["wall_dist_m"] = dists
    finally:
        g.stop()
    print(json.dumps(r, indent=1))
    ok = True
    for k in ("walk_on", "drive_on"):
        ok = ok and r[k]["yaw_max_deg"] < 1.0 and r[k]["pitch_range_deg"] < 1.0 and r[k]["moved_m"] > 1.0
    ok = ok and r["stick_x"]["yaw"] > 5 and r["stick_x"]["yaw_after_release"] < 1.0 and r["mouse_car_yaw"] > 5
    ok = ok and r["look_left"]["yaw"] > 45 and r["look_left"]["yaw_after"] < 5
    ok = ok and r["look_right"]["yaw_after"] < 5 and r["drive_held_far"]["yaw_max_deg"] < 1.0
    print("PASS" if ok else "FAIL")
    if a.out:
        with open(a.out, "w") as f:
            json.dump(r, f, indent=1)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
