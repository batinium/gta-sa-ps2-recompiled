#!/usr/bin/env python3
"""The gym's machines played from sitting down to standing up, in a hidden game: does one of them keep CJ for ever at some frame rate?

    python3 tools/gym_check.py --exe build/sa --iso ISO --data EMPTY_DIR [--machines bike,treadmill,bench,dumbbells] [--rates 30,60,144,0]
        [--controls pad,keys,touch] [--tries 2] [--gym ls|sf|lv] [--case plain,wanted,limit,tired,full,idle,menu] [--secs 8]

Each try as a player does it: CJ stands at the machine, Triangle, the level with Down and Cross, a rhythm on Cross (with the weights Cross
and Circle in turn), a pause, Triangle, and he must walk again. A step that does not come within its time is LOCKED: printed with the
script, its place and its stage ($1830), and whether the trainer's "Unstick" and a teleport away free him.
Rates are frame caps (0: unlimited). Numbers of a try: seconds, how far the counter came, change of muscle, fat and stamina.
The pad's rhythm goes by the game's time (`timing script`), so its numbers can be compared between the rates; keys and touch by the clock.
"trainer" as a machine: the fight, asked for with Right, won.
--case: wanted (a star), idle (nothing is pressed: the treadmill throws him off), limit (the day's work is done: the machine must refuse, and end by itself when it is reached on it), tired (stamina
0), full (everything 1000), menu (away from the list of levels with Triangle).
--scripts 0: with `timing scripts 0`. --shots DIR: a picture of every lock. Exit code 1: something locked.
"""
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from mission_start_check import SCRIPT_SPACE, guest_bytes, scripts  # noqa: E402

LOCALS, STAGE = 0x3C, 1830          # of a running script; the machines' common stage
FAT, STAMINA, MUSCLE = 0x8021B4, 0x8021B8, 0x8021BC  # sa_addr.h kStatFat, kStatMuscle: floats, 0 to 1000
WORK = {"bike": (4, 400), "treadmill": (7, 170)}  # what has been done; that much makes 4 of stamina and takes 8 of fat
DAY_WORK, LAST_DAY = 5348, (5346, 5347)              # what was done today (more than 200: enough), the day of it
PLACES = {"ls": ("Ganton Gym (inside)", 5), "sf": ("Cobra gym, San Fierro (inside)", 6), "lv": ("Below the Belt gym, Las Venturas (inside)", 7)}  # and the area
# script name, its locals with the place to stand at, the stage of the work, the counter that shows on the screen
MACHINES = {"bike": ("gymbike", 5, 5, 8718), "treadmill": ("gymtrea", 1, 4, 8752), "bench": ("gymbenc", 5, 5, 8737), "dumbbells": ("gymdumb", 4, 5, 8762)}
TRAINER = {"ls": ((767.137, 12.511, 999.7), 39), "sf": ((769.794, -42.112, 999.69), None), "lv": ((763.359, -76.761, 999.66), None)}  # where he asks; his handle's local
LIST = {"bike": 2073, "treadmill": 1629, "bench": 1739, "dumbbells": 1980}  # where each script waits while its list of levels is open
PAD = {"right": 0x0020, "triangle": 0x1000, "cross": 0x4000, "circle": 0x2000, "down": 0x0040}
KEYS = {"right": "Right", "triangle": "F", "cross": "Shift", "circle": "Ctrl", "down": "Down"}
TOUCH = {"right": "@DPAD+28,0", "triangle": "@TRIANGLE", "cross": "@CROSS", "circle": "@CIRCLE", "down": "@DPAD+0,28"}


class Locked(Exception):
    pass


