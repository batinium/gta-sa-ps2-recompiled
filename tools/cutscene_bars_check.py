#!/usr/bin/env python3
"""Hidden check of Display > Cutscene black bars (src/game/sa_display.cpp `drawBorders`).

    python3 tools/cutscene_bars_check.py --exe build/sa --iso ISO --data DIR [--shots DIR] [--scenes] [--vu1]

From the test save, outside at noon, the script's SWITCH_WIDESCREEN puts the bars up in four picture shapes (4:3, 16:9, 21:9 and the
20:9 window of a phone). In each:
  off (the default)  no dark row at the top or the bottom, while the camera's flag is set as before
  on                 both bars black over the whole width, the picture between them as before
  a fade             covers the whole picture with the bars off, and the picture comes back
Without the flag the setting changes nothing. --scenes: also the first mission's scene, played with the bars off and on.
--vu1: the world, vehicles and people drawn the PS2's way instead of by the native renderer.
Pictures are only kept with --shots; never put them in git.
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cliargs  # noqa: E402
import gamectl  # noqa: E402
from edge_check import PLACES  # noqa: E402

SHAPES = (("4x3", 43, 4 / 3), ("16x9", 169, 16 / 9), ("21x9", 219, 21 / 9), ("20x9", 0, 20 / 9))
TOP, BOTTOM = 45 / 448, 367 / 448  # where the game's bars end and begin
WINDOW, SHOT = "2400x1080", "1600x1120"


def dark_rows(path, aspect):
    """share of near-black pixels in every row of the game's picture, which stands in the middle of the capture"""
    from PIL import Image
    img = Image.open(path).convert("L")
    w, h = img.size
    if abs(aspect - 4 / 3) > 0.01:  # (a 4:3 picture fills the capture, which has the frame's own proportions)
        ph = min(h, round(w / aspect))
        img = img.crop((0, (h - ph) // 2, w, (h - ph) // 2 + ph))
    dark = img.point(lambda v: 255 if v <= 8 else 0).resize((1, img.size[1]), Image.BOX)
    return [v / 255 for v in dark.tobytes()]


def bars(path, aspect):
    """share of black rows in the top bar, between the bars and in the bottom bar (a row is black when 80 % of it is: a subtitle may stand there)"""
    dark = dark_rows(path, aspect)
    n = len(dark)

    def part(a, b):
        some = dark[int(a * n) + 2:int(b * n) - 2]
        return sum(v > 0.8 for v in some) / len(some)

    return part(0, TOP), part(TOP, BOTTOM), part(BOTTOM, 1)


def main():
    ap = cliargs.parser(__doc__)
    gamectl.add_hidden_args(ap, 47970, save="outside")
    cliargs.add(ap, ("--shots", "keep the pictures here"), ("--scenes", {"action": "store_true"}), ("--vu1", {"action": "store_true"}))
    a = ap.parse_args()
    env = {"PS2X_GS": "hw", "PS2X_HIDDEN_WINDOW": WINDOW, "PS2X_CAPTURE_SIZE": SHOT}
    if a.vu1:
        env.update({"SA_NATIVE_WORLD": "0", "SA_NATIVE_VEHICLES": "0", "SA_NATIVE_PEDS": "0"})
    check = gamectl.Checks("  ")
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, unset=("SA_CUTSCENE_BARS",), keep=a.keep, prefix="cutscene_bars_", save=a.save) as g:
        work = os.path.abspath(a.shots) if a.shots else g.work
        os.makedirs(work, exist_ok=True)

        def look(name, aspect):
            path = os.path.join(work, name + ".png")
            g.send("screenshot " + path, 120)
            return bars(path, aspect)

        text = lambda v: "top %.2f, middle %.2f, bottom %.2f black" % v  # noqa: E731
        g.boot()
        check(g.send("setting display.cutscene_bars").split()[:2] == ["ok", "0"], "the setting is off by default")
        g.run("trainer god 1", "trainer time 12 0 freeze", "trainer weather 1", PLACES[0])
        time.sleep(15)
        for name, code, aspect in SHAPES:
            g.run("setting display.aspect %d" % code, "setting display.cutscene_bars 0", "native 02A3 0")
            time.sleep(2)
            v = look(name + "_play", aspect)
            check(max(v) < 0.05, "%s, no scene: %s" % (name, text(v)))
            g.send("native 02A3 1")
            time.sleep(1)
            v = look(name + "_off", aspect)
            check(max(v) < 0.05 and g.camera_bars(), "%s, bars off, the camera's flag set: %s" % (name, text(v)))
            g.send("setting display.cutscene_bars 1")
            time.sleep(1)
            v = look(name + "_on", aspect)
            check(min(v[0], v[2]) > 0.95 and v[1] < 0.05 and g.camera_bars(), "%s, bars on: %s" % (name, text(v)))
            g.run("setting display.cutscene_bars 0", "native 016A 0 0")
            time.sleep(1.5)
            v = look(name + "_fade", aspect)
            check(min(v) > 0.95, "%s, bars off, faded out: %s" % (name, text(v)))
            g.send("native 016A 500 1")
            time.sleep(2)
            v = look(name + "_back", aspect)
            check(max(v) < 0.05, "%s, bars off, faded in again: %s" % (name, text(v)))
            g.send("native 02A3 0")
        if a.scenes:
            g.send("setting display.aspect 169")
            g.send("trainer tp 2488 -1666 14")
            time.sleep(6)
            g.send("trainer tp 2495.3 -1687.5 13.5")
            time.sleep(5)
            g.send("native 0173 1 180.0f")
            time.sleep(0.4)
            g.send("key W down")
            began = gamectl.until(g.camera_bars, 20)
            g.send("key W up")
            check(began, "the first mission's scene begins")
            seen = []
            for i in range(24):
                on = i % 2
                g.send("setting display.cutscene_bars %d" % on)
                time.sleep(1.5)
                if not g.camera_bars():
                    break
                v = look("scene_%02d_%s" % (i, "on" if on else "off"), 16 / 9)
                if v[1] < 0.5:  # (not in a fade)
                    seen.append((on, min(v[0], v[2]), max(v[0], v[2])))
            check(any(on for on, _, _ in seen) and all(low > 0.95 for on, low, _ in seen if on), "in the scene, bars on: %r" % [s[1:] for s in seen if s[0]])
            check(any(not on for on, _, _ in seen) and all(low < 0.95 for on, low, _ in seen if not on), "in the scene, bars off: %r" % [s[1:] for s in seen if not s[0]])
            check(g.in_cutscene() is True or not g.camera_bars(), "in_cutscene() sees a scene without its bars")
    print("cutscene_bars_check: %s" % ("ok" if not check.fails else "%d FAILED" % len(check.fails)))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
