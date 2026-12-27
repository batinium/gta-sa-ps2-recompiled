#!/usr/bin/env python3
"""Multiplayer for a long time: four (two to eight) hidden games that do random things on a bad line (docs/MULTIPLAYER.md).

    python3 tools/net_soak_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--minutes 20] [--players 4] [--seed 1] [--link 40 30 3]

Players walk, drive, fly, ride along, shoot, die, blow up, go into houses, open the pause menu, leave and come back. After every round
they stand still for a moment, and then every game must still run, hold all players and show each of them where they are. The seed
is printed: the same one does the same things. Exits non-zero when something was wrong.
"""
import math
import os
import random
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from mission_start_check import STOP  # noqa: E402
from net_hard_check import Pair, closeMenu  # noqa: E402
from net_live_check import parse_net  # noqa: E402
from net_play_check import field, together, waitFor  # noqa: E402

CODE, ADDRESS = "ABCD2345", "127.0.0.1:7796"
TOWN = ((1440, -1728, 13.6), (2490, -1668, 13.4), (1830, -1840, 13.6), (1120, -1400, 13.5), (2240, -1660, 15.3), (-2000, 290, 34.5), (2030, 1340, 10.8))
VEHICLES = (411, 429, 560, 567, 420, 431, 522, 468, 471, 481, 487, 432, 403, 593, 416)
KEYS = ("W", "W", "W", "A", "D", "S", "Space", "Shift", "Ctrl")


