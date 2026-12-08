#!/usr/bin/env python3
"""Hidden-run check of the upscalers (docs/UPSCALING.md): one hidden game, each upscaler switched on live with the
`upscale` command; checks that what is asked for runs (or falls back with a reason), at the sizes expected, and that the
captured picture is not black. Then Render scale "Match window" at a render resolution of 67 %.

    python3 tools/upscale_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <a data dir> [--port 49790]
        [--window 1800x1130] [--shots DIR]

--window is in points (a Retina back buffer is twice that). --shots keeps the captures (PNG) for a look.
--dlss (Windows, a build with SA_STREAMLINE, SA_RHI=vulkan): Streamline is loaded at the start (SA_DLSS_PRELOAD=1) and
`upscale dlss` must run DLSS itself; with the reason in the log and the reply when it cannot (no RTX GPU, no DLLs). Without
--dlss `upscale dlss` must fall back to FSR 1 with a why= (Streamline is never loaded then: no [streamline] line in the log).
Exit 0 when every check passed."""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cliargs  # noqa: E402
import gamectl


def upscale_reply(reply):
    """The `upscale` reply's key=value words (gamectl.reply_fields); why= is free text to the end of the line."""
    head, _, why = reply.partition(" why=")
    out = gamectl.reply_fields(head)
    if why:
        out["why"] = why
    return out


def luma_of_png(path):
    """Mean luma of a PNG (PIL when there; None when it cannot be read)."""
    try:
        from PIL import Image
    except ImportError:
        return None
    im = Image.open(path).convert("L").resize((64, 40))
    px = im.tobytes()
    return sum(px) / len(px)


def main():
    ap = cliargs.parser(__doc__)
    gamectl.add_hidden_args(ap, 49790)
    cliargs.add(ap,
                ("--window", {"default": "1800x1130"}),
                ("--shots", "keep the captures here"),
                ("--dlss", {"action": "store_true", "help": "Streamline loaded at the start: `upscale dlss` runs DLSS (Windows, SA_STREAMLINE)"}))
    a = ap.parse_args()
    shots = os.path.abspath(a.shots) if a.shots else None
    if shots:
        os.makedirs(shots, exist_ok=True)
    # the render scale from sa.ini, not PS2X_HW_SCALE: an environment override would refuse the live change below
    env = {"PS2X_GS": "hw", "PS2X_HIDDEN_WINDOW": a.window, "SA_UPSCALE": "0"}
    if a.dlss:
        env["SA_DLSS_PRELOAD"] = "1"
    ini = ["iso=" + os.path.abspath(a.iso), "display.scale=2", "display.aspect=0", "display.vsync=0", "display.frame_interp=0",
           "defaults.version=3"]
    check = gamectl.Checks("  ")
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, keep=a.keep, prefix="upscale_check_", ini_lines=ini) as g:
        g.boot()
        g.send("trainer god 1")
        work = shots or g.work

        def shot(name):
            path = os.path.join(work, name + ".png")
            g.send("screenshot " + path, 120)
            return luma_of_png(path) if os.path.exists(path) else None

        r = upscale_reply(g.send("upscale"))
        check(r.get("kind") == "off" and r.get("running") == "off", "default: upscaler off, nothing runs (%s)" % r.get("running"))
        lum_off = shot("off")
        cases = [("fsr1", "fsr1"), ("metalfx", "metalfx" if sys.platform == "darwin" else "fsr1"), ("dlss", "dlss" if a.dlss else "fsr1")]
        for ask, expect in cases:
            g.send("upscale " + ask)
            time.sleep(2.0)
            r = upscale_reply(g.send("upscale"))
            if ask == "dlss" and not a.dlss:
                check("why" in r, "upscale dlss without Streamline: FSR 1 with a reason (why=%s)" % r.get("why"))
            check(r.get("running") == expect, "upscale %s: runs %s (expected %s)%s" % (ask, r.get("running"), expect,
                                                                                     " why=" + r["why"] if "why" in r else ""))
            m_in = re.match(r"(\d+)x(\d+)", r.get("in", "")); m_out = re.match(r"(\d+)x(\d+)", r.get("out", ""))
            check(bool(m_in and m_out) and int(m_out.group(2)) > int(m_in.group(2)),
                  "upscale %s: enlarges %s -> %s" % (ask, r.get("in"), r.get("out")))
            lum = shot(ask)
            check(lum is None or (lum_off is not None and lum > 5 and abs(lum - lum_off) < 40),
                  "upscale %s: picture not black, close to off's brightness (%s vs %s)" % (ask, lum, lum_off))
        # Match window at 67 %: the frame is drawn at about two thirds of the window and enlarged
        check(g.send("setting display.scale 0").startswith("ok 0"), "Render scale set to Match window live")
        g.send("upscale fsr1")
        g.send("upscale pct 67")
        time.sleep(3.0)
        r = upscale_reply(g.send("upscale"))
        m_in = re.match(r"(\d+)x(\d+)", r.get("in", "")); m_out = re.match(r"(\d+)x(\d+)", r.get("out", ""))
        ratio = int(m_in.group(2)) / int(m_out.group(2)) if m_in and m_out and int(m_out.group(2)) else 0.0
        check(r.get("running") == "fsr1" and 0.62 < ratio < 0.72, "Match window at 67 %%: %s -> %s (%.2f)" % (r.get("in"), r.get("out"), ratio))
        lum = shot("match67_fsr1")
        check(lum is None or lum > 5, "Match window at 67 %%: picture not black (%s)" % lum)
        if a.dlss:  # DLSS at 67 % of the window: Quality
            g.send("upscale dlss")
            time.sleep(3.0)
            r = upscale_reply(g.send("upscale"))
            check(r.get("running") == "dlss" and int(r.get("temporal_runs", "0")) > 0,
                  "Match window at 67 %%: DLSS runs (%s, %s accumulated, %s stand-ins)%s" % (
                      r.get("running"), r.get("temporal_runs"), r.get("temporal_fallbacks"), " why=" + r["why"] if "why" in r else ""))
            lum = shot("match67_dlss")
            check(lum is None or lum > 5, "Match window at 67 %%, DLSS: picture not black (%s)" % lum)
        g.send("upscale off")
        g.send("upscale pct 100")
        g.stop()
        try:
            with open(g.log_path, errors="replace") as fh:
                loaded = "[streamline]" in fh.read()
        except OSError:
            loaded = None
        if loaded is not None and sys.platform == "win32":
            check(loaded == a.dlss, "Streamline %s (a [streamline] line in the log: %s)" % (
                "loaded at the start" if a.dlss else "never loaded without --dlss", loaded))
    print("upscale_check: %s" % ("ok" if not check.fails else "%d FAILED" % len(check.fails)))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
