#!/usr/bin/env python3
"""Hidden check that the script's own screens keep to the PS2's screen in a wide picture (public issue 73, src/game/sa_hudscript.cpp,
SA_HUD_FRAME): the arcade games "They Crawled from Uranus" (3), "Duality" (4), "Go Go Space Monkey" (5) and "Let's Get Ready to Bumble" (6) and
the betting screen (7) are started from a test save, and beside the 4:3 frame the picture has to be black at 16:9 and at 21:9. With `hud frame 0`
the two scrolling games must fail the same test, or the check proves nothing.

    python3 tools/arcade_frame_check.py --exe build/sa --iso SA.iso --data DIR [--shots FOLDER] [--missions 3,4,5,6,7]
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from game_rotate_check import load_png  # noqa: E402
from mission_start_check import end_mission, scripts, start_mission  # noqa: E402

SHAPES = (("16x9", 169, 16 / 9), ("21x9", 219, 21 / 9))
FRAME_COUNTER = 0x66BA38  # sa_addr.h kFrameCounter
SHOTS = 5
STICKS_OUT = (4, 6)  # their backgrounds scroll past the screen's edge


def beside(path, aspect):
    """the share of pixels beside the 4:3 frame that are not black (left, right)"""
    img = load_png(path)
    h, w = img.shape[:2]
    pic_w, pic_h = (w, w / aspect) if w / h < aspect else (h * aspect, h)
    x0, y0, frame = (w - pic_w) / 2, (h - pic_h) / 2, pic_h * 4 / 3
    out = []
    for a, b in ((x0, w / 2 - frame / 2 - 3), (w / 2 + frame / 2 + 3, x0 + pic_w)):
        side = img[int(y0) + 4:int(y0 + pic_h) - 4, int(a) + 2:int(b) - 2]
        out.append(float((side.max(axis=2) > 12).mean()))
    return out


def leave_machine(g):
    """out of the machine as a player leaves it (Triangle), else as end_mission does"""
    for _ in range(6):
        g.send("padhold 1000")
        time.sleep(0.4)
        g.send("padhold 0")
        time.sleep(1.2)
        if not any(v[3] for v in scripts(g).values()):
            return True
    return end_mission(g, 60)


def main():
    p = gamectl.hidden_parser(__doc__.split("\n")[0], 47980, save="outside")
    p.add_argument("--shots")
    p.add_argument("--missions", default="3,4,5,6,7")
    a = p.parse_args()
    check = gamectl.Checks("  ")
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="arcade_", save=a.save) as g:
        folder = os.path.abspath(a.shots or g.work)
        os.makedirs(folder, exist_ok=True)
        g.boot()
        g.send("trainer god 1")
        for number in (int(n) for n in a.missions.split(",")):
            if not start_mission(g, number):
                check(False, "mission %d started" % number)
                continue
            time.sleep(9)
            for _ in range(2):  # past the title
                g.send("press Shift 150")
                time.sleep(3)
            check(any(v[3] for v in scripts(g).values()), "mission %d runs" % number)
            for kept in (1, 0) if number in STICKS_OUT else (1,):
                g.send("hud frame %d" % kept)
                for name, code, aspect in SHAPES:
                    g.send("setting display.aspect %d" % code)
                    time.sleep(1.5)
                    left = right = 0.0
                    for shot in range(SHOTS if kept else 1):  # the sides must not come and go
                        path = os.path.join(folder, "arcade_%d_%s_%s_%d.png" % (number, name, "on" if kept else "off", shot))
                        g.send("screenshot " + path)
                        gamectl.until(lambda path=path: os.path.exists(path), 10)
                        time.sleep(0.3)
                        sides = beside(path, aspect)
                        left, right = max(left, sides[0]), max(right, sides[1])
                    if kept:
                        check(left < 0.002 and right < 0.002, "%d at %s: black beside the frame (lit left %.1f %%, right %.1f %%)" % (number, name, left * 100, right * 100))
                    else:
                        check(left > 0.02 or right > 0.02, "%d at %s, `hud frame 0`: the test sees it (left %.1f %%, right %.1f %%)" % (number, name, left * 100, right * 100))
            g.send("hud frame 1")
            before = g.send("peek 0x%X 4" % FRAME_COUNTER)
            time.sleep(1.5)
            check(g.send("peek 0x%X 4" % FRAME_COUNTER) != before, "%d: the game still runs" % number)
            check(leave_machine(g), "%d: the machine is left" % number)
            time.sleep(3)
    print("FAILED %d" % len(check.fails) if check.fails else "all ok")
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