def main():
    ap = gamectl.hidden_parser(__doc__, 47900, keep=True, save="outside")
    ap.add_argument("--minutes", type=float, default=20)
    ap.add_argument("--players", type=int, default=4, choices=range(2, 9), metavar="2..8")
    ap.add_argument("--seed", type=int, default=int(time.time()) % 100000)
    ap.add_argument("--link", nargs=3, default=("40", "30", "3"), metavar=("DELAY", "JITTER", "LOSS"))
    a = ap.parse_args()
    rnd, n = random.Random(a.seed), a.players
    games = [gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + i, keep=a.keep, prefix="soak_%d_" % i, save=a.save, env={"SA_CTRL_LOG": "1", "SA_NET_PLAYERS": str(n)}) for i in range(n)]
    wrong, did = [], {}
    hands = Pair(games[:2], None)  # its questions work for any of the games

    def note(text):
        wrong.append(text)
        print("FAIL " + text, flush=True)

    def join(i):
        games[i].send("net host %s %s" % (ADDRESS, CODE) if i == 0 else "net join %s %s" % (ADDRESS, CODE))
        waitFor(lambda: ("hosting" if i == 0 else "joined") in games[i].send("net"), 15)
        games[i].send("net link %s" % " ".join(a.link))

    def jump(i, to):
        games[i].send("trainer tp %.1f %.1f %.1f 0" % (to[0] + rnd.uniform(-6, 6), to[1] + rnd.uniform(-3, 3), to[2] + 0.5))

    def act(i):
        g, what = games[i], rnd.choice(("keys", "keys", "keys", "drive", "drive", "button", "ride", "ride", "weapon", "boom", "die", "jump", "house", "pause", "away"))
        did[what] = did.get(what, 0) + 1
        if what == "keys":
            keys = [rnd.choice(KEYS) for _ in range(rnd.randint(1, 3))]
            for k in keys:
                g.send("key %s down" % k)
            time.sleep(rnd.uniform(1, 5))
            for k in keys:
                g.send("key %s up" % k)
        elif what == "drive":
            g.send("trainer veh %d drive" % rnd.choice(VEHICLES))
        elif what == "button":
            g.send("press F 200")
        elif what == "ride":
            here = parse_net(games[rnd.randrange(n)].send("net"))
            if here and here["me"] and here["me"][0] == "car" and hands.how(g) == "foot":
                g.send("trainer tp %f %f %f" % (here["me"][1] + 2.5, here["me"][2] + 1, here["me"][3] + 0.3))
                time.sleep(1.5)
                g.send("press F 200")
        elif what == "weapon":
            g.send("trainer weapon %d 300" % rnd.choice((22, 25, 28, 30, 31, 16, 35, 9)))
        elif what == "boom":
            handle = hands.vehicle(g)
            if handle:
                g.send("native 020B %d" % handle)
        elif what == "die":
            g.send("native 0223 1 0")
        elif what == "jump":
            jump(i, rnd.choice(TOWN))
        elif what == "house":
            g.send("trainer tp 2496 -1692 1014.7 3")
            time.sleep(rnd.uniform(1, 6))
            jump(i, TOWN[1])
        elif what == "pause":
            g.send("press Escape 100")
            time.sleep(rnd.uniform(1, 12))
            closeMenu(g)
        elif what == "away" and rnd.random() < 0.5:
            g.send("net leave")
            time.sleep(rnd.uniform(0, 4))
            if i == 0:  # the host: everybody has to come back
                time.sleep(1)
                join(0)
            else:
                join(i)

    def play(i, until):
        while time.time() < until:
            try:
                act(i)
                time.sleep(rnd.uniform(0.2, 2))
            except (OSError, ValueError) as e:
                return note("game %d does not answer: %s" % (i, e))

    def look():
        """everybody stands still: does each game show each player where they are?"""
        for i, g in enumerate(games):
            stop = [line.strip()[:1600] for line in open(g.log_path, errors="replace") if STOP.search(line)]
            if stop:
                note("game %d stopped: %s" % (i, stop[0]))
                for g2 in games:  # the logs and crash reports stay
                    g2.keep = True
                try:  # the window's thread still answers: the game's memory as it was
                    print("     memory: " + [g.send("ramdump %s 100000 %x" % (os.path.join(g.work, "ram.bin"), size)) for size in (0x1F00000, 0x7F00000, 0x9F00000)], flush=True)
                except OSError as e:
                    print("     no memory picture: %s" % e, flush=True)
                return False
        for i, g in enumerate(games):
            if "hosting" not in g.send("net") and "joined" not in g.send("net"):
                join(i)

        def apart():
            said, worst = [g.send("net") for g in games], []
            now = [parse_net(t) for t in said]
            seat = [int((re.search(r" id=(\d+)", t) or [0, -1])[1]) for t in said]  # another one after leaving and coming back
            for i in range(n):
                if not now[i] or not now[i]["me"]:
                    worst.append("player %d is not in the world" % i)
                    continue
                for k in range(n):
                    mine, seen = now[k]["me"] if now[k] else None, now[i]["others"].get(seat[k]) if i != k else None
                    if i == k or not mine:
                        continue
                    if not seen:
                        worst.append("game %d knows nothing of player %d" % (i, k))
                    elif math.dist(mine[1:4], now[i]["me"][1:4]) < 190 and mine[5] < 1 and float(mine[3]) > -50:
                        far = math.dist(mine[1:4], seen[1:4]) if seen[0] != "away" else 999
                        kinds = {"foot": "foot", "car": "car", "ride": "ride"}
                        if far > 2.5 or kinds.get(seen[0]) != mine[0]:
                            worst.append("player %d (%s) is %s, %.0f m off, in game %d" % (k, mine[0], seen[0], far, i))
            return worst
        worst = []

        def fine():
            worst[:] = apart()
            return not worst
        if not waitFor(fine, 45, 1.0):
            note("; ".join(worst)[:600])
            for i, g in enumerate(games):
                print("     game %d: %s | %s" % (i, g.send("trainer area")[:60], g.send("net")[:700]), flush=True)
            time.sleep(60)
            print("     a minute later: %s" % ("; ".join(apart())[:600] or "all right"), flush=True)
        return True

    print("seed %d, %d players, line %s" % (a.seed, n, " ".join(a.link)), flush=True)
    try:
        together(*[g.boot for g in games])
        for g in games:
            g.run("trainer neverwanted 1")
        for i in range(n):
            join(i)
        end, rounds = time.time() + 60 * a.minutes, 0
        while time.time() < end and len(wrong) < 12:
            rounds += 1
            at = rnd.choice(TOWN)
            for i in range(n):
                if rnd.random() < 0.7:
                    jump(i, at)
            time.sleep(6)
            stop = time.time() + 30
            together(*[lambda i=i: play(i, stop) for i in range(n)])
            if not look():
                break
            print("     round %d, %s MB, copies %s, %d wrong" % (rounds, "/".join("%.0f" % (gamectl.footprint_mb(g.proc.pid) or 0) for g in games),
                                                             "/".join(field(g, "copycars") + "+" + field(g, "copypeople") for g in games), len(wrong)) + ", a guest said %s States,messages within a second at the most" % field(games[0], "most") +
                  ", room %s" % "/".join(field(g, "roomcars") + "+" + field(g, "roompeople") for g in games), flush=True)
    finally:
        for g in games:
            g.close()
    print("     did: " + ", ".join("%s %d" % x for x in sorted(did.items())))
    print("%s %d rounds, %d wrong (seed %d)" % ("FAIL" if wrong else "ok  ", rounds, len(wrong), a.seed))
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
