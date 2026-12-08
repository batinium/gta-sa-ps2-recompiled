#!/usr/bin/env python3
"""Hidden-run check of the idle camera at several frame caps (src/game/sa_timing_idlecam.cpp).

    python tools/idlecam_check.py --port 47980 [--steps 34,17,8] [--delay-ms 20000] [--mode on|off|both] [--out result.json]

Needs a running hidden game (PS2X_HIDDEN=1 PS2X_CONTROL=1 PS2X_CONTROL_PORT=<port>), the player on foot and free, standing
still. For every cap and every mode (`timing idlecam 1` = the fix, `0` = the game's own counting) it
- sets the idle camera's start delay (object 0x6FF2C0 + 0x28, ms of pad idle time at 30 fps; default as set by --delay-ms),
- touches the pad (a short W press), then waits until the idle camera runs and notes the GAME time that took,
- records the sway (0x6FE1C0 + 0x24..0x2C, the offset the shake adds) for --frames game frames and prints how far it moved
  per game second and how often it changed.
At 30 fps the start takes delay-ms of game time in both modes; above 30 only the game's own counting starts early.
"""
import argparse
import json
import math
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

OBJ = 0x006FF2C0
SWAY = 0x006FE1E4  # struct 0x6FE1C0 + 0x24


def cmd(port, text):
    return gamectl.send(text, port, timeout=70.0)


def timing(port):
    return gamectl.reply_fields(cmd(port, "timing"), 1)  # the key=value words after the "ok"


def idle(port):
    out = {}
    for tok in cmd(port, "timing idlecam").split()[1:]:
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def game_ms(port):
    return int(timing(port)["time_ms"])


def wait_game(port, ms, real_limit=300.0):
    t0 = game_ms(port)
    end = time.time() + real_limit
    while time.time() < end:
        if (game_ms(port) - t0) >= ms:
            return
        time.sleep(0.05)


def measure_start(port, delay_ms, limit_game_s):
    if delay_ms > 0:  # pokef needs the game thread to answer; 0 = keep the game's own 90 s
        cmd(port, "pokef 0x%X %.1f" % (OBJ + 0x28, delay_ms))
    else:
        delay_ms = 90000.0
    cmd(port, "key W down")
    time.sleep(0.4)
    cmd(port, "key W up")
    time.sleep(0.3)
    cmd(port, "timing idlecam reset")
    t_touch = game_ms(port)  # the stamp changed at or just before this
    real_end = time.time() + limit_game_s * 6 + 60
    while time.time() < real_end:
        i = idle(port)
        now = game_ms(port)
        if i.get("active") == "1":
            return (now - t_touch) / 1000.0, i
        if now - t_touch > limit_game_s * 1000:
            return None, i
        time.sleep(0.1)
    return None, idle(port)


def measure_sway(port, frames, tmpfile):
    cmd(port, "timing trace %d a:%X,a:%X,a:%X,a:%X" % (frames, SWAY, SWAY + 4, SWAY + 8, 0x6FE834))
    while True:
        r = cmd(port, "timing")
        time.sleep(0.5)
        # the trace is done when it has the frames (dump answers frames=N)
        d = cmd(port, "timing tracedump " + tmpfile)
        if d.startswith("ok frames=") and int(d.split("=")[1]) >= frames:
            break
    rows = []
    with open(tmpfile) as f:
        next(f)
        for line in f:
            p = line.strip().split(",")
            rows.append((int(p[1]), float(p[10]), float(p[11]), float(p[12])))
    if len(rows) < 3:
        return {}
    dur = (rows[-1][0] - rows[0][0]) / 1000.0
    path = 0.0
    changes = 0
    for a, b in zip(rows, rows[1:]):
        d = math.sqrt(sum((b[k] - a[k]) ** 2 for k in (1, 2, 3)))
        path += d
        if d > 1e-7:
            changes += 1
    mean = [sum(r[k] for r in rows) / len(rows) for k in (1, 2, 3)]
    rms = math.sqrt(sum(sum((r[k] - mean[k - 1]) ** 2 for k in (1, 2, 3)) for r in rows) / len(rows))
    return {"frames": len(rows), "game_s": round(dur, 2), "path_per_game_s": round(path / dur, 4) if dur > 0 else None,
            "changes_per_game_s": round(changes / dur, 1) if dur > 0 else None, "rms": round(rms, 4)}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=gamectl.DEFAULT_PORT)
    ap.add_argument("--steps", default="34,17,8", help="fixed game ms per frame (timing step): 34 = the PS2's 30 fps, 17 = 60 fps, 8 = 120 fps")
    ap.add_argument("--delay-ms", type=float, default=0.0, help="0 = the game's own 90000 ms")
    ap.add_argument("--mode", default="both", choices=["on", "off", "both"])
    ap.add_argument("--frames", type=int, default=600)
    ap.add_argument("--out")
    a = ap.parse_args()
    modes = ["0", "1"] if a.mode == "both" else ["1" if a.mode == "on" else "0"]
    result = []
    cmd(a.port, "timing cap 0")
    for cap in [int(c) for c in a.steps.split(",")]:
        cmd(a.port, "timing step %d" % cap)
        time.sleep(4)
        for m in modes:
            cmd(a.port, "timing idlecam " + m)
            secs, info = measure_start(a.port, a.delay_ms, (a.delay_ms or 90000.0) / 1000.0 * 2)
            row = {"step_ms": cap, "fix": m == "1", "delay_ms": a.delay_ms, "start_game_s": secs, "fps": timing(a.port).get("fps")}
            if secs is not None:
                row["sway"] = measure_sway(a.port, a.frames, os.path.join(tempfile.gettempdir(), "idlecam_trace_%d.csv" % a.port))
            row["info"] = info
            print(json.dumps(row), flush=True)
            result.append(row)
    if a.out:
        with open(a.out, "w") as f:
            json.dump(result, f, indent=1)


if __name__ == "__main__":
    main()
