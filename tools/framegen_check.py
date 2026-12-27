#!/usr/bin/env python3
"""Hidden-run check of MetalFX frame generation (docs/UPSCALING.md "MetalFX frame generation"): one hidden game (no window,
the Metal back buffer is a texture) with Frame generation "MetalFX 2x" chosen at the start. Checks that it runs with every
upscaler (Off, FSR 1, MetalFX, MetalFX temporal) and keeps running through quick upscaler / Render resolution changes, that
the shown frames are twice the real ones, that the generated picture reaches the check's read-back (a PNG) and is the picture
of the real frame with the HUD on it, that Frame interpolation turns it off and it turns Frame interpolation off, that the
frame cap counts the real frames (SA_FG_CAP_REAL=0: the shown ones, so cap / 2 real), and that nothing in the log says the interpolation failed.

    python3 tools/framegen_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <a data dir> [--port 49810]
        [--window 1800x1130] [--shots DIR] [--new-game]

What it cannot show: real display timing (the presents with a drawable and their times need a window with focus); the pacing
is checked headless by tools/framegen_pace_check.py. --shots keeps the generated / real pictures (PNG) for a look.
Exit 0 when every check passed."""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cliargs  # noqa: E402
import gamectl
from upscale_check import upscale_reply as fields  # the `upscale` reply's key=value words

STREET = "trainer tp 1480.0 -1710.0 14.0 0"  # the street by City Hall (a new game's start has no Grove Street house)
GROVE = "trainer tp 2495 -1688 14.5 0"


def num(f, key, default=0.0):
    try:
        return float(f.get(key, default))
    except ValueError:
        return default


