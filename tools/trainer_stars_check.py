#!/usr/bin/env python3
"""Hidden check of the trainer's wanted level above the story's maximum (src/game/sa_trainer_player.inc, docs/TRAINER.md, public issue 72): a
script sets the maximum to four stars, as early in the story; the trainer still reaches five and six; a quick save made meanwhile holds
the story's maximum, and so does the game once the stars are gone, after a load and when a script sets another one. The same for
"Never wanted": no star while it is on; the story's maximum in the save, after a load, after a script's own and when it is switched off.

    python3 tools/trainer_stars_check.py --exe build/sa --iso ISO --data DATA
"""
import os
import re
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

MAXIMUM = 0x00666718  # CWanted: stars, chaos
CHAOS = {0: 0, 4: 0x708, 5: 0xDAC, 6: 0x1AF4}


class Game:
    """the maximum, the stars and quick saves of a running hidden game"""
    def __init__(self, g):
        self.g, self.folder = g, os.path.join(g.data, "mc0", "quicksaves")

    def maximum(self):
        return struct.unpack("<2I", bytes.fromhex(self.g.send("peek 0x%x 8" % MAXIMUM).split()[1]))

    def stars(self):
        return int(re.search(r"\bwanted=(\d+)", self.g.send("trainer status"))[1])

    def is_story(self, n, seconds=5):
        return gamectl.until(lambda: self.maximum() == (n, CHAOS[n]), seconds)

    def saves(self):
        return sorted((os.path.join(self.folder, f) for f in os.listdir(self.folder) if f.endswith(".sav")), key=os.path.getmtime) if os.path.isdir(self.folder) else []

    def quick_save(self):  # asked again while the game says that it cannot save just now
        old = [(f, os.path.getmtime(f)) for f in self.saves()]
        for _ in range(20):
            self.g.send("quicksave save")
            if gamectl.until(lambda: [(f, os.path.getmtime(f)) for f in self.saves()] != old, 3):
                time.sleep(1)
                return True
        return False

    def quick_load(self):
        self.g.send("quicksave load")
        time.sleep(1)
        return gamectl.until(lambda: "last=[loaded]" in self.g.send("quicksave"), 60)

    def script_max(self, n):
        self.g.send("native 01F0 %d" % n)
        return self.is_story(n)

    def saved(self, n):  # the newest save holds the maximum of n stars
        data = open(self.saves()[-1], "rb").read()
        return [k for k in (0, 4, 5, 6) if struct.pack("<2I", k, CHAOS[k]) in data and k] == [n]


def stars_checks(g, check):
    on = Game(g)
    g.send("trainer god 1")
    check(on.script_max(4), "a script sets the maximum to 4 stars")
    for n in (6, 5):
        r = g.send("trainer wanted %d" % n)
        time.sleep(2)
        check(r == "ok wanted=%d" % n and on.stars() == n, "%d stars asked for, %d there after 2 s (%s)" % (n, on.stars(), r))
    check(on.quick_save(), "a quick save with 5 stars (%s)" % g.send("quicksave")[:160])
    files = on.saves()
    data = open(files[-1], "rb").read() if files else b""
    check(struct.pack("<2I", 4, CHAOS[4]) in data and struct.pack("<2I", 5, CHAOS[5]) not in data, "the save holds the story's maximum of 4")
    time.sleep(1)
    check(on.stars() == 5 and on.maximum()[0] == 5, "the stars go on after it (%d, maximum %d)" % (on.stars(), on.maximum()[0]))
    check(on.quick_load() and on.is_story(4), "loaded: the maximum is 4 (%d)" % on.maximum()[0])
    time.sleep(3)
    g.send("trainer wanted 6")
    check(on.maximum()[0] == 6, "raised for 6 stars")
    g.send("trainer wanted 0")
    check(on.is_story(4), "the stars taken away: the maximum is 4 again (%d)" % on.maximum()[0])
    g.send("trainer wanted 6")
    check(on.script_max(5), "a script sets a maximum of its own meanwhile")
    g.send("trainer wanted 0")
    time.sleep(1)
    check(on.maximum()[0] == 5, "and that one stays (%d)" % on.maximum()[0])
    on.script_max(6)
    check(on.quick_save(), "a quick save late in the story, maximum 6 (%s)" % g.send("quicksave")[:230])
    on.script_max(4)
    g.send("trainer wanted 6")
    check(on.quick_load(), "loaded while the maximum was raised to 6")
    time.sleep(3)
    check(on.maximum()[0] == 6, "the save's own maximum of 6 stays (%d)" % on.maximum()[0])


def never_checks(g, check):
    on = Game(g)
    check(on.script_max(4), "a script sets the maximum to 4 stars")
    g.send("trainer neverwanted 1")
    check(on.is_story(0), "never wanted on: the maximum is 0")
    g.send("native 010D 0 3")
    time.sleep(1.5)
    check(on.stars() == 0, "a script asks for 3 stars: none (%d)" % on.stars())
    check(on.quick_save() and on.saved(4), "the save made meanwhile holds the story's 4")
    time.sleep(1)
    check(on.maximum()[0] == 0, "still 0 in the game after it")
    g.send("native 01F0 5")
    check(on.is_story(0), "a script raises the story's maximum to 5: still 0 in the game")
    check(on.quick_save() and on.saved(5), "the save after that holds 5")
    check(on.quick_load() and on.is_story(0), "loaded with it on: 0 in the game")
    g.send("trainer neverwanted 0")
    check(on.is_story(5), "switched off: 5, as in the save (%d)" % on.maximum()[0])
    g.send("trainer neverwanted 1")
    on.is_story(0)
    check(g.send("trainer wanted 6") == "ok wanted=6", "6 stars asked for with it on: 6")
    g.send("trainer wanted 0")
    check(on.is_story(5), "and 5 is the story's maximum again (%d)" % on.maximum()[0])
    # a save of a build up to 0.1.2, made with it on
    g.send("native 01F0 0")
    on.is_story(0)
    check(on.quick_save(), "a save with a maximum of 0 in it")
    on.script_max(4)
    check(on.quick_load(), "loaded")
    time.sleep(2)
    print("     the maximum is %d; %s" % (on.maximum()[0], g.send("trainer player")[:200]))
    g.send("trainer neverwanted 1")
    time.sleep(1)
    g.send("trainer neverwanted 0")
    check(on.is_story(6), "never wanted on and off again gives the police back (%d)" % on.maximum()[0])


def main():
    check = gamectl.Checks("  ")
    with gamectl.HiddenGame.from_cli(__doc__, 47951, "trainer_stars_", save="outside", unset=("SA_TRAINER_STARS", "SA_TRAINER_PLAYER")) as g:
        g.boot(600.0)
        stars_checks(g, check)
        never_checks(g, check)
    sys.exit(1 if check.fails else 0)


if __name__ == "__main__":
    main()
