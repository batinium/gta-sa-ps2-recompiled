#!/usr/bin/env python3
"""Hidden-run check of the HUD's own texts: each stays whole and stands where it belongs in every shape of the picture.

    python3 tools/hudtext_check.py --exe build/sa --iso ISO --data EMPTY_DIR [--shapes 4x3,16x9,21x9] [--set KEY=VALUE ...] [--touch]
                                   [--old] [--shots DIR]

Shows the garages' messages (Pay 'n' Spray), the big messages of style 1 to 7, a subtitle and the names of the area and the vehicle, and
reads from the HUD classifier's log (`hud log N`) every letter's place in the 640x448 frame and its anchor. For each text:
  - all letters have one anchor (torn otherwise: "RESPRAY IS COMPLEMENTA          RY"),
  - a centred text's middle is where the PS2 has it, about the picture's middle; a name ends as far from the right edge as the money does (not with --touch: there it keeps
    clear of the buttons, `hud names`),
  - no letter leaves the picture.
--set: settings for the run (display.hud=0, game.language=2 ...). --old: `hud texts 0`, the behaviour before: must fail. --shots: a
picture of each, for the eye. Exit code 1 when a text is wrong or was not drawn.
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from school_check import TIMER_MS  # noqa: E402

BIG, HELP = 0x7C2890, 0x7C2F90  # the big messages of style 1 to 7, 128 bytes each; the help text
SCRATCH = 0x7C3190  # a help text's staging buffer: the names' string
GARAGE = {"start": 0x66BF6C, "end": 0x66BF70, "key": 0x66BF78, "n1": 0x66BF80, "n2": 0x66BF84}  # kGarageMessage: CGarages' message
# the area name's variables: the one asked for, the last one, the one shown; its state (1: shown), its clock
AREA = ((0x66BC00, 0x66BC04, 0x66BC08), 0x66BC14, 0x66BC0C)
SHAPES = {"4x3": (1280, 960), "16x10": (1280, 800), "16x9": (1280, 720), "20x9": (1600, 720), "21x9": (1680, 720)}
GLYPH = re.compile(r"\[sa-hud\] prog=cb88 .*bbox=\((-?\d+),(-?\d+)\)-\((-?\d+),(-?\d+)\) .*anchor=([0-9a-f]+)")
MONEY_END = 615.0


def le(value):
    return (value & 0xFFFFFFFF).to_bytes(4, "little").hex()


class Texts:
    def __init__(self, game):
        self.g = game

    def now(self):
        return int.from_bytes(bytes.fromhex(self.g.send("peek 0x%x 4" % TIMER_MS).split()[1]), "little")

    def clear(self):
        """The big messages (busted / wasted stays until the game itself takes it away) and the help box go; waits until no text is left."""
        self.g.send("poke 0x%x 00" % HELP)
        end = time.time() + 6.0
        while time.time() < end:
            for style in range(7):
                self.g.send("poke 0x%x 00" % (BIG + 0x80 * style))
            if not self.letters():
                return
            time.sleep(0.2)

    def garage(self, key, number=-1):
        t = self.now()
        for name, data in (("end", le(t + 1500)), ("start", le(t)), ("n1", le(number)), ("n2", le(-1)), ("key", key.encode().ljust(8, b"\0").hex())):
            self.g.send("poke 0x%x %s" % (GARAGE[name], data))

    def big(self, style, key):
        self.g.send("native 00BA %s 2500 %d" % (key, style))

    def subtitle(self, key="GA_2"):
        self.g.send("native 00BC %s 2500 1" % key)

    def area(self, text):
        ptrs, state, clock = AREA
        self.g.send("poke 0x%x %s" % (SCRATCH, (text.encode() + b"\0").hex()))
        for p in ptrs:
            self.g.send("poke 0x%x %s" % (p, le(SCRATCH)))
        self.g.send("poke 0x%x %s" % (clock, le(0)))
        self.g.send("poke 0x%x %s" % (state, le(1)))

    def letters(self):
        """The letters drawn in half a second: a set of (x0, y0, x1, y1, anchor)."""
        mark = os.path.getsize(self.g.log_path)
        self.g.send("hud log 4000")
        time.sleep(0.4)
        self.g.send("hud log 0")
        with open(self.g.log_path, errors="replace") as f:
            f.seek(mark)
            found = {tuple(int(v) for v in m.groups()[:4]) + (int(m[5], 16),) for m in map(GLYPH.search, f) if m}
        return {l for l in found if not (l[0] >= 480 and l[3] <= 120 and l[3] - l[1] <= 26)}  # not the clock, the money, the stars


def drawn_x(x, anchor, squeeze):
    kind = anchor & 0x0F
    pivot = 640.0 if kind == 3 else 0.0 if kind == 2 else 320.0
    return pivot + (x - pivot) * squeeze


def main():
    ap = gamectl.hidden_parser(__doc__, 47930, save="outside")
    ap.add_argument("--shapes", default="4x3,16x9,21x9")
    ap.add_argument("--set", nargs="*", default=[])
    ap.add_argument("--touch", action="store_true")
    ap.add_argument("--old", action="store_true")
    ap.add_argument("--shots")
    ap.add_argument("--cap", type=int, help="frame cap (0: unlimited)")
    a = ap.parse_args()
    check = gamectl.Checks()
    env = {"PS2X_HIDDEN_WINDOW": "1280x720"}
    # the HUD at the edges is named: an sa.ini without defaults.version counts as an old one, whose HUD is 4:3
    settings = {"display.hud": "2", **dict(s.split("=", 1) for s in a.set)}
    lines = ["%s=%s" % (k, v) for k, v in settings.items()]
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, prefix="hudtext_", save=a.save, ini_lines=lines) as g:
        g.boot()
        g.run("setting display.aspect 0", "trainer weather 1", "trainer time 12 0 freeze")
        for k, v in settings.items():
            print("  %s: %s" % (k, g.send("setting %s %s" % (k, v))))
        if a.cap is not None:
            print("  cap: " + g.send("setting display.frame_cap %d" % a.cap))
        if a.touch:
            g.send("touch on")
        if a.old:
            g.send("hud texts 0")
        t = Texts(g)
        keep43 = settings["display.hud"] != "2"
        cases = [("Pay 'n' Spray GA_2", lambda: t.garage("GA_2", 100), None), ("Pay 'n' Spray GA_XX", lambda: t.garage("GA_XX"), None)]
        cases += [("big message, style %d" % s, (lambda s=s: t.big(s, {2: "GA_XX", 3: "DEAD"}.get(s, "GA_2"))), "mission" if s == 2 else None) for s in range(1, 8)]
        cases += [("busted", lambda: t.big(3, "BUSTED"), None), ("mission passed", lambda: t.big(1, "M_PASSD"), None)]
        cases += [("subtitle", t.subtitle, None), ("area name", lambda: t.area("Ganton"), "area"),
                  ("long area name", lambda: t.area("Easter Bay Chemicals"), "area"), ("vehicle name", lambda: g.send("trainer veh 411 drive"), "vehicle")]
        for shape in a.shapes.split(","):
            w, h = SHAPES[shape]
            g.send("touch viewport %d %d" % (w, h))
            time.sleep(1.5)
            squeeze = min(1.0, (4.0 / 3.0) / (w / h)) if settings["display.hud"] != "1" else 1.0
            for title, show, name in cases:
                t.clear()
                show()
                time.sleep(1.2 if "message" in title or "passed" in title or title == "busted" else 0.4)
                got = t.letters()
                if a.shots:
                    os.makedirs(a.shots, exist_ok=True)
                    g.send("screenshot " + os.path.join(a.shots, "%s_%s.png" % (shape, re.sub(r"\W+", "_", title))))
                where = "%s %s" % (shape, title)
                if title == "vehicle name":
                    got = {l for l in got if l[1] > 330}  # not the radio station
                if not check(bool(got), "%s: drawn" % where):
                    continue
                anchors = sorted({l[4] for l in got})
                check(len(anchors) == 1, "%s: whole (anchors %s)" % (where, " ".join("%02x" % x for x in anchors)))
                left = min(drawn_x(l[0], l[4], squeeze) for l in got)
                right = max(drawn_x(l[2], l[4], squeeze) for l in got)
                if name:  # the cell of the last letter is wider than the letter: the line's own end (4 units to spare in the placed box)
                    placed = g.send("hud names")
                    m = re.search(name + r"=([-\d.,]+):", placed)
                    if m:
                        right = float(m[1].split(",")[2]) - 4.0 * squeeze
                    else:  # --old: nothing is placed; the names end at x 608, the mission's title at 620
                        right = drawn_x(620.0 if name == "mission" else 608.0, max(l[4] for l in got), squeeze)
                if name and a.touch:
                    print("       " + placed)
                    check("blocked" not in placed, "%s: clear of the buttons" % where)
                elif name:
                    edge = 640.0 - (640.0 - MONEY_END) * squeeze if not keep43 else 320.0 + (MONEY_END - 320.0) * squeeze
                    check(abs(right - edge) <= 12.0 * squeeze, "%s: ends at %.1f of 640, the money at %.1f" % (where, right, edge))
                else:
                    middle = 320.0 + (60.0 * squeeze if title == "subtitle" else 0.0)  # subtitles: about x 380, beside the minimap
                    check(abs(0.5 * (left + right) - middle) <= 20.0, "%s: middle at %.1f, %.1f to %.1f" % (where, 0.5 * (left + right), left, right))
                check(left >= 0.0 and right <= 640.0, "%s: on the screen" % where)
    print("%d wrong" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