class Gym:
    def __init__(self, a):
        self.a = a
        self.g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="gym_check_", save="outside", keep=a.keep)
        self.controls = "pad"

    def begin(self):
        self.g.boot(2400.0)
        for line in ("menu close", "trainer time 12 0 freeze", "trainer weather 1", "timing scripts %d" % self.a.scripts, "timing scripts gym %d" % (not self.a.without)):
            self.g.send(line)
        self.enter()

    def enter(self):
        r = self.g.send("trainer place " + PLACES[self.a.gym][0])
        if not r.startswith("ok"):
            raise RuntimeError(r)
        self.wait(lambda: len([n for n in scripts(self.g) if n.startswith("gym")]) >= 3, 40, "the machines' scripts")
        time.sleep(2)

    def word(self, at, form="<i"):
        return struct.unpack(form, guest_bytes(self.g, at, 4))[0]

    def put(self, at, value, form="<i"):
        self.g.send("poke 0x%x %s" % (at, struct.pack(form, value).hex()))

    def var(self, n, form="<i"):
        return self.word(SCRIPT_SPACE + 4 * n, form)

    def wait(self, test, limit, what):
        end = time.time() + limit
        while time.time() < end:
            if test():
                return
            time.sleep(0.05)
        raise Locked(what)

    def hold(self, button, on):
        r = self.g.send("padhold %x" % (PAD[button] if on else 0) if self.controls == "pad" else
                        "key %s %s" % (KEYS[button], "down" if on else "up") if self.controls == "keys" else
                        "touch %s 1 %s" % ("down" if on else "up", TOUCH[button]))
        if not r.startswith("ok"):
            raise RuntimeError("%s: %s" % (button, r))

    def tap(self, button, down=0.1, up=0.1):
        self.hold(button, True)
        time.sleep(down)
        self.hold(button, False)
        time.sleep(up)

    def position(self):
        return struct.unpack("<3f", guest_bytes(self.g, self.word(self.word(0x7095D0) + 0x14) + 0x30, 12))

    def stats(self):
        return [self.word(at, "<f") for at in (MUSCLE, FAT, STAMINA)]

    def work(self, machine):
        return self.var(WORK[machine][0], "<f") if machine in WORK else 0.0

    def stage(self):
        return self.var(STAGE)

    def spot(self, machine):
        name, local = MACHINES[machine][:2]
        x, y, z = struct.unpack("<3f", guest_bytes(self.g, scripts(self.g)[name][0] + LOCALS + 4 * local, 12))
        return x, y, z + 1

    def stand(self, machine):
        """CJ at the machine, today's work forgotten. By way of a place away from all of them: the one he leaves clears the help of the next"""
        self.g.send("trainer place " + PLACES[self.a.gym][0])
        time.sleep(1)
        self.put(SCRIPT_SPACE + 4 * DAY_WORK, 0.0, "<f")
        for n in LAST_DAY:
            self.put(SCRIPT_SPACE + 4 * n, 0)
        area = PLACES[self.a.gym][1]
        for other in [m for m in MACHINES if m != machine] + [machine]:  # a machine's script runs only while CJ is near it: look from the others
            all_ = scripts(self.g)
            if MACHINES[machine][0] in all_:
                break
            if MACHINES[other][0] in all_:
                self.g.send("trainer tp %f %f %f %d" % (self.spot(other) + (area,)))
                time.sleep(3)
        else:
            raise RuntimeError("no %s here" % machine)
        self.g.send("trainer tp %f %f %f %d" % (self.spot(machine) + (area,)))
        time.sleep(1.2)

    def walks(self, limit=25):
        """he is off the machine and goes where the stick says (each way in turn: the machine may stand before him)"""
        self.wait(lambda: self.stage() == 0, limit, "standing up")
        end, way = time.time() + limit, 0
        while time.time() < end:
            x, y, _ = self.position()
            key, stick = (("W", "+0,-40"), ("S", "+0,40"), ("A", "-40,0"), ("D", "+40,0"))[way % 4]
            down, up = ("touch down 1 @STICK" + stick, "touch up 1 @STICK" + stick) if self.controls == "touch" else ("key %s down" % key, "key %s up" % key)
            self.g.send(down)
            time.sleep(0.8)
            self.g.send(up)
            x2, y2, _ = self.position()
            if abs(x2 - x) + abs(y2 - y) > 0.5:
                return
            way += 1
        raise Locked("walking away")

    def rhythm(self, machine, secs):
        """0.1 s down, 0.1 s up, from now on, by the game's time"""
        steps = []
        for i in range(int(secs * 5)):
            steps += ["%d:%x:0:0" % (i * 200, PAD["circle" if i % 2 and machine in ("bench", "dumbbells") else "cross"]), "%d:0:0:0" % (i * 200 + 100)]
        self.g.send("timing script " + ",".join(steps or ["0:0:0:0"]))
        self.g.send("timing trace 100000")

    def fight(self):
        """The trainer: asked for a fight, beaten, and CJ is free again"""
        (x, y, z), him = TRAINER[self.a.gym]
        self.put(MUSCLE, 500.0, "<f")
        mission = lambda: next((v for v in scripts(self.g).values() if v[3]), None)  # noqa: E731
        self.g.send("trainer tp %f %f %f %d" % (x, y - 3, z + 1, PLACES[self.a.gym][1]))
        time.sleep(1.5)
        v = mission()
        if not v:
            raise RuntimeError("the gym's mission does not run")
        home = v[2] - v[1]  # where it waits for CJ
        self.g.send("trainer tp %f %f %f %d" % (x, y, z + 1, PLACES[self.a.gym][1]))
        time.sleep(3)
        self.tap("right", 0.3)
        time.sleep(6)
        if him is None:
            raise RuntimeError("only the trainer of Los Santos is known")
        self.g.send("trainer god 1")
        ring = mission()[2] - mission()[1]
        self.g.send("native 0223 %d 1" % self.word(0x6F3AC0 + 4 * him))  # nearly beaten; CJ's own blow does it
        end = time.time() + 40
        while time.time() < end and 3290 <= (mission()[2] - mission()[1]) < 4060:
            self.g.send("padhold 800")
            time.sleep(0.1)
            self.g.send("padhold 2800")
            time.sleep(0.15)
        self.g.send("padhold 0")
        self.wait(lambda: mission() and mission()[2] - mission()[1] == home, 60, "the end of the fight")
        self.walks()
        return "fought (script at %d), then back at %d" % (ring, home)

    def play(self, machine, case, secs):
        if machine == "trainer":
            return self.fight()
        name, _, work, counter = MACHINES[machine]
        self.stand(machine)
        if case == "wanted":
            self.g.send("trainer wanted 1")
        if case == "limit":
            self.put(SCRIPT_SPACE + 4 * DAY_WORK, 199.0, "<f")
        for at, v in ((MUSCLE, 1000 if case == "full" else 100), (FAT, 1000 if case == "full" else 0 if case == "tired" else 300),
                      (STAMINA, 1000 if case == "full" else 0 if case == "tired" else 100)):
            self.put(at, float(v), "<f")
        self.tap("triangle", 0.15)
        self.wait(lambda: self.stage() == 2, 10, "sitting down")
        time.sleep(1.5)  # the list of levels
        if case == "menu":
            self.tap("triangle", 0.15)
            self.walks()
            return "left the list"
        self.tap("down", 0.12, 0.3)
        for _ in range(4):  # the list stays until a press is seen: a busy computer can miss a short one
            self.tap("cross", 0.15, 1)
            s = scripts(self.g).get(name)
            if self.stage() != 2 or not s or s[2] - s[1] != LIST[machine]:
                break
        self.wait(lambda: self.stage() == work, 30, "beginning to work")  # the treadmill explains itself for 13 s the first time
        before, begin, most, done = self.stats(), time.time(), 0, self.work(machine)
        ends = begin + (60 if case == "limit" else secs)
        turn = 0
        if self.controls == "pad" and case != "limit":
            self.rhythm(machine, secs if case != "idle" else 0)
        while time.time() < ends and self.stage() == work:
            if self.controls == "pad" and case != "limit" or case == "idle":
                time.sleep(0.02)
                most = max(most, self.var(counter))
                continue
            self.tap("circle" if turn % 2 and machine in ("bench", "dumbbells") else "cross", 0.07, 0.07)
            most = max(most, self.var(counter))
            turn += 1
        spent, after, done = time.time() - begin, self.stats(), self.work(machine) - done
        self.g.send("timing script")  # an ended one would still hold the stick in the middle
        if case == "limit":
            self.wait(lambda: self.stage() != work, 5, "ending when it is enough")
        else:
            time.sleep(2)  # he lets go for a moment
            if self.stage() == work:
                self.tap("triangle", 0.2)
        self.walks()
        text = "%4.1f s, counter %d, muscle %+.1f fat %+.1f stamina %+.1f" % ((spent, most) + tuple(b - a for a, b in zip(before, after)))
        if machine in WORK:
            text += ", work %.0f" % (done + WORK[machine][1] / 4 * (after[2] - before[2]))
        if case == "limit":  # and the machine must not take him again
            self.tap("triangle", 0.15)
            time.sleep(1)
            text += ", then refused" if self.stage() == 0 else ", BUT TOOK HIM AGAIN"
        if case == "wanted":
            self.g.send("trainer wanted 0")
        return text

    def look(self, machine):
        s = scripts(self.g).get(MACHINES.get(machine, ("gymls",))[0])
        return "stage %d, script at %s, locals 20-33 %s, meter %s" % (
            self.stage(), s[2] - s[1] if s else "-", struct.unpack("<14i", guest_bytes(self.g, s[0] + LOCALS + 80, 56)) if s else "-", self.var(8716))

    def free(self, machine):
        """what gets him off: the trainer's rows, in the order a player tries them"""
        out = []
        for what, line in (("Triangle", None), ("unstick", "trainer unstick"), ("teleport", "trainer place Grove Street")):
            if line:
                self.g.send(line)
                time.sleep(4)
            else:
                self.controls = "pad"
                self.tap("triangle", 0.3, 2)
            try:
                self.walks(4)
                return ", ".join(out + [what + " frees him"])
            except Locked as e:
                out.append("%s does not (%s, stage %d)" % (what, e, self.stage()))
        return ", ".join(out)


