#!/usr/bin/env python3
"""How every player's CJ looks to the others (docs/MULTIPLAYER.md), with two or three real hidden games.

    python3 tools/net_look_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--shots FOLDER] [--three] [--spin 300] [--mod FOLDER] [--free] [--steps again,end]

Each player puts on other clothes, hair, tattoos and another build; the others must get and wear exactly that: standing, after a change, in a car, on
a bike, in water, after a death, under a skin from F5, after a pause of the game that looks on, after leaving and coming back. Then one player's look
changes --spin times as fast as it goes: nothing may fail, memory may not go away, and the longest frame is told. --mod: a mod with player.img/captruck
and groucho (Xmas MegaPack) for the first player only. --free: instead of all that, free roam with a CJ made as "Create your CJ" makes him: seen by the
other player, changed while playing alone, seen after coming back. --steps: only these, after the joining; `--steps both`: looks built over several frames (off by default) against those built
in one, every picture, never part of the whole run. A step that fails does not stop the
others; a game that has ended does. --self-test: no game, every step has to fail when the answers are empty, errors or a bare "ok". Exits non-zero when
a check fails.
"""
import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from net_createcj_check import ON, built, do, info, is_open  # noqa: E402
from net_freeroam_check import CODE, ped  # noqa: E402
from net_hard_check import closeMenu, loadFirst  # noqa: E402
from net_play_check import shotsArguments, together, waitFor  # noqa: E402

ADDRESS = "127.0.0.1:7841"
SPOT = (1520.0, -2593.0, 13.6)  # the airport's runway
# part: piece (`trainer wardrobe items PART`); fat, muscle
FIRST = ({0: "player_torso", 1: "mohawkpink", 2: "bbshortred", 3: "sneakerprored", 4: "4spider", 7: "7mary", 9: "9homeboy", 11: "11grove", 13: "neckgold"}, 0, 1000)
SECOND = ({0: "hawaiired", 1: "afroblond", 2: "shortskhaki", 3: "sandalsock", 15: "glasses03red", 16: "cowboy"}, 1000, 0)
THIRD = ({0: "suit1yellow", 1: "bald", 2: "suit1tryellow", 3: "shoespatz", 14: "watchgno", 16: "bowleryellow"}, 200, 300)
PAUSE_S = 120.0
MOST_MS = 120.0  # (about 100 on a quiet computer) no frame of the others may be longer because somebody comes or changes his clothes
# `createcj wear`: the places in the shops' lists of a body part, fat, muscle
MADE = (("2,3,1,4,-1,1,-1,-1,-1,-1,-1,-1,-1,1,1,-1,2,-1", 300, 800), ("4,1,3,2,1,-1,-1,-1,-1,1,-1,-1,-1,-1,-1,2,1,-1", 1000, 0))
MADE_ALONE = ("5,2,4,1,-1,-1,-1,1,-1,-1,-1,-1,-1,2,-1,1,-1,-1", 0, 1000)
# how a look is built (step `cost`), and `net clothes ...` for each
WAYS = (("the game's colours", "colours off"), ("our colours", "colours on"))
SHIRTS = ("suit1red", "hawaiired", "suit1yellow", "hoodyamerc", "player_torso")


def askLook(g):
    for _ in range(20):
        r = g.send("net clothes")
        if " own=" in r:
            break
        time.sleep(0.3)
    else:
        raise RuntimeError("net clothes: '%s'" % r[:200])
    d = {k: v for k, v in re.findall(r" (\w+)=(\S+)", r)}
    d["models"] = re.findall(r" stand=(\S+)", r)
    return d


def askNet(g):
    for _ in range(20):
        r = g.send("net")
        if " t=" in r:
            return r
        time.sleep(0.3)
    raise RuntimeError("net: '%s'" % r[:200])


def modelOf(g, p):
    """the model number that the person standing for p really has in this game; -1: nobody stands there"""
    person = re.search(r" g%d=(-?\d+)," % p, askNet(g))
    if not person or int(person.group(1)) <= 0:
        return -1
    r = g.send("native 0665 %s $" % person.group(1))  # GET_CHAR_MODEL
    model = re.match(r"ok(?: cond=\d)? (-?\d+)\(", r)
    return int(model.group(1)) if model else -1


def shows(g, p):
    """the number of the look that the person standing for p wears in this game, 0: this player's own CJ or a skin"""
    m = re.search(r" look%d=(\d+),(\d+)" % p, askNet(g))
    return int(m.group(2)) if m and modelOf(g, p) == int(m.group(1)) else 0


