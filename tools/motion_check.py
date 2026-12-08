#!/usr/bin/env python3
"""Hidden-run check of the temporal upscaler's inputs (docs/UPSCALING.md "Motion vectors"): one hidden game at Grove Street,
noon, Render scale "Match window". Checks that with the upscaler off nothing of the motion path runs, that MetalFX temporal
runs on jittered frames with motion vectors (most native draws paired with their previous frame), and that switching it off
stops the path again. Takes the A/B pictures (off / FSR 1 / MetalFX spatial / MetalFX temporal at 67 % and 50 % render
resolution), the motion-vector view with a turning camera, a driven car seen from the car's camera and from a still camera,
and reads the GPU time of the upscale stage.

    python3 tools/motion_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <a data dir> [--port 49682]
        [--window 1800x1130] [--shots DIR] [--new-game]
        --new-game: a data folder without a save (a fresh Windows machine): the intro cutscenes are skipped and the checks
        run on the street by City Hall (the Grove Street house starts a story cutscene in a new game). Without a temporal
        upscaler of the backend (MetalFX: Apple only), its own checks are skipped; the motion inputs are still checked.
    python3 tools/motion_check.py ... --identity OTHER_EXE [--shots DIR]
        the same still picture (the start's interior, the game held with `pause on`) from --exe and from OTHER_EXE, both with
        every upscaler setting at its default: byte-identical pictures (the switches off leave the picture as it was). With
        --new-game: the intro skipped and the street by City Hall (peds and traffic move: a differing share is printed)

    python3 tools/motion_check.py ... --dlss
        (Windows, a build with SA_STREAMLINE, SA_RHI=vulkan) Streamline loaded at the start (SA_DLSS_PRELOAD=1); DLSS is added
        to the A/B kinds and timed, must run (running=dlss, pictures accumulated) at 67 % and 50 %, and is the temporal
        upscaler of the turning-camera and driven-car pictures instead of MetalFX temporal

--window is in points (a Retina back buffer is twice that). --shots keeps the pictures (PNG) for a look.
Exit 0 when every check passed."""
import hashlib
import os
import re
import statistics
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cliargs  # noqa: E402
import gamectl
from upscale_check import upscale_reply as fields  # the `upscale` reply's key=value words

GROVE = "trainer tp 2495 -1688 14.5 0"  # outside (interior 0)
# --new-game: the house above starts a story cutscene in a game without that mission done; the street by City Hall
# (backend_parity day_street) does not
STREET = "trainer tp 1480.0 -1710.0 14.0 0"


def num(f, key, default=0.0):
    try:
        return float(f.get(key, default))
    except ValueError:
        return default


def start(a, port_offset=0, exe=None, extra_env=None, prefix="motion_check_"):
    env = {"PS2X_GS": "hw", "PS2X_HIDDEN_WINDOW": a.window, "SA_UPSCALE": "0", "SA_NATIVE_WORLD": "1", "SA_NATIVE_VEHICLES": "1",
           "SA_NATIVE_PEDS": "1"}
    env.update(extra_env or {})
    ini = ["iso=" + os.path.abspath(a.iso), "display.scale=0", "display.aspect=0", "display.vsync=0", "display.frame_interp=0",
           "defaults.version=3"]
    return gamectl.HiddenGame(exe or a.exe, a.iso, a.data, a.port + port_offset, env=env, keep=a.keep, prefix=prefix,
                              ini_lines=ini)


def identity(a, check, shots):
    """The default picture from both executables: byte-identical PNGs (and the same pixels)."""
    digests, pixels = [], []
    for i, exe in enumerate((a.exe, a.identity)):
        with start(a, i, exe, prefix="motion_identity_") as g:
            g.boot()
            if a.new_game and not g.skip_cutscenes():
                sys.exit("%s: the new game never reached the player (intro cutscenes not skipped)" % exe)
            g.run("trainer god 1", "trainer time 12 0 freeze", "trainer weather 1", *([STREET] if a.new_game else []))
            time.sleep(8.0 if a.new_game else 6.0)
            g.send("pause on")
            time.sleep(3.0)
            path = os.path.join(shots or g.work, "identity_%d.png" % i)
            g.send("screenshot " + path, 120)
            r = fields(g.send("upscale"))
            check("motion" not in r or (r.get("motion") == "0" and r.get("jitter") == "0" and r.get("mv_frames") == "0"),
                  "%s: the motion path is off (motion=%s jitter=%s mv_frames=%s)" % (os.path.basename(exe), r.get("motion"),
                                                                                   r.get("jitter"), r.get("mv_frames")))
            g.send("pause off")
            try:
                from PIL import Image
                px = Image.open(path).convert("RGB").tobytes()
            except ImportError:
                with open(path, "rb") as fh:
                    px = fh.read()
            digests.append(hashlib.sha256(px).hexdigest())
            pixels.append(px)
            print("  %s  %s  (%s)" % (digests[-1][:16], path, hashlib.sha256(open(exe, "rb").read()).hexdigest()[:16]))
    if digests[0] != digests[1] and len(pixels[0]) == len(pixels[1]):
        # how far apart: a few pixels (a ped's step, the timer-driven animation: hidden runs are not frame-deterministic)
        # or the whole picture
        diff = sum(1 for p, q in zip(pixels[0], pixels[1]) if p != q)
        print("  %.3f %% of the RGB bytes differ" % (100.0 * diff / max(1, len(pixels[0]))))
    check(digests[0] == digests[1], "the two executables draw the same pixels (sha256 of the RGB %s / %s)" % (digests[0][:16],
                                                                                                          digests[1][:16]))


