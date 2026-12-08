#!/usr/bin/env python3
"""Visible-window check of MetalFX frame generation (docs/UPSCALING.md "MetalFX frame generation"): the same Frame generation
"MetalFX 2x" as tools/framegen_check.py, but in a real, windowed (display.window=0) game window on this desktop, because a window
with a CAMetalLayer hands out drawables differently from the hidden off-screen one. It opens a window (1280x896) for about a
minute: run it on purpose, never from a sweep.

    python3 tools/framegen_window_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <a data dir> [--cap 60] [--port 49841]

Checks (after the player is in the game): frame generation runs (fg_running=1) with real frames being frames the game drew, the shown
rate is twice the real one, and the presenter's hand-over counters (`fg_diag`: no_inputs, no_textures) do not grow while the 3D picture is
there (no_picture counts the menu / loading frames before it and is fine). Also prints fg_why when it does not run.
Exits non-zero on a failure. Nothing is written outside the scratch folder (a copy of the data dir; the game's sa.ini is a scratch one)."""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl
from upscale_check import upscale_reply as fields


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 49841)
    ap.add_argument("--cap", default="0", help="display.frame_cap (0 unlimited, 60 -> 30 real / 60 shown)")
    ap.add_argument("--size", default="1280x896")
    a = ap.parse_args()
    a.iso, a.exe = os.path.abspath(a.iso), os.path.abspath(a.exe)
    w, h = a.size.split("x")
    check = gamectl.Checks("  ")
    env = {"PS2X_GS": "hw", "SA_NATIVE_WORLD": "1", "SA_NATIVE_VEHICLES": "1", "SA_NATIVE_PEDS": "1", "PS2X_CONTROL": "1"}
    ini = ["iso=" + a.iso, "display.window=0", "display.scale=0", "display.aspect=0", "display.vsync=1", "display.frame_interp=0",
           "display.frame_cap=" + a.cap, "display.framegen=2", "display.fps_counter=2", "defaults.version=4",
           "window.width=" + w, "window.height=" + h, "window.x=80", "window.y=80", "window.maximized=0"]
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, keep=a.keep, prefix="framegen_window_", ini_lines=ini, ini_env=True,
                           start=False)
    g.env.pop("PS2X_HIDDEN", None)  # a visible window: the one thing this check is for
    g.start()
    try:
        g.boot()
        g.run("trainer god 1", "trainer time 12 0 freeze", "trainer weather 1", "trainer tp 2495 -1688 14.5 0")
        time.sleep(10.0)
        r0 = fields(g.send("upscale"))
        if r0.get("fg_max") in (None, "0"):
            print("  skip: MetalFX frame generation is not here (fg_why=%s)" % r0.get("fg_why"))
            return 0
        time.sleep(6.0)
        r1 = fields(g.send("upscale"))
        frames = float(r1.get("fg_frames", 0)) - float(r0.get("fg_frames", 0))

        def diag_of(r):
            return {k: int(v) for k, _, v in (kv.partition(":") for kv in r.get("fg_diag", "").split(",")) if v.isdigit()}

        d0, d1 = diag_of(r0), diag_of(r1)
        check(r1.get("fg_running") == "1" and frames > 20,
              "a visible window: frame generation runs (%d real frames in 6 s, fg_running=%s, fg_why=%s)" % (frames, r1.get("fg_running"), r1.get("fg_why")))
        real, shown = float(r1.get("fg_real_fps", 0)), float(r1.get("fg_shown_fps", 0))
        check(real > 0 and shown > 1.7 * real, "shown is about twice the real rate (%.1f real, %.1f shown)" % (real, shown))
        check(d1.get("ok", 0) - d0.get("ok", 0) > 20 and d1.get("no_inputs", 0) == d0.get("no_inputs", 0) and
              d1.get("no_textures", 0) == d0.get("no_textures", 0),
              "every 3D frame handed its inputs over in those 6 s (fg_diag %s -> %s)" % (r0.get("fg_diag"), r1.get("fg_diag")))
    finally:
        g.close()
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
