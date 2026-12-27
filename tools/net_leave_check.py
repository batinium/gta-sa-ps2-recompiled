#!/usr/bin/env python3
"""Do the people and cars our own code makes go away cleanly? Two real hidden games (docs/MULTIPLAYER.md) and, before that, the trainer.

    python3 tools/net_leave_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--tries 20] [--only NAME,NAME] [--old]

models: what the trainer asked for is let go again, and nobody is made of a model that is not in memory.
copy: the guest sits in a car of the host's street when the session ends. seat: the driver gets out in the moment the guest is put into the car.
leave: the session ends while the guest rides, gets in, gets out, drives, sails, dies, and the host pauses, dies or is somewhere else.
change: other clothes and another car, again and again.
After every try both games run and the player still stands or sits there; at the end the number of held models and the memory are back.
--old: the repairs switched off (SA_SCRIPT_MODEL_CHECK, SA_TRAINER_MODEL_FREE, SA_NET_KEEP_USED, SA_NET_SEAT_FIRST), to see the faults.
"""
import os
import random
import re
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from dress_check import STREAM_INFO  # noqa: E402
from mission_start_check import guest_bytes  # noqa: E402
from net_echo_check import VEHICLE_POOL, VEHICLE_SIZE  # noqa: E402
from net_hard_check import Pair, closeMenu, connect, stopped  # noqa: E402
from net_live_check import SPOT  # noqa: E402
from net_look_check import SHIRTS  # noqa: E402
from net_play_check import field, together, waitFor  # noqa: E402

SWITCHES = ("SA_SCRIPT_MODEL_CHECK", "SA_TRAINER_MODEL_FREE", "SA_NET_KEEP_USED", "SA_NET_SEAT_FIRST")
PEOPLE = (102, 105, 108, 114, 120, 163, 217, 264)
MODELS, GAMES, SCRIPTS = 20000, 0x08, 0x10  # flags: the game wants it (also the people and cars of the district), a script wants it


def held_models(g, by):
    """the models nobody may throw out: number -> flags"""
    out, step = {}, 256
    for first in range(0, MODELS, step):
        data = guest_bytes(g, STREAM_INFO + 12 * first, 12 * step)
        out.update((first + k, data[12 * k + 6]) for k in range(step) if data[12 * k + 6] & by)
    return out


def loaded(g, model):
    return guest_bytes(g, STREAM_INFO + 12 * model + 6, 1)[0] & 7 == 1


def handle(g, address):
    first, flags = struct.unpack("<2I", guest_bytes(g, struct.unpack("<I", guest_bytes(g, VEHICLE_POOL, 4))[0], 8))
    slot = (address - first) // VEHICLE_SIZE
    return slot << 8 | guest_bytes(g, flags + slot, 1)[0]


def models(p, tries):
    g = p.guest
    before = held_models(g, GAMES | SCRIPTS)
    for m in PEOPLE:
        p.say(g.send("trainer ped %d" % m).startswith("ok"), "person %d is made" % m)
    for w in (25, 30, 34, 38):
        g.send("trainer weapon %d 50" % w)
    time.sleep(2)
    new = sorted(set(held_models(g, GAMES | SCRIPTS)) - set(before))
    p.say(not [m for m in new if m in PEOPLE or 321 <= m <= 372], "nothing of it is held for good: %s" % (new or "none"))
    x, y, z = p.at(g)
    for what, call, among in (("a car", "00A5 %d", (539, 572, 588, 486, 512)), ("a person", "009A 4 %d", (260, 259, 258, 257, 256))):
        far = next(m for m in among if not loaded(g, m))
        answer = g.send("native %s %ff %ff %ff $" % (call % far, x + 6, y, z + 1))
        p.say("not in memory" in answer, "%s of model %d, which is not loaded, is not made: %s" % (what, far, answer.strip()[:90]))
        time.sleep(3)
        if not p.whole("after %s" % what):
            return