def main():
    ap = cliargs.parser(__doc__)
    gamectl.add_hidden_args(ap, 49682)
    cliargs.add(ap,
                ("--window", {"default": "1800x1130"}),
                ("--shots", "keep the pictures here"),
                ("--identity", "another executable: compare the default picture with it"),
                ("--gpu-timing", {"action": "store_true", "help": "PS2X_RHI_GPU_TIMING=1: the motion passes' GPU time in the log"}),
                ("--new-game", {"action": "store_true", "help": "a data folder without a save: skip the new game's intro cutscenes until the player is there "
                                      "(gamectl skip_cutscenes: Skip pressed until no letterbox is on screen) before the checks"}),
                ("--dlss", {"action": "store_true", "help": "DLSS (Streamline, Windows SA_STREAMLINE builds) checked and used as the temporal kind"}))
    a = ap.parse_args()
    a.iso = os.path.abspath(a.iso)
    # absolute: on Windows the game runs in its own folder (gamectl cwd), where a relative build/sa.exe is not found
    a.exe = os.path.abspath(a.exe)
    a.identity = os.path.abspath(a.identity) if a.identity else None
    shots = os.path.abspath(a.shots) if a.shots else None
    if shots:
        os.makedirs(shots, exist_ok=True)
    check = gamectl.Checks("  ")
    if a.identity:
        identity(a, check, shots)
        print("motion_check identity: %s" % ("ok" if not check.fails else "%d FAILED" % len(check.fails)))
        return 1 if check.fails else 0
    extra = {"PS2X_RHI_GPU_TIMING": "1"} if a.gpu_timing else {}
    if a.dlss:
        extra["SA_DLSS_PRELOAD"] = "1"
    temporal = "dlss" if a.dlss else "metalfx-temporal"  # the temporal kind of the turn / car pictures
    with start(a, extra_env=extra) as g:
        g.boot()
        if a.new_game and not g.skip_cutscenes():
            sys.exit("the new game never reached the player (intro cutscenes not skipped)")
        g.run("trainer god 1", "trainer time 12 0 freeze", "trainer weather 1", STREET if a.new_game else GROVE)
        time.sleep(8.0)
        work = shots or g.work

        def shot(name):
            g.send("screenshot " + os.path.join(work, name + ".png"), 120)

        def up(cmd=""):
            return fields(g.send(("upscale " + cmd).strip()))

        r = up()
        check(r.get("kind") == "off" and r.get("motion") == "0" and r.get("jitter") == "0" and r.get("mv_frames") == "0",
              "default: upscaler off, no motion vectors, no jitter, no motion frame (%s %s %s %s)" % (
                  r.get("kind"), r.get("motion"), r.get("jitter"), r.get("mv_frames")))
        fps = {}
        have_mfx = True  # MetalFX temporal here (Apple); elsewhere its checks are skipped, the motion inputs still checked
        for pct in (67, 50):
            up("pct %d" % pct)
            for kind in ("off", "fsr1", "metalfx", "metalfx-temporal") + (("dlss",) if a.dlss else ()):
                up(kind)
                time.sleep(3.0)
                samples = []
                for _ in range(5):
                    samples.append(float(gamectl.numbers(g.send("perf")).get("game_fps", "0")))
                    time.sleep(0.6)
                fps[(pct, kind)] = statistics.median(samples)
                r = up()
                shot("still_%d_%s" % (pct, kind))
                if kind == "dlss":
                    check(r.get("running") == "dlss" and num(r, "temporal_runs") > 0 and not r.get("why"),
                          "%d %%: DLSS runs (%s, %s accumulated, %s stand-ins, in %s out %s)%s" % (
                              pct, r.get("running"), r.get("temporal_runs"), r.get("temporal_fallbacks"), r.get("in"), r.get("out"),
                              " why=" + r["why"] if r.get("why") else ""))
                if kind == "metalfx-temporal":
                    # without MetalFX (Windows, Linux: `why=` names the reason) the kind runs FSR 1 on the same motion
                    # inputs: the hand-over below is still checked, the scaler itself is not
                    have_mfx = have_mfx and not r.get("why")
                    if not have_mfx:
                        print("  skip %d %%: MetalFX temporal is not here (why=%s): its inputs are checked, not the scaler" % (
                            pct, r.get("why")))
                    else:
                        check(r.get("running") == "metalfx-temporal" and num(r, "temporal_runs") > 0,
                              "%d %%: MetalFX temporal runs (%s, %s accumulated, %s stand-ins)" % (pct, r.get("running"),
                                                                                              r.get("temporal_runs"),
                                                                                              r.get("temporal_fallbacks")))
                    check(r.get("motion") == "1" and r.get("jitter") == "1" and num(r, "mv_published") > 0,
                          "%d %%: motion vectors handed over (%s pictures, %s phases)" % (pct, r.get("mv_published"), r.get("phases")))
                    check(num(r, "paired_pct") > 50.0,
                          "%d %%: most native draws paired with their previous frame (%s %% paired, %s %% camera, %s %% none)" % (
                              pct, r.get("paired_pct"), r.get("camera_pct"), r.get("none_pct")))
                    m_in = re.match(r"(\d+)x(\d+)", r.get("in", ""))
                    check(bool(m_in) and r.get("mv_size", "").startswith(m_in.group(1)),
                          "%d %%: motion target as wide as the picture (%s vs %s)" % (pct, r.get("mv_size"), r.get("in")))
        print("  game fps (median of 5):", ", ".join("%d%% %s %.1f" % (p, k, v) for (p, k), v in fps.items()))
        # GPU time of the upscale stage (its own command buffer, the work before it waited for)
        for kind in ("fsr1", "metalfx", "metalfx-temporal") + (("dlss",) if a.dlss else ()):
            up(kind)
            up("time 1")
            time.sleep(2.0)
            ms = []
            for _ in range(6):
                ms.append(num(up(), "stage_ms", -1.0))
                time.sleep(0.5)
            up("time 0")
            print("  upscale stage GPU ms, 50 %%, %s: median %.3f (%s)" % (kind, statistics.median(ms), " ".join("%.2f" % v for v in ms)))
        # a turning camera (a mouse at a constant speed): the motion vectors and the temporal picture
        up("pct 67")
        up(temporal)
        # turning until `mouse rate 0` below: the pictures before `mvstat` take seconds at a large window (Windows: ~20 s),
        # a fixed 20 s turn could end before the read-back
        g.send("mouse rate 500 0 120000")
        time.sleep(2.0)

        def mvstat():
            up("mvstat")
            time.sleep(1.0)
            r = up()
            return r, "%s %%, mean %s px, max %s px, %s %% of the picture from native draws" % (
                r.get("mv_moving_pct"), r.get("mv_mean_px"), r.get("mv_max_px"), r.get("mv_object_pct"))

        # read back while the turn runs, before the kind switches and the pictures below (Windows: after them it read 0 %
        # moving with the camera visibly turning, a probe without them ~100 %: DLSS_REPORT.md "P2 preparation")
        r, said = mvstat()
        check(num(r, "mv_moving_pct") > 50.0, "turning camera: most native pixels move (%s)" % said)
        shot("turn_temporal")
        up("fsr1")
        time.sleep(1.0)
        shot("turn_fsr1")
        up(temporal)
        up("mv 1 24")
        time.sleep(1.5)
        shot("turn_mv")
        print("  turning camera, with the view on after the pictures (not a check): %s" % mvstat()[1])
        up("mv 0")
        # the frame generation check: the generated in-between picture shown instead of the real one
        r = up("fg 1")
        time.sleep(2.0)
        shot("turn_fg")
        r = up()
        if have_mfx:
            check(num(r, "framegen_runs") > 0, "frame generation check: MetalFX interpolated %s pictures (ok=%s)" % (
                r.get("framegen_runs"), r.get("framegen_ok")))
        else:
            print("  skip frame generation check: MetalFX frame interpolation is not here")
        up("fg 0")
        g.send("mouse rate 0 0 1")
        # a driven car: from its own camera (the world streams past, the car stays), then from a still free camera
        g.send("trainer veh 411 drive")
        time.sleep(2.0)
        g.send("padhold 4000")
        time.sleep(3.0)
        shot("car_temporal")
        up("fsr1")
        time.sleep(0.8)
        shot("car_fsr1")
        up(temporal)
        up("mv 1 24")
        time.sleep(1.0)
        shot("car_mv")
        up("mv 0")
        g.send("trainer freecam 1")
        time.sleep(1.5)
        shot("car_still_cam_temporal")
        up("mv 1 24")
        time.sleep(0.8)
        shot("car_still_cam_mv")
        up("mv 0")
        g.run("padhold 0", "trainer freecam 0")
        r = up("off")
        frames = num(r, "mv_frames")
        time.sleep(2.0)
        r = up()
        check(r.get("motion") == "0" and r.get("jitter") == "0" and num(r, "mv_frames") == frames,
              "upscaler off again: the motion path stops (motion=%s jitter=%s mv_frames %s -> %s)" % (
                  r.get("motion"), r.get("jitter"), frames, r.get("mv_frames")))
        up("pct 100")
    print("motion_check: %s" % ("ok" if not check.fails else "%d FAILED" % len(check.fails)))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