def main():
    ap = gamectl.hidden_parser(__doc__, 47950, keep=True)
    ap.add_argument("--machines", default=",".join(MACHINES))
    ap.add_argument("--rates", default="30,60,144,0")
    ap.add_argument("--controls", default="pad")
    ap.add_argument("--case", default="plain")
    ap.add_argument("--gym", default="ls", choices=PLACES)
    ap.add_argument("--tries", type=int, default=2)
    ap.add_argument("--secs", type=float, default=8)
    ap.add_argument("--scripts", type=int, default=1)
    ap.add_argument("--without", action="store_true", help="without the repair of the exercise bike (`timing scripts gym 0`)")
    ap.add_argument("--shots")
    a = ap.parse_args()
    os.makedirs(a.data, exist_ok=True)
    locks, gym = 0, None
    try:
        for rate in a.rates.split(","):
            for controls in a.controls.split(","):
                for case in a.case.split(","):
                    for machine in a.machines.split(","):
                        for n in range(a.tries):
                            if gym is None:
                                gym = Gym(a)
                                gym.begin()
                            gym.controls = controls
                            gym.g.send("touch " + ("on" if controls == "touch" else "off"))
                            gym.g.send("timing cap " + rate)
                            time.sleep(1.1)
                            head = "%4s fps (%s) %-5s %-6s %-9s try %d" % (rate, gym.g.perf().get("game_fps", "?"), controls, case, machine, n + 1)
                            try:
                                print("ok     %s: %s" % (head, gym.play(machine, case, a.secs)), flush=True)
                            except Locked as e:
                                locks += 1
                                print("LOCKED %s at %s: %s" % (head, e, gym.look(machine)), flush=True)
                                if a.shots:
                                    gym.g.send("screenshot " + os.path.join(os.path.abspath(a.shots), "%s_%s_%s_%s_%d.png" % (machine, rate, controls, case, n)))
                                print("       " + gym.free(machine), flush=True)
                                gym.g.close()
                                gym = None
    finally:
        if gym:
            gym.g.close()
    print("gym_check: %s" % ("%d LOCKED" % locks if locks else "nobody got stuck"))
    return 1 if locks else 0


if __name__ == "__main__":
    sys.exit(main())