def main():
    ap = cliargs.parser(__doc__)
    gamectl.add_hidden_args(ap, 49810)
    cliargs.add(ap,
                ("--window", {"default": "1800x1130"}),
                ("--shots", "keep the pictures here"),
                ("--new-game", {"action": "store_true", "help": "a data folder without a save: skip the intro cutscenes first"}))
    a = ap.parse_args()
    a.iso = os.path.abspath(a.iso)
    a.exe = os.path.abspath(a.exe)
    shots = os.path.abspath(a.shots) if a.shots else None
    if shots:
        os.makedirs(shots, exist_ok=True)
    check = gamectl.Checks("  ")
    env = {"PS2X_GS": "hw", "PS2X_HIDDEN_WINDOW": a.window, "SA_UPSCALE": "0", "SA_NATIVE_WORLD": "1", "SA_NATIVE_VEHICLES": "1",
           "SA_NATIVE_PEDS": "1"}
    # the frame generation is chosen in sa.ini (the start-up path: the device gets the multiplier before it exists)
    ini = ["iso=" + a.iso, "display.scale=0", "display.aspect=0", "display.vsync=0", "display.frame_interp=0", "display.frame_cap=0",
           "display.framegen=2", "display.fps_counter=2", "display.fps_counter_style=1", "defaults.version=3"]
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, keep=a.keep, prefix="framegen_check_", ini_lines=ini) as g:
        g.boot()
        if a.new_game and not g.skip_cutscenes():
            sys.exit("the new game never reached the player (intro cutscenes not skipped)")
        g.run("trainer god 1", "trainer time 12 0 freeze", "trainer weather 1", STREET if a.new_game else GROVE)
        time.sleep(8.0)
        work = shots or g.work

        def up(cmd=""):
            return fields(g.send(("upscale " + cmd).strip()))

        def settle(seconds=3.0):
            time.sleep(seconds)
            return up()

        r = up()
        if not r.get("fg_max") or r.get("fg_max") == "0":
            print("  skip: MetalFX frame generation is not here (fg_why=%s): macOS 26 and an Apple GPU are needed" % r.get("fg_why"))
            return 0
        check(r.get("framegen_setting") == "2" and r.get("fg_loaded") == "1" and r.get("fg_multiplier") == "2",
              "chosen in sa.ini: loaded, 2x (%s %s %s)" % (r.get("framegen_setting"), r.get("fg_loaded"), r.get("fg_multiplier")))
        # ---- runs with every upscaler, and the shown frames are twice the real ones ----------------------------------
        up("pct 67")
        for kind in ("off", "fsr1", "metalfx", "metalfx-temporal"):
            up(kind)
            r0 = settle(2.0)
            time.sleep(3.0)
            r1 = up()
            frames, presented = num(r1, "fg_frames") - num(r0, "fg_frames"), num(r1, "fg_presented") - num(r0, "fg_presented")
            check(r1.get("fg_running") == "1" and frames > 20,
                  "%s: frame generation runs (%d real frames in 3 s, fg_running=%s, why=%s)" % (
                      kind, frames, r1.get("fg_running"), r1.get("fg_why")))
            # generated pictures: every real frame but the two warming up after a cut or a camera jump; a few cuts are fine
            check(frames > 0 and presented >= 1.8 * frames,
                  "%s: shown frames are about twice the real ones (%d presented / %d real)" % (kind, presented, frames))
            check(num(r1, "fg_shown_fps") > 1.7 * max(1.0, num(r1, "fg_real_fps")) and num(r1, "fg_shown_fps") > 0,
                  "%s: the FPS counter's numbers: %.1f shown, %.1f real" % (kind, num(r1, "fg_shown_fps"), num(r1, "fg_real_fps")))
            if kind in ("fsr1", "metalfx-temporal"):
                check(num(r1, "hudless_shown") > 0, "%s: the HUD-less copy is taken (%s pictures)" % (kind, r1.get("hudless_shown")))
        # the presenter's hand-over: every 3D frame gave the interpolator its inputs (the same counters a visible window is judged by,
        # tools/framegen_window_check.py)
        def diag_of(r):
            return {k: int(v) for k, _, v in (kv.partition(":") for kv in r.get("fg_diag", "").split(",")) if v.isdigit()}

        d0, d1 = diag_of(r0), diag_of(r1)  # the last 3 s of the loop above (metalfx-temporal, steady)
        check(d1.get("ok", 0) - d0.get("ok", 0) > 20 and d1.get("no_inputs", 0) == d0.get("no_inputs", 0) and
              d1.get("no_textures", 0) == d0.get("no_textures", 0),
              "every 3D frame handed its inputs over (fg_diag %s -> %s)" % (r0.get("fg_diag"), r1.get("fg_diag")))
        # ---- the generated picture is the picture of the real frame, HUD on it ---------------------------------------
        up("fsr1")
        g.send("pause on")
        settle(3.0)
        real = os.path.join(work, "real_paused.png")
        gen = os.path.join(work, "generated_paused.png")
        g.send("screenshot " + real, 120)
        r = fields(g.send("upscale fgshot " + gen))
        check(os.path.exists(gen) and r.get("fgshot", "none") != "none", "the generated picture was written (%s)" % r.get("fgshot"))
        try:
            from PIL import Image, ImageChops

            if os.path.exists(gen) and os.path.exists(real):
                gi, ri = Image.open(gen).convert("RGB"), Image.open(real).convert("RGB")
                mean = sum(gi.convert("L").tobytes()) / float(gi.size[0] * gi.size[1])
                check(mean > 8, "the generated picture is not black (mean luma %.1f)" % mean)
                if gi.size == ri.size:
                    diff = ImageChops.difference(gi, ri).convert("L")
                    d = sum(diff.tobytes()) / float(diff.size[0] * diff.size[1])
                    w, h = gi.size
                    hud = diff.crop((int(w * 0.80), int(h * 0.02), w, int(h * 0.12)))  # the clock and money, top right
                    dh = sum(hud.tobytes()) / float(hud.size[0] * hud.size[1])
                    check(d < 6.0, "the paused generated picture equals the real one (mean abs difference %.2f of 255)" % d)
                    check(dh < 8.0, "and its HUD (top right) is the real one (%.2f)" % dh)
                else:
                    check(False, "the generated picture is as large as the real one (%s vs %s)" % (gi.size, ri.size))
        except ImportError:
            print("  skip pixel comparison: Pillow is not installed")
        g.send("pause off")
        # ---- quick switching keeps it running (the crash fix's rule: inputs only from this frame) -----------------------
        order = ["off", "fsr1", "metalfx-temporal", "metalfx", "off", "metalfx-temporal", "fsr1", "metalfx", "metalfx-temporal", "off",
                 "fsr1", "metalfx-temporal"]
        for i, kind in enumerate(order):
            up(kind)
            time.sleep(0.25)
            if i % 3 == 0:
                up("pct %d" % (50, 67, 100, 77)[i // 3 % 4])
        r = settle(3.0)
        check(r.get("fg_running") == "1", "after 12 upscaler changes and 4 render resolutions: still running (%s)" % r.get("fg_running"))
        up("pct 67")
        # ---- a turning camera: frames made from real motion ----------------------------------------------------------
        up("metalfx-temporal")
        g.send("mouse rate 500 0 120000")
        r0 = settle(2.0)
        time.sleep(4.0)
        r1 = up()
        g.send("mouse rate 0 0 1")
        frames, presented = num(r1, "fg_frames") - num(r0, "fg_frames"), num(r1, "fg_presented") - num(r0, "fg_presented")
        check(r1.get("fg_running") == "1" and presented >= 1.6 * frames > 0,
              "turning camera, MetalFX temporal: %d real, %d shown, running=%s" % (frames, presented, r1.get("fg_running")))
        g.send("upscale fgshot " + os.path.join(work, "generated_turning.png"))
        g.send("screenshot " + os.path.join(work, "real_turning.png"), 120)
        # ---- exclusive with Frame interpolation, both ways -----------------------------------------------------------
        g.send("setting display.frame_interp 1")
        time.sleep(1.0)
        r = up()
        check(r.get("framegen_setting") == "0" and r.get("fg_running") == "0",
              "Frame interpolation turned on: frame generation off (%s, running %s)" % (r.get("framegen_setting"), r.get("fg_running")))
        g.send("setting display.framegen 2")
        time.sleep(1.5)
        r = up()
        fi = g.send("setting display.frame_interp")
        check(r.get("framegen_setting") == "2" and " 0" in fi.replace("=", " "),
              "Frame generation turned on: Frame interpolation off (%s)" % fi)
        r = settle(3.0)
        check(r.get("fg_running") == "1", "and it runs again (%s)" % r.get("fg_running"))
        # ---- the frame cap counts the real frames (SA_FG_CAP_REAL=0: the shown ones, so the real ones are held to cap / 2) ----
        up("off")
        per_real = 2 if os.environ.get("SA_FG_CAP_REAL") == "0" else 1
        for cap in (60, 90):
            want_real = cap / per_real
            g.send("setting display.frame_cap %d" % cap)
            r0 = settle(2.5)
            time.sleep(4.0)
            r1 = up()
            limit = 1e6 / want_real if want_real > 30 else 0  # 30 or less is left to the game's own cap, as with cap 30 below
            check(abs(num(r1, "fg_limit_us") - limit) < 100,
                  "frame cap %d: the limit for the real frames %d us (%.0f us wanted)" % (cap, num(r1, "fg_limit_us"), limit))
            most = want_real if limit else cap
            real = (num(r1, "fg_frames") - num(r0, "fg_frames")) / 4.0
            check(20 < real < most * 1.1,  # no fixed lower target: how fast this computer is does not count
                  "frame cap %d: %.1f real frames a second (%.0f at most), %.1f shown" % (cap, real, most, num(r1, "fg_shown_fps")))
        # a cap below 60: the real frames cannot be held that low without stalling the game's own frames (Metal): no limit,
        # the game's own cap (30) paces them
        g.send("setting display.frame_cap 30")
        r0 = settle(2.5)
        time.sleep(3.0)
        r1 = up()
        real = (num(r1, "fg_frames") - num(r0, "fg_frames")) / 3.0
        check(num(r1, "fg_limit_us") == 0, "frame cap 30: no limit for the real frames (%s us)" % r1.get("fg_limit_us"))
        check(real > 20, "frame cap 30: the game still runs (%.1f real frames a second)" % real)
        # the game draws every other VBlank here; a drawn-nothing frame is no camera cut (gs_hw.cpp frameDrewNothing), so it generates:
        # the shown rate is twice the game's 30 (the cap names the real frames only where they can be held below the game's own cap)
        check(r1.get("fg_running") == "1", "frame cap 30: frame generation runs (fg_running=%s, why=%s)" % (r1.get("fg_running"), r1.get("fg_why")))
        check(num(r1, "fg_shown_fps") > 1.7 * max(num(r1, "fg_real_fps"), 1.0),
              "frame cap 30: shown %.1f fps vs real %.1f (twice)" % (num(r1, "fg_shown_fps"), num(r1, "fg_real_fps")))
        up("metalfx-temporal")
        t0 = settle(2.5)
        time.sleep(3.0)
        t1 = up()
        dr = num(t1, "temporal_resets") - num(t0, "temporal_resets")
        dn = num(t1, "temporal_runs") - num(t0, "temporal_runs")
        check(dn > 20 and dr < 0.2 * dn, "frame cap 30, MetalFX temporal: %d resets in %d runs (not every frame)" % (dr, dn))
        check(num(t1, "hud_after") > 0, "MetalFX temporal: the HUD is drawn after the upscaler (hud_after %s, cumulative; with frame generation the HUD pass is the generator's UI texture)" % t1.get("hud_after"))
        up("off")
        g.send("setting display.frame_cap 0")
        r = settle(2.5)
        check(num(r, "fg_limit_us") == 0 and num(r, "fg_real_fps") > 20, "Unlimited: no limit, %.0f real fps" % num(r, "fg_real_fps"))
        # ---- off, and the log -----------------------------------------------------------------------------------
        g.send("setting display.framegen 0")
        r = settle(2.0)
        check(r.get("fg_running") == "0" and r.get("fg_loaded") == "0", "turned off: not running, not loaded")
        g.send("setting display.framegen 2")
        r = settle(3.0)
        check(r.get("fg_running") == "1", "and on again at run time (%s)" % r.get("fg_running"))
        g.stop()
        try:
            with open(g.log_path, errors="replace") as fh:
                log = fh.read()
        except OSError:
            log = ""
        bad = [ln for ln in log.splitlines() if ("MetalFX could not" in ln or "frame generation" in ln and ("refused" in ln or "could not" in ln)
                                                   or "device_lost" in ln or "MTLCommandBuffer" in ln and "error" in ln.lower())]
        check(not bad, "the log has no frame generation / device error (%s)" % (bad[0] if bad else "none"))
        check("[rhi] metal: frame generation" in log, "the log says the interpolator was made")
    print("framegen_check: %s" % ("ok" if not check.fails else "%d FAILED" % len(check.fails)))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
