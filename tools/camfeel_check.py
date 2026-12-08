#!/usr/bin/env python3
"""Hidden check of the mouse camera's feel (src/game/sa_controls.cpp: `camcol` / SA_CAM_COLAIM, `mouse smooth` / SA_MOUSE_SMOOTH).

    python3 tools/camfeel_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/> \
        [--port 48316] [--rates 40,70,110] [--out result.json]

Starts the game hidden (PS2X_HIDDEN, PS2X_AUDIO_SIM, own control port, a copy of the data directory, SA_CAMFEEL_LOG=1),
skips the intro and stands CJ at 2059.5,-1094.0 (a house wall behind the camera) with the mouse look holding the view at
alpha -1.549 / beta 0.423. Then, from the game's own log lines (one per camera update):
  zoom : 6 s with `camcol 1`, 6 s with `camcol 0`: one-frame out-and-back changes of the Source - Target distance > 5 mm
         (the zoom pulse; expected 0 with camcol 1 when the frame step varies)
  mouse: for each rate, a constant-speed pan (`mouse rate`, whole counts) with `mouse smooth off` and `on`: the coefficient
         of variation of the per-update angular velocity and the steady-state lag behind the input
Pass: camcol 1 has no pulse, and smoothing lowers the CV at the slowest rate while adding less than 8 ms of lag.
"""
import argparse
import json
import os
import re
import statistics as st
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402


def feel_lines(log, tag):
    out = []
    with open(log, errors="replace") as f:
        for line in f:
            if "[camfeel] " + tag + " " in line:
                out.append(dict(re.findall(r"(\w+)=([-\d.,]+)", line)))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 48316, keep=False)
    ap.add_argument("--rates", default="40,70,110")
    ap.add_argument("--out")
    a = ap.parse_args()

    # the scratch folder is kept (the log is read after the run and named in the result line)
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env={"PS2X_CAPTURE_SIZE": "960x672", "SA_CAMFEEL_LOG": "1"}, keep=True,
                           prefix="camfeel_", unset=("SA_MOUSE_SMOOTH", "SA_MOUSE_SMOOTH_MS", "SA_CAM_COLAIM", "SA_CAM_EXACT"),
                           skip=("mods*", "recordings", "backups"), stop="wait", grace=30.0, quit_timeout=20.0, kept_note=None,
                           timeout=60.0)
    log = g.log_path
    cmd = g.send

    result = {"zoom": {}, "mouse": []}
    try:
        g.boot(600.0)
        for c in ("trainer god 1", "trainer time 12 0 freeze", "trainer weather 1", "timing cap 120",
                  "trainer tp 2059.544 -1094.043 24.810"):
            cmd(c)
        time.sleep(8)
        cmd("native 015A")
        time.sleep(2)
        cmd("mouse 0 0 60")
        time.sleep(1.0)
        ml = cmd("mlook")
        al = int(re.search(r"a=(-?\d+)", ml).group(1)) / 1000.0
        be = int(re.search(r"b=(-?\d+)", ml).group(1)) / 1000.0
        cmd("mouse %.4f %.4f 100" % ((al + 1.549) / 0.0025 / 100, (be - 0.4225) / 0.0025 / 100))
        time.sleep(2)
        cmd("mouse 0 0 30000")
        windows = {}
        for v in ("1", "0"):
            cmd("camcol " + v)
            time.sleep(1.0)
            t0 = int(cmd("mouse rate 0 0 1").split("t0=")[-1])
            time.sleep(6)
            windows[v] = (t0, t0 + 6_000_000_000)
        cmd("camcol 1")
        pans = []
        for rate in [int(x) for x in a.rates.split(",")]:
            for mode in ("off", "on"):
                cmd("mouse smooth " + mode)
                time.sleep(1.0)
                t0 = int(cmd("mouse rate %d 0 3000" % rate).split("t0=")[-1])
                time.sleep(3.4)
                pans.append((mode, rate, t0))
                cmd("mouse smooth off")
                cmd("mouse rate %d 0 3000" % -rate)
                time.sleep(3.6)
        cmd("mouse smooth on")
    finally:
        g.stop()

    game = feel_lines(log, "game")
    for v, (t0, t1) in windows.items():
        d = [float(x["dST"]) for x in game if t0 <= int(x["ns"]) < t1]
        dd = [d[i] - d[i - 1] for i in range(1, len(d))]
        pulses = sum(1 for i in range(1, len(dd)) if abs(dd[i - 1]) > 0.005 and abs(dd[i] + dd[i - 1]) < 0.3 * abs(dd[i - 1]))
        result["zoom"]["camcol" + v] = {"updates": len(d), "pulses_5mm": pulses,
                                        "range_mm": round(1000 * (max(d) - min(d)), 2) if d else None}
    ins = [(int(x["ns"]), float(x["used"])) for x in feel_lines(log, "in")]
    for mode, rate, t0 in pans:
        r = [x for x in ins if t0 <= x[0] <= t0 + 3_000_000_000]
        s = [x for x in r if x[0] >= t0 + 400_000_000 and x[0] <= t0 + 2_900_000_000]
        vel = [s[i][1] / ((s[i][0] - s[i - 1][0]) * 1e-6) for i in range(1, len(s)) if s[i][0] > s[i - 1][0]]
        cum, lags = 0.0, []
        for ns, used in r:
            cum += used
            if t0 + 400_000_000 <= ns <= t0 + 2_900_000_000:
                lags.append((rate * (ns - t0) * 1e-9 - cum) / rate * 1000.0)
        cv = st.pstdev(vel) / st.mean(vel) if vel and st.mean(vel) else None
        result["mouse"].append({"mode": mode, "rate": rate, "updates": len(vel), "cv": cv and round(cv, 3),
                                "lag_ms": lags and round(st.mean(lags), 2)})
    print(json.dumps(result, indent=1))
    z = result["zoom"]
    m = {(x["mode"], x["rate"]): x for x in result["mouse"]}
    slow = min(int(x) for x in a.rates.split(","))
    ok = z.get("camcol1", {}).get("pulses_5mm") == 0
    try:
        ok = ok and m[("on", slow)]["cv"] < m[("off", slow)]["cv"] and m[("on", slow)]["lag_ms"] - m[("off", slow)]["lag_ms"] < 8.0
    except (KeyError, TypeError):
        ok = False
    print("PASS" if ok else "FAIL", "(log:", log + ")")
    if a.out:
        with open(a.out, "w") as f:
            json.dump(result, f, indent=1)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
