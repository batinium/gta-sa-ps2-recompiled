"""Two or three made-up games for `net_look_check.py --self-test`: they answer the control channel's commands as the real ones do (the forms of the
answers are copied from real runs) and keep a made-up clock. With no fault every step of the check has to pass; with one of FAULTS the step that is
named beside it has to fail, so a step that looks at nothing, or asks for something no game answers, is found without a game."""
import os
import re
import tempfile

FAULTS = {  # what is wrong: the step that must notice
    "the other's clothes never come": "join",
    "a person wears this player's own CJ": "join",
    "everybody gets the first one's clothes": "join",
    "a change is not sent": "change",
    "long frames": "cost",
    "no build is told": "cost",
    "a colour differs": "colours",
    "nothing is compared": "colours",
    "a head built in parts is empty": "both",
    "a picture built in parts differs": "both",
    "a look built in parts lacks a picture": "both",
    "no pictures are told": "both",
    "a mod's piece is not known": "mod",
    "the skin is not seen": "skin",
    "the clothes are not back after a skin": "skin",
    "the look is lost in a car": "car",
    "nobody gets in as a passenger": "car",
    "no builds while the other one drives": "bike",
    "the look is lost in the water": "water",
    "death is not seen": "death",
    "the look is lost with a death": "death",
    "the menu does not open": "pause",
    "the old clothes stay after the pause": "pause",
    "the line is cut in the pause": "pause",
    "the cutscene does not load": "cutscene",
    "a build runs in a cutscene": "cutscene",
    "the save does not load": "load",
    "the look is lost with a load": "load",
    "the first one's save does not load": "hostLoads",
    "off changes nothing": "choice",
    "on changes nothing": "choice",
    "the look stays after its player left": "again",
    "he cannot come back": "again",
    "every build leaves memory behind": "spin",
    "a build fails": "spin",
    "the builds stop": "spin",
    "a game stands still": "end",
    "a CJ made in free roam is not sent": "created",
    "fat and muscle are not sent": "created",
    "what is made alone is not worn": "alone",
    "what was made alone is not seen": "alone",
    "a look stays when he plays alone": "alone",
    "who has it off is not seen": "switchedOff",
}


class World:
    def __init__(self, many, fault=None):
        self.now, self.fault, self.step = 0.0, fault, ""
        self.folder = tempfile.TemporaryDirectory(prefix="net_look_sim_")
        self.games = [Game(self, i) for i in range(many)]

    def has(self, fault):
        return self.fault == fault and self.step == FAULTS[fault]

    def sleep(self, seconds):
        self.now += max(seconds, 0.01)
        for g in self.games:
            g.tick()

    def together(self):
        return [g for g in self.games if g.joined]