def copy(p, tries):
    """in a copy of a car, by the game's own command and by the button"""
    trace = os.path.join(os.path.dirname(p.guest.log_path), "trace_copy.txt")
    for k in range(tries):
        p.home()
        p.apart(9.0)
        p.host.send("trainer drivein 0")
        p.host.send("trainer veh %d" % random.choice((400, 560, 411, 522)))
        p.host.send("trainer drivein 1")
        waitFor(lambda: int(field(p.guest, "copycars") or 0) > 0, 8)
        time.sleep(1.5)
        p.guest.send("net trace %s" % trace)
        time.sleep(0.3)
        near = re.search(r" car=(\d+),([-\d.]+),([-\d.]+)", p.guest.send("net"))
        p.guest.send("net trace")
        if not near:
            p.say(False, "try %d: no copy of a car near" % (k + 1))
            continue
        p.guest.send("native 036A 1 %d" % handle(p.guest, int(near.group(1))))
        time.sleep(random.choice((0.0, 0.1, 1.0)))
        (p.host if k % 2 else p.guest).send("net leave")
        waitFor(lambda: p.guest.send("net").startswith("ok off"), 12)
        time.sleep(2.5)
        if not p.whole("try %d: the session ends in the copy" % (k + 1)):
            return
        connect(p)


def seat(p, tries):
    """the driver is gone in the frame the guest is put in"""
    for k in range(tries):
        p.home()
        p.drive(560)
        x, y, z = p.at(p.host)
        p.guest.send("trainer tp %f %f %f" % (x + 2.5, y, z + 0.3))
        time.sleep(1.2)
        p.host.send("native 0362 1 %ff %ff %ff" % (x + 8, y, z))
        time.sleep(0.004 * (k * 7 % 40))
        p.guest.send("net ride")
        time.sleep(2)
        if not p.whole("try %d: the driver gets out as the guest gets in" % (k + 1)):
            return