def dressCj(g, outfit):
    pieces, fat, muscle = outfit
    say(g, "trainer wardrobe strip")
    for part, name in pieces.items():
        say(g, "trainer wardrobe wear %d %s" % (part, name))
    say(g, "native 062A 21 %.1ff" % fat, "native 062A 23 %.1ff" % muscle, "trainer wardrobe rebuild")


def say(g, *commands):
    """each command must be answered with "ok" """
    for c in commands:
        r = g.send(c)
        if not r.startswith("ok"):
            raise RuntimeError("%s -> '%s'" % (c, r[:200]))


class Ended(Exception):
    pass


class Check:
    def __init__(self, games, shots, check):
        self.games, self.shots, self.check, self.many = games, shots, check, len(games)
        self.host, self.guest = games[:2]
        self.want = "players=%d " % ((1 << self.many) - 1)

    def pictures(self, name):
        time.sleep(1.0)
        if self.shots:
            together(*[lambda g=g, i=i: g.send("screenshot %s" % os.path.join(self.shots, "%s_player%d.png" % (name, i))) for i, g in enumerate(self.games)])

    def oneRight(self, g, p):
        return askLook(g).get("p%d" % p) == askLook(self.games[p])["own"] and shows(g, p) != 0

    def right(self, seconds=20.0):
        """everybody has everybody's newest look, and wears it"""
        return waitFor(lambda: all(self.oneRight(g, p) for i, g in enumerate(self.games) for p in range(self.many) if i != p), seconds)

    def connected(self, seconds=30.0):
        return waitFor(lambda: all(self.want in askNet(g) for g in self.games), seconds)

    def place(self, gap=2.2):
        for i, g in enumerate(self.games):
            say(g, "trainer tp %.1f %.1f %.1f" % (SPOT[0] + (0.0, gap, gap)[i], SPOT[1] + (0.0, -1.3, 1.3)[i], SPOT[2]))
        time.sleep(3.0)
        for i, g in enumerate(self.games):  # each one looks at the first or the second
            say(g, "native 0173 %s %.1ff" % (ped(g), 90.0 if i else -90.0), "native 0373")
        time.sleep(1.5)

    def alive(self):
        for i, g in enumerate(self.games):
            if getattr(g, "proc", None) is not None and g.proc.poll() is not None:
                raise Ended("game %d has ended with code %s" % (i, g.proc.returncode))

    def longestOf(self, watcher, do):
        """does it; the longest frame of this game meanwhile, ms"""
        path = os.path.join(watcher.work, "cost.trace")
        watcher.send("net trace " + path)
        time.sleep(0.5)
        done = do()
        time.sleep(0.7)
        watcher.send("net trace")
        if not done:
            raise RuntimeError("the new look did not come")
        return frameGaps(path)[0][-1]

    def cost(self):
        """the longest frame when somebody comes and when he changes his clothes, with the game's colours and with ours one after the other, twice"""
        self.place()
        found, turn = {way[0]: ([], [], []) for way in WAYS}, 0
        for g in self.games:
            say(g, "net clothes pace off")  # as many builds as this step asks for
        for _ in range(2):
            for name, *how in WAYS:
                say(self.guest, "net clothes builds", *("net clothes " + h for h in how))
                say(self.host, "net clothes builds", *("net clothes " + h for h in how))
                changes, joins, builds = found[name]
                for k in range(3):
                    turn += 1
                    old = shows(self.guest, 0)
                    time.sleep(1.0)

                    def shop():
                        say(self.host, "native 062A 21 %.1ff" % (turn * 10), "trainer wardrobe wear 0 " + SHIRTS[turn % len(SHIRTS)])
                        return waitFor(lambda: shows(self.guest, 0) not in (0, old), 20, 0.05) and self.right()
                    changes.append(self.longestOf(self.guest, shop))
                for k in range(2):
                    turn += 1
                    self.guest.send("net leave")
                    say(self.guest, "native 062A 23 %.1ff" % (turn * 10), "trainer wardrobe wear 0 " + SHIRTS[turn % len(SHIRTS)])
                    time.sleep(3.2)

                    def come():
                        self.guest.send("net join " + ADDRESS)
                        return self.connected() and self.right(30)
                    joins.append(self.longestOf(self.host, come))
                for g in (self.host, self.guest):
                    builds += [[float(x) for x in b.split(",")[:6]] for b in re.findall(r" build=(\S+)", g.send("net clothes builds"))]
                self.place()
        self.guest.send("net leave")
        time.sleep(3.0)
        alone = []
        for k in range(3):  # nobody else there: only this game's own CJ is built
            turn += 1
            old = askLook(self.host)["own"]

            def mine():
                say(self.host, "native 062A 21 %.1ff" % (turn * 10), "trainer wardrobe wear 0 " + SHIRTS[turn % len(SHIRTS)])
                return waitFor(lambda: askLook(self.host)["own"] != old, 20, 0.1)
            alone.append(self.longestOf(self.host, mine))
        print("   a game alone, its own CJ in other clothes: longest frame %s ms" % " ".join("%.0f" % x for x in alone), flush=True)
        self.guest.send("net join " + ADDRESS)
        self.connected()
        for g in self.games:
            say(g, "net clothes pace on")
        for name, (changes, joins, builds) in found.items():
            if not builds:
                raise RuntimeError("no builds, " + name)
            print("   %s: %d builds, mean %.1f ms, longest %.1f; longest frame of who watches: a change %s, somebody comes %s ms" %
                  (name, len(builds), sum(b[0] for b in builds) / len(builds), max(b[0] for b in builds), " ".join("%.0f" % x for x in changes), " ".join("%.0f" % x for x in joins)), flush=True)
        changes, joins, _ = found[WAYS[-1][0]]
        self.check(max(changes + joins) <= MOST_MS, "no frame of who watches over %.0f ms with our colours: %.0f" % (MOST_MS, max(changes + joins)))

    def colours(self):
        """our colours beside the game's own, every pixel of some looks"""
        made = int(askLook(self.guest)["builds"])  # (not how many are left in `net`: that answer is a frame old, and still said 0 right after `spin`)
        say(self.guest, "net clothes colours check", "net clothes spin 12")
        self.check(waitFor(lambda: int(askLook(self.guest)["builds"]) >= made + 12, 240, 2.0), "12 looks were built with both")
        r = self.guest.send("net clothes builds")
        m = re.search(r" checked=(\d+) differed=(\d+)", r)
        self.check(m and int(m.group(1)) > 100000 and int(m.group(2)) == 0, "our colours are the game's: %s" % r[:90])
        say(self.guest, "net clothes colours on")

    def both(self):
        """16 looks built in parts and in one go: every picture the same, byte for byte, and none empty"""
        seen = {}
        for how in ("off", "on"):
            say(self.guest, "net clothes pace off", "net clothes parts " + how, "net clothes sums on", "net clothes builds", "net clothes spin 17 4711")
            found = seen[how] = {}
            end = time.time() + 120
            while len(found) < 17 and time.time() < end:
                time.sleep(1.0)
                for b in re.findall(r" build=(\S+)", self.guest.send("net clothes builds")):
                    fields = b.split(",")
                    found[fields[6]] = dict(p.split(":", 1) for p in fields[8].split("+") if p)
        say(self.guest, "net clothes sums off", "net clothes parts off", "net clothes pace on")
        same, wrong, pictures = [k for k in seen["on"] if k in seen["off"]], [], 0
        for k in same:
            one, parts = seen["off"][k], seen["on"][k]
            for name in sorted(set(one) | set(parts)):
                pictures += 1
                if one.get(name) != parts.get(name) or "0x0" in parts.get(name, "").split(":"):
                    wrong.append("%s: %s in one go, %s in parts" % (name, one.get(name), parts.get(name)))
        self.check(len(same) >= 16 and pictures >= 4 * len(same) and not wrong,
                   "looks built in parts have the pictures of those built in one go: %d looks, %d pictures, %d wrong %s" % (len(same), pictures, len(wrong), "; ".join(wrong[:6])))

    def framesOf(self, what, do):
        """does it and tells how long the frames of every game were meanwhile"""
        files = [os.path.join(g.work, "frames.trace") for g in self.games]
        before = [int(askLook(g)["builds"]) if " t=" in g.send("net") else 0 for g in self.games]  # `net clothes` answers in a session only
        for g, f in zip(self.games, files):
            g.send("net trace " + f)
        time.sleep(4.0)
        done = do()
        time.sleep(3.0)
        for g in self.games:
            g.send("net trace")
        for i, (g, f) in enumerate(zip(self.games, files)):
            now = askLook(g)
            gaps, quiet = frameGaps(f)
            print("   frames, %s, game %d: %d looks built, the last in %s ms; median %.1f, 99 of 100 under %.1f, the three longest %s ms; the first seconds, before it: longest %.1f" %
                  (what, i, int(now["builds"]) - before[i], now["last"], gaps[len(gaps) // 2], gaps[len(gaps) * 99 // 100], ", ".join("%.0f" % x for x in gaps[-3:]), quiet[-1]), flush=True)
        return done

    # ---- the steps ----
    def join(self):
        for g, o in zip(self.games, OUTFITS):
            dressCj(g, o)
        self.place()
        self.host.send("net host " + ADDRESS)
        time.sleep(2.0)

        def come():
            for g in self.games[1:]:
                g.send("net join " + ADDRESS)
            return self.connected() and self.right(30)
        self.check(self.framesOf("somebody joins", come), "%d games play together and see each other's own clothes, hair, tattoos and build" % self.many)
        self.pictures("1_first")
        owns = [askLook(g)["own"] for g in self.games]
        self.check(len(set(owns)) == self.many, "they are different: %s" % " | ".join(owns))

    def change(self):
        self.place()
        old, t0 = shows(self.guest, 0), time.time()

        def shop():
            say(self.host, "trainer wardrobe wear 0 suit1red", "trainer wardrobe wear 2 suit1trred", "trainer wardrobe wear 16 hatmancblk")
            return waitFor(lambda: shows(self.guest, 0) not in (0, old), 20, 0.05) and self.right()
        self.check(self.framesOf("a change of clothes", shop), "a change of clothes is seen (%.1f s with the measuring)" % (time.time() - t0))
        self.pictures("2_changed")

    def mod(self):
        say(self.host, "trainer wardrobe wear 15 groucho", "trainer wardrobe wear 16 captruck")
        time.sleep(3.0)
        self.check(self.right(), "pieces that a mod of the first player changes are the disc's pieces for the others")
        self.pictures("2b_mod")

    def skin(self):
        """the skin from F5 wins, and the look comes back after it"""
        say(self.guest, "trainer skin 102")
        self.check(waitFor(lambda: modelOf(self.host, 1) == 102, 15), "a skin is seen instead")
        self.pictures("3_skin")
        say(self.guest, "trainer skin cj")
        time.sleep(3.0)
        self.place()
        self.check(self.right(), "and the clothes are back after it")
        self.pictures("4_after_skin")

    def drives(self, name, vehicle):
        say(self.host, "trainer veh %d drive" % vehicle)
        time.sleep(4.0)
        self.check(" me=car," in askNet(self.host) and self.right(), "in a " + name)
        self.pictures("5_" + name)
        made = int(askLook(self.guest)["builds"])
        say(self.guest, "net clothes spin 3")
        waitFor(lambda: int(askLook(self.guest)["builds"]) >= made + 3, 20)
        time.sleep(4.0)
        self.check(int(askLook(self.guest)["builds"]) >= made + 3 and self.right(), "changes while the other one sits in a " + name)

    def car(self):
        self.drives("car", 480)
        at = re.search(r" p0=car,([-\d.]+),([-\d.]+),([-\d.]+)", askNet(self.guest))
        self.check(at, "the guest sees the car")
        if at:  # within reach of its doors
            say(self.guest, "trainer tp %f %f %f" % (float(at.group(1)) + 2.5, float(at.group(2)) + 2.0, float(at.group(3))))
        time.sleep(2.0)
        print("   the answer to `net ride 0`:", self.guest.send("net ride 0"))
        self.check(waitFor(lambda: " me=ride," in askNet(self.guest), 15) and self.right(), "and as his passenger")
        time.sleep(2.0)
        self.pictures("5_passenger")
        self.guest.send("net out")
        time.sleep(3.0)
        self.place()

    def bike(self):
        self.drives("bike", 522)
        self.place()

    def water(self):
        for i, g in enumerate(self.games):
            say(g, "trainer tp %.1f %.1f %.1f" % (1700.0 + 2.0 * i, -2860.0, 0.5))
        time.sleep(6.0)
        self.check(self.right(), "in the water")
        self.pictures("6_water")
        self.place()

    def death(self):
        """the look is there again with the next life"""
        say(self.host, "trainer god off", "native 0223 %s 0" % ped(self.host))
        self.check(waitFor(lambda: healthOf(self.guest, 0) == 0, 8, 0.1), "the first player dies")
        self.pictures("7_dead")
        time.sleep(3.0)
        waitFor(lambda: healthOf(self.guest, 0) > 0, 40)
        time.sleep(12.0)
        say(self.host, "trainer god on")
        self.place()
        self.check(self.right(30), "after a death")

    def pause(self):
        """who looks on is in the pause menu for a while, and the other one changes several times"""
        self.guest.send("press Escape 150")
        time.sleep(2.0)
        t0 = time.time()
        for piece in ("vest", "tshirtwhite", "leather", "painter", "hoodyAgreen"):
            say(self.host, "trainer wardrobe wear 0 " + piece)
            time.sleep(3.0)
        time.sleep(max(0.0, t0 + PAUSE_S - time.time()))
        context = self.guest.send("ctx")
        self.check("menu=" in context and "menu=0" not in context and self.want in askNet(self.host), "%d s in the pause menu, still together" % (time.time() - t0))
        closed = closeMenu(self.guest)
        t0 = time.time()
        self.check(closed and waitFor(lambda: askLook(self.guest).get("p0") == askLook(self.host)["own"], 3, 0.05), "the newest clothes are known %.1f s after the pause" % (time.time() - t0))
        self.check(self.right(), "and seen %.1f s after it" % (time.time() - t0))
        self.pictures("8_after_pause")

    def cutscene(self):
        """only the host sees it, while the guest changes clothes"""
        say(self.host, "native 02E4 INTRO2A")
        self.check(waitFor(lambda: "cond=1" in self.host.send("native 06B9"), 20), "a cutscene is loaded")
        say(self.host, "native 02E7")
        time.sleep(3.0)
        builds = int(askLook(self.host)["builds"])
        say(self.guest, "trainer wardrobe wear 0 tshirtwhite")
        self.pictures("8a_cutscene")
        time.sleep(4.0)
        self.check(int(askLook(self.host)["builds"]) == builds and self.oneRight(self.guest, 0), "nothing is built during a cutscene, the other one still sees the clothes")
        say(self.host, "native 02EA", "native 016A 500 1", "native 01B4 0 1", "native 02A3 0")
        time.sleep(3.0)
        self.place()
        self.check(self.right(30), "after a cutscene")

    def load(self):
        """the guest loads a save: another world in the same session, all models are made anew"""
        self.loaded(self.guest, "the second player%s" % (", with SA_PARDRAW=0" if "--guest-alone" in EXTRA else ""))
        self.place()
        self.check(self.right(40), "after loading a save")
        self.pictures("8b_after_load")

    def loaded(self, g, who):
        loadFirst(g)
        time.sleep(3.0)
        if not self.check(waitFor(lambda: "menu=0" in g.send("ctx") and g.send("trainer status").startswith("ok ped="), 90), "a save is loaded: " + who):
            for i, one in enumerate(self.games):  # as it is, for who looks for the reason (the byte: the memory card's state)
                print("   game %d: %s | %s | %s" % (i, one.send("ctx"), one.send("peek 0x66C3CC 1"), one.send("net")[:300]), flush=True)
                if self.shots:
                    one.send("screenshot %s" % os.path.join(self.shots, "load_failed_%d.png" % i))
            raise RuntimeError("not loaded: " + who)
        time.sleep(8.0)
        g.run("trainer god on", "density 0 0")

    def hostLoads(self):
        """last of all: the first player too, with the normal setting"""
        self.loaded(self.host, "the first player, with the normal settings")
        self.place()
        self.check(self.right(40), "after the first player loaded a save")

    def choice(self):
        """like your CJ, and back"""
        say(self.guest, "net clothes off")
        self.check(waitFor(lambda: modelOf(self.guest, 0) == 0, 10), "like this player's CJ, when that is chosen")
        self.pictures("9_switched_off")
        say(self.guest, "net clothes on")
        self.check(self.right(), "and their own again")

    def again(self):
        """leaving and coming back, three times; what is free is compared after the first and after the last (a world just loaded still fills)"""
        rooms = []
        for shirt in ("hoodyamerc", "tshirtwhite", "hoodyamerc"):
            self.guest.send("net leave")
            self.check(waitFor(lambda: askLook(self.host)["stands"] == str(self.many - 2), 40), "nothing of who has left")
            say(self.guest, "trainer wardrobe wear 0 " + shirt)
            time.sleep(3.0)

            def back():
                self.guest.send("net join " + ADDRESS)
                return self.connected() and self.right(30)
            self.check(self.framesOf("he comes back", back), "after coming back")
            time.sleep(5.0)
            now = askLook(self.guest)
            rooms.append(int(now["room"]))
        self.check(now["stands"] == str(self.many - 1) and rooms[0] - rooms[-1] < 400 * 1024, "nothing old is kept: %s looks, KB free after each time: %s" % (now["stands"], ", ".join("%.0f" % (r / 1024) for r in rooms)))
        self.place()
        self.pictures("10_back")

    def spin(self):
        """many changes: what stays in memory, the longest frame"""
        spins, first, rooms = int(EXTRA.get("--spin", 300)), askLook(self.guest), []

        def many():
            say(self.guest, "net clothes spin %d" % spins)
            end = time.time() + spins * 1.5 + 60
            while time.time() < end:
                now = askLook(self.guest)
                rooms.append(int(now["room"]))
                if int(now["builds"]) + int(now["fails"]) >= int(first["builds"]) + spins:
                    break
                time.sleep(0.5)
        self.framesOf("%d looks one after another" % spins, many)
        last = askLook(self.guest)
        made = int(last["builds"]) - int(first["builds"])
        self.check(made >= spins and last["fails"] == first["fails"], "%d looks one after another, %s failed" % (made, last["fails"]))
        self.check(self.right(30), "and the right one at the end")
        after = askLook(self.guest)
        lost = int(first["room"]) - int(after["room"])
        self.check(lost < 400 * 1024, "memory: %.0f KB free before, %.0f KB after (least %.0f KB)" % (int(first["room"]) / 1024, int(after["room"]) / 1024, min(rooms) / 1024))
        print("   one look: mean %s ms, longest %s ms, %.0f KB" % (last["mean"], last["worst"], int(last["bytes"]) / 1024))

    def end(self):
        for i, g in enumerate(self.games):
            self.check(g.send("trainer status").startswith("ok ped="), "game %d still runs" % i)
            print("   " + g.send("net clothes"))

    # ---- free roam: CJ as "Create your CJ" makes him ----
    def makeCj(self, g, made):
        pieces, fat, muscle = made
        say(g, "createcj wear %s %d %d" % made)
        if not waitFor(lambda: info(g)["worn"] == [int(v) for v in pieces.split(",")], 15) or not built(g):
            raise RuntimeError("not worn: " + g.send("createcj info")[:200])
        return "%d/%d," % (fat, muscle)

    def created(self):
        """both make their CJ with one command, while they play together"""
        self.check(self.connected(90) and self.right(30), "free roam: both are there and see each other")
        self.place()
        old = [shows(self.games[1 - i], i) for i in (0, 1)]
        bodies = [self.makeCj(g, m) for g, m in zip(self.games, MADE)]
        self.check(waitFor(lambda: all(askLook(self.games[1 - i]).get("p%d" % i, "").startswith(b) for i, b in enumerate(bodies)), 15), "fat and muscle of the CJ that was made")
        self.check(self.right() and all(shows(self.games[1 - i], i) != old[i] for i in (0, 1)), "a CJ made in free roam looks the same to the other player")
        self.pictures("11_created")

    def alone(self):
        """he goes, plays on alone, makes another CJ, and comes back"""
        self.guest.send("net leave")
        self.check(waitFor(lambda: askLook(self.host)["stands"] == "0", 40), "nothing of who has left")
        body = self.makeCj(self.guest, MADE_ALONE)
        time.sleep(5.0)
        self.check(info(self.guest)["worn"] == [int(v) for v in MADE_ALONE[0].split(",")] and self.guest.send("trainer status").startswith("ok ped="), "alone he plays on in the CJ he makes")
        self.guest.send("net join " + ADDRESS)
        self.check(self.connected() and self.right(30) and askLook(self.host).get("p1", "").startswith(body), "and is seen in it when he is back")
        self.place()
        self.pictures("12_made_alone")

    def switchedOff(self):
        """who shows nobody's look is still seen in his own"""
        say(self.guest, "net clothes off")
        self.check(waitFor(lambda: modelOf(self.guest, 0) == 0, 10) and self.oneRight(self.host, 1), "one of them has it off: the other one's CJ is like his, his own is still seen")
        body = self.makeCj(self.guest, MADE[0])
        self.check(waitFor(lambda: self.oneRight(self.host, 1) and askLook(self.host)["p1"].startswith(body), 20), "also after a change")
        self.pictures("13_one_has_it_off")
        say(self.guest, "net clothes on")
        self.check(self.right(), "and on again")

    def freeSteps(self):
        return [self.created, self.alone, self.switchedOff, self.end]

    def steps(self):
        if "--free" in EXTRA:
            return self.freeSteps()
        if "--steps" in EXTRA:
            return [getattr(self, name) for name in ["join"] + EXTRA["--steps"].split(",")]
        return [self.join, self.change, self.cost, self.colours] + ([self.both] if "--parts" in EXTRA else []) + ([self.mod] if "--mod" in EXTRA else []) + [self.skin, self.car, self.bike, self.water, self.death, self.pause, self.cutscene, self.load, self.choice, self.again, self.spin, self.end, self.hostLoads]

    def run(self):
        for step in self.steps():
            print("-- " + step.__name__, flush=True)
            try:
                self.alive()
                step()
            except Ended as e:
                return self.check(False, "%s: %s" % (step.__name__, e))
            except Exception as e:  # noqa: BLE001: whatever went wrong, the next step still tells something
                self.check(False, "%s: %s: %s" % (step.__name__, type(e).__name__, e))


def healthOf(g, p):
    m = re.search(r" p%d=\w+,[^ ]*,(\d+)(?: |$)" % p, askNet(g))
    return int(m.group(1)) if m else -1


def frameGaps(path):
    """the milliseconds between the frames of a `net trace` file, sorted; and those of its first four seconds"""
    with open(path, errors="replace") as f:
        times = [float(m.group(1)) for m in re.finditer(r"^ t=([\d.]+)", f.read(), re.M)]
    gaps = [(b - a, b) for a, b in zip(times, times[1:])]
    if not gaps:
        raise RuntimeError("no frames in " + path)
    return sorted(g for g, _ in gaps), sorted(g for g, b in gaps if b < times[0] + 4000) or [0.0]


def selfTest():
    """no game: no step may pass on answers that say nothing; every step passes with made-up games that do all right, and notices what is wrong"""
    import net_look_sim as sim
    bad = []
    EXTRA["--mod"], EXTRA["--spin"], EXTRA["--parts"] = "x", 300, "x"
    with open(__file__, encoding="utf-8") as f:
        words = set(re.findall(r'[(\[ ]"net (\w+)', f.read()))
    bad += ["`net %s` does not reach the game's code, or two have it" % w for w in sim.wordsNobodyTakes(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), words)]

    def play(games, now, sleep, world=None):
        """each step's name: what it found wrong, and what it found right"""
        time.time, time.sleep = now, sleep
        found = {}
        c = Check(games, None, None)
        for step in c.steps() + (c.freeSteps()[:-1] if len(games) == 2 else []):
            wrong, right = found.setdefault(step.__name__, ([], []))
            c.check = lambda ok, what, wrong=wrong, right=right: (right if ok else wrong).append(what) or ok
            if world:
                world.step = step.__name__
            try:
                step()
            except Exception as e:  # noqa: BLE001
                wrong.append("%s: %s" % (type(e).__name__, e))
        return found

    real, out, scratch = (time.time, time.sleep), sys.stdout, tempfile.TemporaryDirectory()
    with open(os.devnull, "w") as nothing:
        sys.stdout = nothing
        for answer in ("", "error no", "ok"):
            class Dumb:
                proc, work = None, scratch.name

                def send(self, command, timeout=None):
                    return answer

                def run(self, *commands):
                    return answer
            clock = [0.0]
            found = play([Dumb(), Dumb()], lambda: clock[0], lambda s: clock.__setitem__(0, clock[0] + max(s, 0.01)))
            bad += ["answers '%s': %s passed %s" % (answer, k, right) for k, (wrong, right) in found.items() if right or not wrong]
        for many in (2, 3):
            for fault in [None] + list(sim.FAULTS):
                world = sim.World(many, fault)
                found = play(world.games, lambda: world.now, world.sleep, world)
                if fault is None:
                    bad += ["%d games, all is right: %s fails: %s" % (many, k, wrong) for k, (wrong, right) in found.items() if wrong or not right]
                elif sim.FAULTS[fault] in found and not found[sim.FAULTS[fault]][0]:
                    bad.append("%d games, %s: %s does not notice" % (many, fault, sim.FAULTS[fault]))
    sys.stdout = out
    time.time, time.sleep = real
    print("".join("FAIL %s\n" % b for b in bad) + "self-test: %d wrong; `net` words %s; %d faults, with two and with three games" % (len(bad), " ".join(sorted(words)), len(sim.FAULTS)))
    return 1 if bad else 0


def endOf(check):
    print("%d failed%s" % (len(check.fails), "".join("\n  - " + f for f in check.fails)))
    return 1 if check.fails else 0


class Running(gamectl.HiddenGame):
    """a game of this check that runs already"""
    def __init__(self, port):
        self.port, self.timeout, self.proc, self.log_path, self.work = port, 70.0, None, None, tempfile.mkdtemp(prefix="net_look_running_")


def main():
    a, check = shotsArguments(__doc__, 47940)
    many = 3 if "--three" in EXTRA else 2
    if "--running" in EXTRA:
        Check([Running(a.port + i) for i in range(many)], a.shots, check).run()
        return endOf(check)
    if any(gamectl.port_taken(a.port + i) for i in range(many)):
        sys.exit("a control port of %d to %d is in use: pass another --port" % (a.port, a.port + many - 1))
    if "--free" in EXTRA:
        return freeRoam(a, check)
    games = [gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + i, keep=a.keep, prefix="net_look_%d_" % i, save=a.save, mods=[EXTRA["--mod"]] if i == 0 and "--mod" in EXTRA else None,
                                env={"SA_NET_PLAYERS": str(many), **({"SA_PARDRAW": "0"} if i == 1 and "--guest-alone" in EXTRA else {})}) for i in range(many)]
    try:
        together(*[g.boot for g in games])
        for g in games:
            g.run("trainer weather 1", "trainer time 12 0 freeze", "trainer god on", "density 0 0")
        Check(games, a.shots, check).run()
    finally:
        for g in games:
            g.close()
    return endOf(check)


def freeRoam(a, check):
    env = dict(ON, SA_NET_WAIT="1", SA_NET_CODE=CODE, SA_NET_PLAYERS="2")
    where = {"SA_NET_HOST": ADDRESS}, {"SA_NET_JOIN": ADDRESS}, {"SA_NET_JOIN": ADDRESS, "SA_NET_LOOKS": "0"}
    games = [gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + i, keep=a.keep, prefix="net_look_free_%d_" % i, env=dict(env, **one), start=i == 0) for i, one in enumerate(where)]

    def begin(i, g):
        if i:
            g.start()
        g.wait()
        check(waitFor(lambda: is_open(g), 90), "game %d is in free roam" % i)
        do(g, "Skip", "go")
        waitFor(lambda: info(g)["up"] == "0", 15)
        g.run("trainer weather 1", "trainer time 12 0 freeze", "trainer god on", "density 0 0")

    try:
        for i, g in enumerate(games[:2]):
            begin(i, g)
            if not i:
                g.send("net rules 4")  # the trainer is open to the guest: this check places people with it
        Check(games[:2], a.shots, check).run()
        games[1].close()
        begin(2, games[2])
        olderGuest(Check([games[0], games[2]], a.shots, check))
    finally:
        for g in games:
            g.close()
    return endOf(check)