class Game:
    proc = None

    def __init__(self, world, number):
        self.w, self.n, self.work = world, number, world.folder.name + "/%d" % number
        os.mkdir(self.work)
        self.pieces, self.fat, self.muscle, self.skin = {}, 0, 0, 0
        self.vehicle, self.seat, self.health, self.water = "", 0, 100, False
        self.menu, self.loading, self.keys, self.scene, self.playing, self.deadUntil = False, 0.0, [], False, False, 0.0
        self.joined, self.shown, self.builds, self.fails, self.made, self.known, self.spin = False, True, 0, 0, {}, {}, 0
        self.way, self.told, self.split, self.sums = "on", 0, False, False
        self.room, self.trace, self.lost, self.ready = 100 << 20, None, False, 0.0

    def own(self):
        return "%d/%d%s" % (self.fat, self.muscle, "".join(",%x" % (self.pieces.get(k, 0)) for k in range(18)))

    def build(self, p):
        if self.w.has("a build fails"):
            self.fails += 1
            return
        self.builds += 1
        self.made[p] = self.builds
        if self.w.has("every build leaves memory behind"):
            self.room -= 60 << 10

    def tick(self):
        w = self.w
        if self.loading and w.now >= self.loading:
            self.loading, self.menu, self.vehicle = 0.0, False, ""
            self.lost = w.has("the look is lost with a load")
        if self.health == 0 and w.now >= self.deadUntil:
            self.health, self.lost = 100, w.has("the look is lost with a death")
        if w.has("the line is cut in the pause") and self.menu:
            self.joined = False
        if self.menu or not self.joined or w.now < self.ready:
            return  # the game stands: nothing is read
        for o in w.games:
            if o is self:
                continue
            if not o.joined:
                if not w.has("the look stays after its player left") and not w.has("a look stays when he plays alone"):
                    self.made.pop(o.n, None), self.known.pop(o.n, None)
                continue
            if self.playing and not w.has("a build runs in a cutscene"):
                continue
            look = o.own()
            if w.has("the other's clothes never come"):
                continue
            if w.has("everybody gets the first one's clothes"):
                look = w.games[0].own()
            if w.has("fat and muscle are not sent") or w.has("what was made alone is not seen") and o.n == 1:
                look = "0/0," + look.split(",", 1)[1]
            stale = any(w.has(f) for f in ("a change is not sent", "the old clothes stay after the pause", "a mod's piece is not known", "a CJ made in free roam is not sent")) or \
                w.has("who has it off is not seen") and not o.shown
            if self.known.get(o.n) != look and not (stale and o.n in self.known) or o.n not in self.made or self.playing:
                self.known[o.n] = look
                self.build(o.n)
        if self.spin and not (w.has("the builds stop") or w.has("no builds while the other one drives")):
            self.spin -= 1
            self.build(0 if self.n else 1)

    def modelOf(self, p):
        w, o = self.w, self.w.games[p]
        if o.skin and not w.has("the skin is not seen"):
            return o.skin
        lost = self.lost or w.has("a person wears this player's own CJ") or w.has("the clothes are not back after a skin") or \
            w.has("the look is lost in a car") and o.vehicle or w.has("the look is lost in the water") and o.water
        off = not self.shown and not w.has("off changes nothing")
        return 0 if lost or off or p not in self.made else 700 + p

    def press(self, key):
        self.keys.append(key)
        if key == "Escape":
            self.menu, self.keys = not self.menu and not self.w.has("the menu does not open"), []
        elif self.menu and self.keys == ["Left", "Left", "Return", "Return", "Return", "Up", "Return"] and not self.w.has("the save does not load") and not self.w.has("the first one's save does not load"):
            self.loading = self.w.now + 12.0

    def net(self):
        w = self.w
        if not self.joined:
            return "ok off"
        t = "ok %s id=%d players=%d ping=0 t=%.1f me=%s,1520.0,-2593.0,13.5,0.0,0.00 seat=%d" % (
            "joined" if self.n else "hosting", self.n, sum(1 << o.n for o in w.together()), w.now * 1000,
            "ride" if self.seat else "car" if self.vehicle else "foot", self.seat)
        for o in w.together():
            if o is not self:
                health = 100 if w.has("death is not seen") else o.health
                t += " p%d=%s,1520.0,-2593.0,13.5,0,0,%d g%d=%d,0,0,0" % (o.n, "ride" if o.seat else "car" if o.vehicle else "foot", health, o.n, 2563 + o.n)
        t += " look=%d,339,%d,%d,0,300.0,400.0,%d" % (2 if self.shown else 1, self.builds, self.fails, self.spin)
        return t + "".join(" look%d=%d,%d" % (p, 700 + p, made) for p, made in self.made.items())

    def send(self, command, timeout=None):
        words = command.split()
        head, rest = words[0], words[1:]
        if self.w.has("a game stands still"):
            return ""
        if head == "ctx":
            return "ok %s 00e462c0 00000000 menu=%d" % ("menu" if self.menu else "foot", self.menu)
        if head == "press":
            self.press(rest[0])
            return "ok"
        if head == "screenshot":
            return "ok 960x672"
        if head == "createcj":
            return self.createCj(rest)
        if head == "density":
            return "ok"
        if head == "net":
            return self.netCommand(rest)
        if head in ("trainer", "native"):  # on the game's own thread, which stands in the menu
            return "error timed out (is the game loop running?)" if self.menu else self.trainer(rest) if head == "trainer" else self.native(rest)
        return "error unknown command: " + command

    def run(self, *commands):
        return [self.send(c) for c in commands][-1]

    def netCommand(self, rest):
        w, what = self.w, rest[0] if rest else ""
        if not what:
            return self.net()
        if what == "clothes":
            if self.menu:
                return "error timed out (is the game loop running?)"
            if len(rest) > 1 and rest[1] == "builds":
                new, self.told = self.builds - self.told, self.builds
                checked = 0 if self.way != "check" or w.has("nothing is compared") else 400000
                return "ok colours=%d pixels=0 checked=%d differed=%d" % (1 + (self.way == "check"), checked, w.has("a colour differs")) + \
                    ("" if w.has("no build is told") else "".join(" build=30.1,170,7,9.0,60.0,200,%d,0,%s" % (k, self.pictures(k)) for k in range(self.spin, self.spin + new)))
            if len(rest) > 1 and rest[1] in ("parts", "sums"):
                if len(rest) != 3 or rest[2] not in ("on", "off"):
                    return "error"
                self.split = rest[2] == "on" if rest[1] == "parts" else self.split
                self.sums = rest[2] == "on" if rest[1] == "sums" else self.sums
                return "ok"
            if len(rest) > 1 and rest[1] in ("colours", "pace"):
                if len(rest) != 3 or rest[2] not in ("on", "off", "check"):
                    return "error"
                self.way = rest[2] if rest[1] == "colours" else self.way
                return "ok"
            if len(rest) > 1 and rest[1] == "spin":
                self.spin = int(rest[2])
            elif len(rest) > 1:
                self.shown = rest[1] == "on" and not w.has("on changes nothing")
            if len(rest) > 1:
                return "ok"
            t = "ok shown=%d builds=%d fails=%d last=300.0 worst=400.0 mean=320.0 bytes=175000 stands=%d room=%d waits=- own=%s" % (
                self.shown, self.builds, self.fails, len(self.made), self.room, self.own())
            t += "".join(" p%d=%s" % x for x in self.known.items())
            return t + "".join(" stand=%d,9,1,1,00000000" % (700 + p) for p in self.made)
        if what in ("host", "join"):
            self.joined, self.ready = not w.has("he cannot come back"), w.now + 1.0
        elif what == "leave":
            self.joined, self.known, self.made = False, {}, {}
        elif what == "ride":
            self.seat = 0 if w.has("nobody gets in as a passenger") else 1
        elif what == "out":
            self.seat = 0
        elif what == "trace" and len(rest) > 1:
            self.trace = rest[1], w.now
        elif what == "trace" and self.trace:
            with open(self.trace[0], "w") as f:
                f.writelines(" t=%.1f me=foot\n" % (self.trace[1] * 1000 + (17.0 if k < 30 or not w.has("long frames") else 60.0) * k) for k in range(int((w.now - self.trace[1]) * 1000 / 17)))
        else:
            return "error That code is too short: it has 13 letters and digits."
        return "ok"

    def pictures(self, look):
        """of the build of one look: name:width x height:sum of each"""
        w, parts = self.w, self.split
        if not self.sums or w.has("no pictures are told"):
            return ""
        head = "head:0x0:0" if parts and w.has("a head built in parts is empty") else "head:128x128:%d" % (look + (parts and w.has("a picture built in parts differs")))
        return "+".join(["feet:64x64:%d" % look, head, "legs:128x256:%d" % look] + ([] if parts and w.has("a look built in parts lacks a picture") else ["torso:256x256:%d" % look]))

    def createCj(self, rest):
        if rest[0] == "info":
            worn = ",".join(str(self.pieces.get(k, 0) - 1) for k in range(18))
            return "ok up=0 waits=0 first=0 building=0 focus=0 fat=%d muscle=%d left=0.00 look=%s worn=%s why=" % (self.fat, self.muscle, worn, worn)
        if rest[0] != "wear" or len(rest) != 4 or len(rest[1].split(",")) != 18:
            return "err 18 numbers with commas, please"
        if not self.w.has("what is made alone is not worn"):
            self.pieces, self.fat, self.muscle = {k: int(v) + 1 for k, v in enumerate(rest[1].split(","))}, int(rest[2]), int(rest[3])
        return "ok"

    def trainer(self, rest):
        what = rest[0]
        if what == "status":
            return "ok ped=00e462c0 pmodel=0 veh=00000000"
        if what == "wardrobe" and rest[1] == "strip":
            self.pieces = {}
        elif what == "wardrobe" and rest[1] == "wear" and len(rest) == 4:
            self.pieces[int(rest[2])] = sum(ord(c) * (i + 1) for i, c in enumerate(rest[3]))
        elif what == "skin":
            self.skin = 0 if rest[1] == "cj" else int(rest[1])
        elif what == "tp":
            self.vehicle, self.water = "", float(rest[2]) < -2800.0
        elif what == "veh":
            self.vehicle = "car"
        elif what != "god" and rest[:2] != ["wardrobe", "rebuild"]:
            return "error trainer " + what
        return "ok"

    def native(self, rest):
        w, code = self.w, rest[0]
        if code == "01F5":
            return "ok 1(0x1, float 0.0)"
        if code == "0665":  # without the place for the answer the game tells nothing
            return "ok %d(0x0, float 0.0)" % self.modelOf(int(rest[1]) - 2563) if rest[2:] == ["$"] else "ok"
        if code == "0223":
            self.health, self.deadUntil = 0, w.now + 14.0
        elif code == "02E4":
            self.scene = not w.has("the cutscene does not load")
        elif code == "06B9":
            return "ok cond=%d" % self.scene
        elif code == "02E7":
            self.playing = True
        elif code == "02EA":
            self.scene = self.playing = False
        elif code == "062A":
            if not re.fullmatch(r"-?\d+\.\d+f", rest[2]):
                return "error bad operand: " + rest[2]
            value = int(float(rest[2][:-1]))
            self.fat, self.muscle = (value, self.muscle) if rest[1] == "21" else (self.fat, value)
        elif code not in ("0173", "0373", "016A", "01B4", "02A3"):
            return "error no such native " + code
        return "ok"


def wordsNobodyTakes(root, words):
    """of `net WORD`: the words that the session's own code takes before the game's, or that no code has"""
    with open(os.path.join(root, "src/core/net/play.cpp"), encoding="utf-8") as f:
        shared = set(re.findall(r'verb == "(\w+)"', f.read()))
    with open(os.path.join(root, "src/game/sa_net.cpp"), encoding="utf-8") as f:
        text = f.read()
    ours = set(re.findall(r'verb [!=]= "(\w+)"', text[text.index("bool gameCommand("):]))
    return sorted(w for w in words if (w in ours) == (w in shared))