def leave(p, tries):
    ways = ("ride", "getting in", "getting out", "drive", "boat", "dying")
    others = ("nothing", "pause", "dies", "jumps")
    for k in range(tries):
        way, other = ways[k % len(ways)], others[(k // len(ways) + k) % len(others)]
        p.home()
        if way == "boat":
            for i, g in enumerate(p.games):
                g.send("trainer tp %f -1960 1" % (720 + 6 * i))
            p.drive(446)
            x, y, z = p.at(p.host)
            p.guest.send("trainer tp %f %f %f" % (x, y, z + 1.2))
            time.sleep(1.5)
        elif way == "drive":
            p.guest.send("trainer veh 411 drive")
            time.sleep(2)
        else:
            p.drive(560)
            p.board() if way != "getting in" else p.beside()
            if way != "ride":
                p.guest.send("press F 150")
                time.sleep(random.uniform(0.05, 1.0))
        if way == "dying":
            p.guest.run("trainer god 0", "native 0223 1 0")
            time.sleep(random.uniform(0.0, 1.5))
        if other == "pause":
            p.host.send("press Escape 100")
        elif other == "dies":
            p.host.run("trainer god 0", "native 0223 1 0")
        elif other == "jumps":
            p.host.send("trainer tp 2490 -1668 13.4")
        state = "%s, %s hp" % (p.how(p.guest), p.status(p.guest, "hp"))  # what it was in the moment of leaving
        (p.host if k % 3 == 1 else p.guest).send("net leave")
        time.sleep(2.5)
        if other == "pause":
            closeMenu(p.host)
        if way == "dying" or other == "dies":
            waitFor(lambda: all("cond=1" in g.send("native 0256 0") for g in p.games), 40)
        for g in p.games:
            g.send("trainer god 1")
        if not p.whole("try %d: %s (%s), the host %s" % (k + 1, way, state, other)):
            return
        connect(p)


def change(p, tries):
    """other clothes and another car, again and again"""
    for k in range(tries):
        p.home()
        for i, g in enumerate(p.games):
            g.run("trainer wardrobe wear 0 " + SHIRTS[(k + i) % len(SHIRTS)], "native 062A 21 %.1ff" % (k * 37 % 1000), "trainer wardrobe rebuild")
        p.drive((560, 411, 446, 522, 400, 487)[k % 6])
        time.sleep(1.5)
        if not p.whole("try %d: other clothes, another car" % (k + 1)):
            return


class Two(Pair):
    def at(self, g):
        m = re.search(r"pos=([-\d.]+),([-\d.]+),([-\d.]+)", g.send("trainer status"))
        return tuple(float(v) for v in m.groups()) if m else (0.0, 0.0, 0.0)

    def home(self):
        for k, g in enumerate(self.games):
            waitFor(lambda: self.how(g), 40)
            if self.how(g) != "foot":
                g.send("native 0362 1 %ff %ff %ff" % (SPOT[0] + 4 * k, SPOT[1], SPOT[2]))
            g.send("trainer tp %f %f %f" % (SPOT[0] + 4 * k, SPOT[1], SPOT[2]))
        for g in self.games:
            g.send("native 0395 %ff %ff %ff 60f 1" % SPOT)  # the cars of the last try
        waitFor(lambda: self.sees(self.host, self.seat) == self.sees(self.guest, 0) == "foot", 20)

    def apart(self, metres):
        self.guest.send("trainer tp %f %f %f" % (SPOT[0] + metres, SPOT[1], SPOT[2]))
        time.sleep(1)

    def beside(self):
        x, y, z = self.at(self.host)
        self.guest.send("trainer tp %f %f %f" % (x + 2.5, y + 1.0, z + 0.3))
        time.sleep(1.2)

    def whole(self, what):
        """both games run and both players can still move"""
        runs = [not stopped(g) and "cond=1" in g.send("native 0256 0") for g in self.games]  # IS_PLAYER_PLAYING: neither dead nor taken out of the world
        there = [r and self.at(g) != (0.0, 0.0, 0.0) and self.how(g) != "" for r, g in zip(runs, self.games)]
        return self.say(all(there), "%s%s" % (what, "" if all(there) else " (runs %s, player there %s)" % (runs, there)))


CASES = (("models", models), ("copy", copy), ("seat", seat), ("leave", leave), ("change", change))


def main():
    ap = gamectl.hidden_parser(__doc__, 47980, keep=True, save="outside")
    ap.add_argument("--only", help="the cases to run: " + ", ".join(n for n, _ in CASES))
    ap.add_argument("--tries", type=int, default=20)
    ap.add_argument("--old", action="store_true")
    ap.add_argument("--address", default="127.0.0.1:47985", help="where the host listens")
    a = ap.parse_args()
    only = [n.strip() for n in a.only.split(",")] if a.only else [n for n, _ in CASES]
    check = gamectl.Checks()
    env = {n: "0" for n in SWITCHES} if a.old else None
    games = [gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + i, keep=a.keep, prefix="net_leave_%d_" % i, save=a.save, env=env) for i in range(2)]
    p = Two(games, check, a.address)
    random.seed(4711)
    try:
        together(*[g.boot for g in games])
        for g in games:
            g.run("trainer god 1", "trainer neverwanted 1", "trainer weather 1")
        p.case = "start"
        connect(p)
        p.home()
        for name, case in CASES:
            if name not in only:
                continue
            p.case = name
            before = [(set(held_models(g, SCRIPTS)), gamectl.rss_mb(g.proc.pid)) for g in games]
            case(p, a.tries)
            if any(stopped(g) for g in games):
                break
            p.home()
            time.sleep(25)  # looks and models nobody wants any more go after 20 s
            for g, (models_, mb), who in zip(games, before, ("host", "guest")):
                now = set(held_models(g, SCRIPTS))
                room = re.search(r" room=(\d+)", g.send("net clothes"))
                p.say(now <= models_, "%s: scripts hold %d models, %d before; new: %s; process %s to %s MB; heap room %s" % (
                    who, len(now), len(models_), sorted(now - models_)[:12], mb, gamectl.rss_mb(g.proc.pid), room and room.group(1)))
    finally:
        for g in games:
            g.close()
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
