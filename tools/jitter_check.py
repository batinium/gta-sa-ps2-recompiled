#!/usr/bin/env python3
"""The temporal upscaler's jitter sign, measured (docs/UPSCALING.md "The jitter's sign"): one hidden game, a still camera, the
temporal upscaler at 67 % (MetalFX temporal; --dlss: DLSS on Windows + Vulkan), the jitter factors (x, y) in turn (+1,+1)
(-1,-1) (+1,-1) (-1,+1) through `upscale jsign`. With the right sign the accumulated picture is stable; a wrong one makes it
shimmer. For each pair a few pictures are taken 0.5 s apart and the shimmer is the median over a grid of tiles of the mean
absolute luma difference between consecutive pictures (the median leaves out the tiles where a car or a ped moves). Lower is
better; the sweep is repeated and the result is the mean per pair.

    python3 tools/jitter_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <a data dir> [--port 49830]
        [--window 1800x1130] [--rounds 2] [--pictures 4] [--pause] [--new-game] [--dlss]

--pause freezes the game (`pause on`: no traffic or peds moving, so only the upscaler shimmers). Prints the table and the pair
with the lowest shimmer; exit 0 when the default (+1,+1) is within 10 % of the best, 1 when another pair is clearly better
(the sign convention differs), 2 on a tool problem."""
import os
import statistics
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cliargs  # noqa: E402
import gamectl
from upscale_check import upscale_reply as fields

STREET = "trainer tp 1480.0 -1710.0 14.0 0"
GROVE = "trainer tp 2495 -1688 14.5 0"
PAIRS = [(1, 1), (-1, -1), (1, -1), (-1, 1)]


def tile_shimmer(a, b, cols=16, rows=10):
    """Median over the tiles of the mean absolute difference of two equal-size luma images (PIL)."""
    w, h = a.size
    pa, pb = a.tobytes(), b.tobytes()
    vals = []
    for ty in range(rows):
        for tx in range(cols):
            x0, x1, y0, y1 = tx * w // cols, (tx + 1) * w // cols, ty * h // rows, (ty + 1) * h // rows
            total = 0
            for y in range(y0, y1, 2):
                row = y * w
                total += sum(abs(pa[row + x] - pb[row + x]) for x in range(x0, x1, 2))
            vals.append(total / float(max(1, ((y1 - y0 + 1) // 2) * ((x1 - x0 + 1) // 2))))
    return statistics.median(vals)


def main():
    ap = cliargs.parser(__doc__)
    gamectl.add_hidden_args(ap, 49830)
    cliargs.add(ap,
                ("--window", {"default": "1800x1130"}),
                ("--rounds", {"type": int, "default": 2}),
                ("--pictures", {"type": int, "default": 4}),
                ("--pause", {"action": "store_true"}),
                ("--new-game", {"action": "store_true"}),
                ("--dlss", {"action": "store_true"}))
    a = ap.parse_args()
    try:
        from PIL import Image
    except ImportError:
        print("jitter_check needs Pillow")
        return 2
    a.iso, a.exe = os.path.abspath(a.iso), os.path.abspath(a.exe)
    env = {"PS2X_GS": "hw", "PS2X_HIDDEN_WINDOW": a.window, "SA_UPSCALE": "0", "SA_NATIVE_WORLD": "1", "SA_NATIVE_VEHICLES": "1",
           "SA_NATIVE_PEDS": "1"}
    if a.dlss:
        env["SA_DLSS_PRELOAD"] = "1"
    ini = ["iso=" + a.iso, "display.scale=0", "display.aspect=0", "display.vsync=0", "display.frame_interp=0", "defaults.version=3"]
    kind = "dlss" if a.dlss else "metalfx-temporal"
    results = {p: [] for p in PAIRS}
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, keep=a.keep, prefix="jitter_check_", ini_lines=ini) as g:
        g.boot()
        if a.new_game and not g.skip_cutscenes():
            print("the new game never reached the player")
            return 2
        g.run("trainer god 1", "trainer time 12 0 freeze", "trainer weather 1", STREET if a.new_game else GROVE)
        time.sleep(8.0)
        g.send("upscale pct 67")
        g.send("upscale " + kind)
        time.sleep(3.0)
        r = fields(g.send("upscale"))
        if r.get("running") != kind:
            print("%s does not run here (running=%s why=%s)" % (kind, r.get("running"), r.get("why")))
            return 2
        if a.pause:
            g.send("pause on")
            time.sleep(1.0)
        for rnd in range(a.rounds):
            for pair in PAIRS if rnd % 2 == 0 else list(reversed(PAIRS)):
                g.send("upscale jsign %d %d" % pair)
                time.sleep(3.0)
                shots = []
                for i in range(a.pictures):
                    path = os.path.join(g.work, "jit_%d_%d_%d.png" % (pair[0] + 1, pair[1] + 1, i))
                    g.send("screenshot " + path, 120)
                    shots.append(Image.open(path).convert("L"))
                    time.sleep(0.5)
                vals = [tile_shimmer(shots[i], shots[i + 1]) for i in range(len(shots) - 1)]
                results[pair].append(statistics.mean(vals))
                print("  round %d (%+d,%+d): shimmer %s" % (rnd + 1, pair[0], pair[1], " ".join("%.3f" % v for v in vals)), flush=True)
        g.send("upscale jsign 1 1")
        if a.pause:
            g.send("pause off")
    table = {p: statistics.mean(v) for p, v in results.items() if v}
    print("jitter sign, shimmer (lower is steadier):")
    for p in sorted(table, key=table.get):
        print("  (%+d,%+d)  %.3f" % (p[0], p[1], table[p]))
    best = min(table, key=table.get)
    ok = table[(1, 1)] <= table[best] * 1.10
    print("jitter_check: best (%+d,%+d); the default (+1,+1) is %s" % (best[0], best[1], "the best or within 10 %" if ok else "NOT the best"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