def olderGuest(c):
    """a guest whose game knows nothing of looks (SA_NET_LOOKS=0: he sends none and reads none, as 0.1.2)"""
    print("-- olderGuest", flush=True)
    c.check(c.connected(90), "a guest without looks is in the game")
    c.place()
    builds = askLook(c.host)["builds"]
    c.makeCj(c.guest, MADE[1])
    time.sleep(25.0)
    now = askLook(c.host)
    c.check(c.connected(2) and modelOf(c.host, 1) == 0 and modelOf(c.guest, 0) == 0 and "p1" not in now and now["builds"] == builds, "each sees the other as his own CJ, nothing is built")
    c.pictures("14_older_guest")


OUTFITS = (FIRST, SECOND, THIRD)
EXTRA = {}
if __name__ == "__main__":
    if "--self-test" in sys.argv:
        sys.exit(selfTest())
    if "--three" in sys.argv:
        sys.argv.remove("--three")
        EXTRA["--three"] = True
    if "--guest-alone" in sys.argv:  # the second game without "Draw on a second core", whose closed pages make reading a save fail (2026-12-23)
        sys.argv.remove("--guest-alone")
        EXTRA["--guest-alone"] = True
    if "--free" in sys.argv:
        sys.argv.remove("--free")
        EXTRA["--free"] = True
    if "--running" in sys.argv:  # go on with games that this tool has started
        sys.argv.remove("--running")
        EXTRA["--running"] = True
    for option in ("--spin", "--mod", "--steps"):
        if option in sys.argv:
            k = sys.argv.index(option)
            EXTRA[option] = sys.argv[k + 1]
            del sys.argv[k:k + 2]
    sys.exit(main())
