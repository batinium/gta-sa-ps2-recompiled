#!/usr/bin/env python3
"""Hidden-run check of the heat haze (src/game/sa_heat_haze.cpp, gs_hw.cpp smallSquares).

    python tools/heathaze_check.py --exe build/sa --iso SA.iso --data DATA [--port 47712] [--ini sa.ini] [--out DIR]

Puts CJ in Los Santos on an extra sunny afternoon (weather 0, 15:40, clock running so the haze fades in), then:
- `heathaze`: CWeather::HeatHaze is 1 and HeatHazeFX draws; the renderer saw the haze draws as such (gs > 0);
- for motion blur 0, 1, 2 a burst of frames: the mean change between consecutive frames (the haze squares drift up
  every frame) must be about the same in all three - before the fix Strong tripled the haze's blend (mean ~2-3) and Off
  removed the haze (mean ~0.1-0.3, what peds and traffic alone change);
- `heathaze 0`: HeatHazeFX is skipped and the picture changes only by what moves in it; each motion blur mode's mean
  must be clearly above that; `heathaze 1` brings it back.
Frames go to --out (default: a temp folder). Exit 1 on a failed check.
"""
import glob
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cliargs  # noqa: E402
import gamectl  # noqa: E402
from toolchain import read_png  # noqa: E402


def mean_change(folder):
    """The mean absolute RGB change between consecutive burst frames that differ (a repeated present is skipped)."""
    frames = [b"".join(read_png(p)[2]) for p in sorted(glob.glob(os.path.join(folder, "burst_*.png")))]
    out = []
    step = 7  # every 7th byte is enough for a mean
    for pa, pb in zip(frames, frames[1:]):
        n = min(len(pa), len(pb))
        d = sum(abs(x - y) for x, y in zip(pa[0:n:step], pb[0:n:step])) / max(1, len(range(0, n, step)))
        if d > 0.02:
            out.append(d * 3)  # per pixel (RGB summed), as the capture diffs in the report
    return sum(out) / len(out) if out else 0.0


def main():
    ap = cliargs.parser(__doc__)
    gamectl.add_hidden_args(ap, 47712)
    cliargs.add(ap,
                ("--ini", "a sa.ini to copy in (e.g. the player's)"),
                ("--out", "folder for the bursts (default: a temp folder)"))
    a = ap.parse_args()
    out = a.out or tempfile.mkdtemp(prefix="heathaze_check_")
    os.makedirs(out, exist_ok=True)
    checks = gamectl.Checks()
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, keep=a.keep, prefix="heathaze_", ini=a.ini, stop="kill",
                           skip=gamectl.SKIP_DATA + ("mods*", "recordings", "captures"), quit_timeout=30.0, timeout=60.0)
    with g:
        g.boot(900.0)
        g.wait_player()
        c = g.send
        c("trainer god 1")
        c("trainer tp 1844.0 -1428.5 13.1")
        time.sleep(6)
        c("trainer weather 0")
        c("trainer time 15 40")  # not frozen: CWeather::HeatHaze steps 0.05 per game minute
        time.sleep(40)

        def state():
            r = c("heathaze")
            print(r)
            return gamectl.numbers(r)

        def burst(label):
            d = os.path.join(out, label)
            os.makedirs(d, exist_ok=True)
            c("burst %s 8" % d)
            time.sleep(4)
            m = mean_change(d)
            print("%-10s mean change %.2f" % (label, m))
            return m

        s0 = state()
        checks(float(s0.get("haze", 0)) > 0.9, "CWeather::HeatHaze is on (%s)" % s0.get("haze"))
        checks(int(s0.get("hooked", 0)) == 1, "HeatHazeFX hooked")
        means = {}
        for mb in (2, 1, 0):
            print(c("motionblur %d" % mb))
            time.sleep(1)
            means[mb] = burst("mb%d" % mb)
        s1 = state()
        checks(int(s1.get("drawn", 0)) > int(s0.get("drawn", 0)), "HeatHazeFX drew")
        checks(int(s1.get("gs", 0)) > int(s0.get("gs", 0)), "the renderer told the haze draws apart from the speed blur")
        lo, hi = min(means.values()), max(means.values())
        checks(hi < 1.5 * lo + 0.2, "the motion blur mode does not change the haze (means %s)" % means)
        print(c("heathaze 0"))
        time.sleep(1)
        off = burst("haze_off")
        s2 = state()
        checks(int(s2.get("skipped", 0)) > int(s1.get("skipped", 0)), "heathaze 0 skips HeatHazeFX")
        # peds and traffic still move (~0.3 without the haze): the haze must add clearly more than that in every mode
        checks(lo > off + 0.2, "the haze moves with every motion blur mode (lowest %.2f, haze off %.2f)" % (lo, off))
        print(c("heathaze 1"))
        time.sleep(1)
        back = burst("haze_on")
        checks(back > off + 0.2, "heathaze 1 brings it back (%.2f, off %.2f)" % (back, off))
    print("frames:", out)
    print("heathaze_check: %d failed" % len(checks.fails))
    sys.exit(1 if checks.fails else 0)


if __name__ == "__main__":
    main()
