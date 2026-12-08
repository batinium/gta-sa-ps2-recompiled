#!/usr/bin/env python3
"""Run the built game for a while and keep its output (testing / scripted runs).

    python tools/run.py [seconds=60] [logname=run] [--iso ISO] [--hidden] [--control]

Runs in build/run/ (so files the game or the debug switches write land there), logs stdout+stderr to
build/run/<logname>.log and stops the game after <seconds> (0 = until it exits). Environment variables
(PS2X_*, SA_*) pass through; nothing else is set for the renderer: sa.exe runs as a double click starts it. Exit code 124 means the time ran out, as with `timeout`.

The window is shown (a run started by hand). --hidden: no window on the desktop, the physical keyboard / mouse /
gamepad ignored, sound off (virtual output device; PS2X_AUDIO_REAL=1 for sound), the control channel open - what the test tools use (tools/rig.py passes it; the user's
choice of 2026-10-24: test runs hidden); SA_TEST_VISIBLE=1 shows those too. --control opens the control channel with
the window shown. --visible is accepted and is the default.
"""
import argparse
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import toolchain as tc  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("seconds", nargs="?", type=float, default=60.0)
    ap.add_argument("logname", nargs="?", default="run")
    ap.add_argument("--iso", help="disc image (default: see tools/toolchain.py find_iso)")
    ap.add_argument("--hidden", action="store_true", help="no window, no physical input; control channel on (test runs)")
    ap.add_argument("--visible", action="store_true", help="the default: the window shown")
    ap.add_argument("--control", action="store_true", help="control channel on (tools/gamectl.py) with the window shown")
    a = ap.parse_args()

    if not os.path.isfile(tc.SA_EXE):
        tc.fail("not built yet: python tools/build.py --recompile")
    iso = tc.find_iso(a.iso)
    rundir = os.path.join(tc.BUILD, "run")
    os.makedirs(rundir, exist_ok=True)
    log = os.path.join(rundir, a.logname + ".log")
    with open(log, "w", encoding="utf-8") as f:
        env = dict(os.environ)
        env.setdefault("PS2X_CAPTURE_SIZE", "960x672")  # control-channel screenshots independent of the window size
        env.setdefault("SA_SKIP_MOVIES", "1")  # test runs boot straight on (SA_SKIP_MOVIES=0 plays the intro movies)
        tc.test_window(env, visible=not a.hidden)
        if a.hidden and env.get("PS2X_AUDIO_REAL") != "1":
            env.setdefault("PS2X_AUDIO_SIM", "1")  # [gta-recomp] hidden runs are silent (virtual output device)
        if a.control:
            env["PS2X_CONTROL"] = "1"
        proc = subprocess.Popen([tc.SA_EXE, iso], cwd=rundir, stdout=f, stderr=subprocess.STDOUT, env=env)
        try:
            code = proc.wait(timeout=a.seconds if a.seconds > 0 else None)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            code = 124
    with open(log, encoding="utf-8", errors="replace") as f:
        lines = sum(1 for _ in f)
    print(f"exit={code} lines={lines}")
    sys.exit(0 if code in (0, 124) else code)


if __name__ == "__main__":
    main()
