#!/usr/bin/env python3
"""The four schools with the same pad at every frame rate: does a lesson give the same result at 120 fps as at 30?

    python3 tools/school_check.py --exe build/sa --iso ISO --data EMPTY_DIR [--school driving] [--lessons 1,2] [--rates 30,30,60,120,144,0]

Starts the school's mission from its test save, sends its script to the lesson as "Try again" does and plays the lesson's pad (PADS: game
time in ms, buttons, stick; `timing script`), once per rate, each given twice for the spread. A rate is a frame cap (0: unlimited) or
sN, N whole ms of game time a frame, played at three times the speed (nearly free of chance); s33+11: the pad 11 ms later, for the
spread that comes from when a 30 fps frame sees a button. Printed for each run: the numbers the
script itself worked out (score, position, angle, clock), when the lesson ended, and the farthest the vehicle was from the first run's
path at the same game time. --core 1 / 0: with and without "Draw on a second core". --pad: another pad for one lesson. --out: the traces.
--only NAME,...: `timing phys NAME 0` for these first (does the check see the fault again without the repair?).
Lessons with a way (ROUTES: rings, buoys, cones, a road) are driven by a small autopilot; --replay gives its pad to every rate.
Exit code 1: a score farther from the 30 fps runs than --points, a run that did not end, or one that ended in half the first one's time.
"""
import csv
import math
import os
import socket
import struct
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from mission_start_check import ACTIVE_SCRIPTS, NEVER, PLACE, SCRIPT_SPACE, WAKE, guest_bytes, scripts, start_mission  # noqa: E402

MISSION_LOCALS, TIMER_MS, PLAYER_PED, PED_VEHICLE, NOTHING, PED_FLAGS, IN_VEHICLE, VEHICLES, VEHICLE_SIZE = 0x6F3AC0, 0x66BA14, 0x7095D0, 0x5CC, 0x8, 0x4A4, 0x100, 0x66B91C, 0xA80  # sa_addr.h: kMissionLocals, kTimerMs, kPlayersPed, kPedVehicle
# the buttons of a pad: Cross 4000, Square 8000, R1 0800; flying: L2, R2, R3 (the wheels); the stick's y points down: 1 pulls
GAS, BRAKE, HANDBRAKE, YAW_LEFT, YAW_RIGHT, GEAR = 0x4000, 0x8000, 0x0800, 0x0100, 0x0200, 0x0004


@dataclass
class School:
    """mission: its number in main.scm; menu: the wait of the lesson list; entry: where "Try again" goes; lesson / unlocked: its variables
    ("$" a global's byte offset, "@" a local of the mission); values: what the script worked out, name -> variable;
    lessons: number -> (name, the wait of its own loop, the waits after its end)."""

    mission: int
    menu: int
    entry: int
    lesson: str
    unlocked: str
    values: dict
    lessons: dict


# a lesson a line: number, the wait of its own loop, the waits after its end, name
LESSONS = {
    "driving": """
1 4067 5223 The 360
2 5698 6542 The 180
3 7074 8154 Whip and Terminate
4 7074 8154 Turn Left and Whip
5 8665 9652 Pop and Control
6 10646 11754 Burn and Lap
7 10646 11754 Burn and Lap, other way
8 12275 13250 Cone Coil
9 12275 13250 Cone Coil, other way
10 13788 15150 The 90
11 15691 16759 Wheelie Weave
12 17240 18166 Spin and Go
13 17240 18166 Spin and Go, other way
14 18739 19860 P.I.T. Maneuver
15 20440 22517 Alley Oop
16 23034 24030/24210 City Slicking
""",
    "bike": """
1 1976 3269 The 360
2 3728 4694 The 180
3 5153 6462 The Wheelie
4 8695 9831 Jump and Stop
5 6921 8238 The Stoppie
6 10288 11567 Jump and Stoppie
""",
    "boat": """
1 2637 3629 Basic Seamanship
2 4195 6328 Plot a Course
3 6901 10731 Fresh Slalom
4 11308 12611 Flying Fish
5 13177 19484 Land, Sea and Air
""",
    "flying": """
1 4165 5342 Takeoff
2 5688 6798 Land Plane
3 7144 8329 Circle Airstrip
4 7144 8329 Circle Airstrip, other way
5 8730 10126 Circle Airstrip and Land
6 8730 10126 Circle and Land, other way
7 10596 11610 Helicopter Takeoff
8 11940 12829 Land Helicopter
9 13270 15023 Destroy Targets
10 15490 16826 Loop-the-Loop
11 17168 18406 Barrel Roll
12 19046 19769 Parachute Onto Target
""",
}


def lessons(name):
    parts = (line.split(" ", 3) for line in LESSONS[name].strip().split("\n"))
    return {int(n): (title, int(wait), tuple(int(w) for w in ends.split("/"))) for n, wait, ends, title in parts}


ROAD = {"score": "$1084", "position": "$1068", "angle": "$1064", "penalty": "$1088", "clock": "$1012", "s": "$1204", "1/100": "$1208"}
SCHOOLS = {
    "driving": School(71, 1765, 3661, "$988", "$212", ROAD, lessons("driving")),
    "bike": School(120, 773, 1627, "$988", "$8648", ROAD, lessons("bike")),
    "boat": School(119, 1448, 2136, "$32752", "$7848", {"score": "@168", "ms": "@205", "penalty": "@230", "jump": "@243f"}, lessons("boat")),
    "flying": School(83, 2837, 3793, "@34", "$7808", {"score": "$1084", "position": "$1068", "ms": "$1012", "done": "@235", "failed": "@236"}, lessons("flying")),
}
# the pad of each lesson: from this game time in ms : buttons (hex) : stick x : stick y
PADS = {
    ("driving", 1): "0:c000:1:0",
    ("driving", 2): "0:4000:0:0,3000:800:1:0,4200:8000:0:0",
    ("driving", 3): "0:4000:0:0,1440:800:1:0,2200:4000:0:0,4115:8000:0.6:0",
    ("driving", 4): "0:4000:0:0,1440:800:-1:0,2200:4000:0:0,4115:8000:-0.6:0",
    ("driving", 11): "0:4000:0:0,500:4000:-0.8:0,700:4000:0.8:0,900:4000:0:0,6000:8000:0:0",
    ("driving", 10): "0:4000:0:0,1000:4000:-0.54:0,1300:4000:0:0,3160:800:1:0,3760:8800:-1:0",
    ("driving", 12): "0:8000:0:0,2050:8000:1:0,3080:4000:-1:0,3650:4000:0:0,4930:8000:0:0",
    ("driving", 13): "0:8000:0:0,2050:8000:-1:0,3080:4000:1:0,3650:4000:0:0,4930:8000:0:0",
    ("driving", 15): "0:4000:0:0,6000:8000:0:0",
    ("bike", 1): "0:c000:1:0",
    ("bike", 2): "0:4000:0:0,1000:4000:-0.9:0,1400:4000:0.9:0,1800:4000:0:0,3650:8000:1:0,4250:c000:1:0,4850:4000:1:0,5650:4000:0:0,8200:8000:0:0",
    ("bike", 3): "0:4000:0:0,2700:4000:0:1,3300:4000:0:0.2,3900:4000:0:0,4300:8000:0:0",
    ("bike", 4): "0:4000:0:0,6300:8000:0:0",
    ("bike", 5): "0:4000:0:0,3000:8000:0:-1,3200:0:0:-1,3400:8000:0:-1,3500:0:0:-1,4250:0:0:0,4700:4000:0:0,5800:8000:0:0",
    ("bike", 6): "0:4000:0:0,3500:8000:0:-1",
    ("boat", 1): "0:4000:0:0,6500:8000:0:0,8800:0:0:0",
}


# lessons that need a driver, each table with its own (DRIVERS). Cars on a course of cones: points in the car's own frame at the start (m to
# the right, m ahead), joined by a smooth curve; bends as fast as `Car` allows, "about": turned round
# on the handbrake there; the end: stop there.
COURSES = {
    ("driving", 5): ((0, 20), (0, 44), (0.8, 56), (2.1, 68), (2.1, 78), (0.8, 89), (0, 97), (0, 104.5)),
    ("driving", 8): ((1.8, 20), (-3.2, 40), (2.2, 60), (2.8, 72), (2.8, 83), "about", (-2.8, 78), (-1.6, 70), (2.2, 60), (-3.2, 40), (1.8, 20), (0, 0)),
}
COURSES["driving", 9] = tuple(p if p == "about" else (-1 - p[0] if p[1] else 0, p[1]) for p in COURSES["driving", 8])  # the other way round
# five times round a row of cones: to the right or left of its middle (m), the ends to turn at
LAPS = {("driving", 6): (1, 4.0, 44.5, 1.5), ("driving", 7): (-1, -4.0, 44.5, 1.5)}
TRIPS = {("driving", 16): ((-1724.3, 1294.0, 6.0),)}
WAY_MOD = "schoolway"
PITS = {("driving", 14): ("the other car",)}
ROUTES = {}  # all of them, below
# boats: the middle of each pair of buoys in the boat's own frame at the start; "w": in the world; "via": no buoys there
WATERS = {
    ("boat", 2): ((7, 75), (62, 137), (155, 120), (245, 70), (295, -10), (370, -150), (330, -312), (220, -290)),
    ("boat", 3): ((7, 100), (47, 195), (-7, 295), (140, 327), (215, 377), (202, 465), (187, 570), (95, 577), (7, 507), (-90, 577), (-155, 492), (-235, 422),
                  (-140, 322), (-35, 212), (7, 100)),
    ("boat", 4): (("via", "w", -2322, 2240), ("via", "w", -2370, 2120), ("via", "w", -2390, 2036), ("w", -2167.6, 1955.3), ("w", -1838, 1835)),  # the ramp, straight on
    ("boat", 5): ((17, 100), (-40, 165), (-110, 180), (-179, 260), (-179, 360), (-187, 500), (-40, 600), ("w", -2682, 1945), ("w", -2682, 1608), ("w", -2682, 1532),
                  ("w", -2552, 1488), ("w", -2452, 1488), ("w", -2352, 1468), ("w", -2277.5, 1549), ("w", -2327.5, 1649), ("w", -2277.5, 1749), ("w", -2137, 1815),
                  ("w", -2037, 1755), ("w", -1937, 1835), ("w", -1807, 1795), ("w", -1839.5, 1907.5), ("w", -1886.5, 2071)),
}
# flying: the rings, in the world (north, east, height), and what stands behind them; "land": down on the strip and stop
RING = lambda side: tuple((-983.79 + 350 * math.cos(math.radians(d)), 2502.31 + side * 350 * math.sin(math.radians(d)), 147.09)  # noqa: E731
                          for d in (-90, -150, 150, 90))
ROUND = lambda side: ((-383.79, 2502.31, 147.09), (-683.79, 2502.31 - side * 300, 147.09)) + RING(side) + ((-683.79, 2502.31 + side * 300, 147.09),)  # noqa: E731
DOWN = lambda side: ((-363.79, 2502.31, 117.09), (-210, 2502.31 - side * 35, 66), (-80, 2502.31 - side * 8, 34), (-10, 2502.31, 26), "land")  # noqa: E731  aslant through the last ring: a high thing at (-436, 2506) stands before it
FLIGHTS = {
    1: ((-383.79, 2502.31, 147.09), (-683.79, 2502.31, 127.09), (-1033.79, 2502.31, 157.09), (-1500, 2502.31, 157)),
    2: ((-81.36, 2502.31, 33.3), (60, 2502.31, 19), "land"),
    3: ROUND(1) + ((-383.79, 2502.31, 147.09), (100, 2502, 147)), 4: ROUND(-1) + ((-383.79, 2502.31, 147.09), (100, 2502, 147)),
    5: ROUND(1) + DOWN(1),
    6: ROUND(-1) + ((-470, 2402, 140),) + DOWN(-1),  # over a hill
}
# with the helicopter: the height to climb to, where to; the middle of the pad
HOVERS = {("flying", 7): ((321.0, 2502.31, 148.0), (-179.0, 2502.31, 137.0)), ("flying", 8): ((308.0, 2502.31, 17.07, "land"),)}

TARGETS = {("flying", 9): ((418.5, 2502.31, 18.5), (378.5, 2502.31, 18.5), (338.5, 2502.31, 18.5), (308.0, 2502.31, 17.07, "land"))}
STUNTS = {("flying", n): ((177.28, 2502.31, 80), kind, (377.28, 2492, 72), (700, 2502.31, 80))  # it comes out of the roll to the right and too high
           for n, kind in ((10, "loop"), (11, "roll"))}

CHUTES = {("flying", 12): ((177.28, 2502.31, 15.5),)}


def pad_text(steps):
    return ",".join("%d:%x:%g:%g" % (ms, b, x, y) for ms, b, x, y in steps)


class Run:
    """One hidden game in one school."""

    def __init__(self, g, name, off):
        self.g, self.name, self.s, self.known, self.pool = g, name, SCHOOLS[name], 0, ThreadPoolExecutor(6)
        g.boot()
        for line in ("menu close", "trainer time 12 0 freeze", "trainer weather 1") + tuple("timing phys %s 0" % n if "=" not in n else "timing phys " + n.replace("=", " ") for n in off):
            g.send(line)
        g.send("timing cap 60")
        self.open()

    def open(self):
        """The school from its door to its list."""
        g = self.g
        for left in (3, 2, 1, 0):  # after a visit that ended with a pass its script goes on for a while
            if start_mission(g, self.s.mission):
                break
            if not left:
                raise TimeoutError("mission %d did not start" % self.s.mission)
            time.sleep(4)
        begin, seen, press = time.time(), [], 5.0
        while not self.at_menu():
            at, spent = self.place(), time.time() - begin
            seen += [at] * (at not in seen[-1:])
            if at < 0 and len(seen) > 1:  # the first visit is the opening scene alone
                seen, press = [], 1e9
                if not start_mission(g, self.s.mission):
                    raise TimeoutError("mission %d did not start again" % self.s.mission)
                continue
            if spent > 150:
                raise TimeoutError("the lesson list never came, the script was at %s" % seen)
            if spent > press:  # the opening scene
                g.send("press Shift 150")
                press = spent + 3
            time.sleep(0.1)
        while not (v := self.script()) or v[2] - v[1] != self.s.menu + 4:  # in one look: not in the middle of its turn
            time.sleep(0.02)
        self.depth = v[4]  # the whole mission is one subroutine of its script

    def script(self):
        return next((v for v in scripts(self.g).values() if v[3]), None)

    def place(self):
        """where the school's script is, -1: it has ended"""
        if self.known and struct.unpack("<I", guest_bytes(self.g, ACTIVE_SCRIPTS, 4))[0] == self.known:  # the newest stands first
            base, at = struct.unpack("<II", guest_bytes(self.g, self.known + 0x10, 8))
            return at - base
        v = self.script()
        self.known = v[0] if v else 0
        return v[2] - v[1] if v else -1

    def at_menu(self):
        return self.place() == self.s.menu + 4

    def to_menu(self):
        """Out of a lesson as a player leaves it: Triangle, the script takes him out of the vehicle."""
        loops = {w + 4 for v in self.s.lessons.values() for w in (v[1],) + v[2]}
        end, press, there = time.time() + 60, 0.0, time.time()
        while not self.at_menu():
            there = time.time() if self.place() >= 0 else there
            if time.time() - there > 4:  # the last lesson passed: the visit is over
                return self.open()
            if time.time() > end:
                raise TimeoutError("no way back to the list, the script stands at %d" % self.place())
            if time.time() > press and self.place() in loops:  # never once it is under way: Triangle in the list leaves the school
                time.sleep(0.3)
                if self.place() in loops:
                    self.g.send("padhold 1000")
                    time.sleep(0.12)
                    self.g.send("padhold 0")
                    press = time.time() + 4
            time.sleep(0.05)

    def look(self, more=()):
        """The game's time and the script's place (self.time, self.at) and the bytes at `more`, asked for together: a question waits for
        the next frame, all that wait then are answered in it."""
        first, script, now, *rest = self.pool.map(lambda q: guest_bytes(self.g, *q), ((ACTIVE_SCRIPTS, 4), (self.known + 0x10, 8), (TIMER_MS, 4)) + tuple(more))
        self.time, (base, at) = struct.unpack("<I", now)[0], struct.unpack("<II", script)
        self.at = at - base if struct.unpack("<I", first)[0] == self.known else self.place()
        return rest

    def ref(self, var):
        n = int(var[1:].rstrip("f"))
        return SCRIPT_SPACE + n if var[0] == "$" else MISSION_LOCALS + 4 * n

    def get(self, var):
        return struct.unpack("<f" if var.endswith("f") else "<i", guest_bytes(self.g, self.ref(var), 4))[0]

    def put(self, address, value):
        self.g.send("poke 0x%x %s" % (address, struct.pack("<I", value).hex()))

    def now(self):
        return struct.unpack("<I", guest_bytes(self.g, TIMER_MS, 4))[0]

    def to_lesson(self, n):
        """From the list the script goes where "Try again" sends it: outside its subroutines it is put to sleep, moved, woken."""
        if self.place() < 0:  # a lesson can end the visit: the plane left on the strip
            self.open()
        self.to_menu()
        end = time.time() + 30
        while True:
            v = self.script()
            if not v:
                raise RuntimeError("the school's mission ended")
            self.put(v[0] + WAKE, NEVER)
            h = guest_bytes(self.g, v[0], 0xE0)
            if struct.unpack_from("<H", h, 0x38)[0] == self.depth and not struct.unpack_from("<I", h, WAKE)[0] < NEVER:
                break
            self.put(v[0] + WAKE, 0)
            if time.time() > end:
                raise TimeoutError("the script never leaves its subroutine at %d" % self.place())
            time.sleep(0.05)
        self.put(self.ref(self.s.unlocked), len(self.s.lessons))
        self.put(self.ref(self.s.lesson), n)
        self.put(v[0] + PLACE, v[1] + self.s.entry)
        self.put(v[0] + WAKE, 0)
        want, end = self.s.lessons[n][1] + 4, time.time() + 60
        while self.place() != want:
            if time.time() > end:
                raise TimeoutError("lesson %d never began, the script stands at %d" % (n, self.place()))
            time.sleep(0.1)

    def play(self, n, rate, pad, csv_path, limit):
        """One lesson at one rate: (the script's numbers, the ms it took or None, the trace)."""
        g, (rate, _, late), self.lesson = self.g, rate.partition("+"), n
        if late and isinstance(pad, str):
            pad = ",".join("%d:%s" % (int(ms) + (int(late) if int(ms) else 0), rest) for ms, rest in (step.split(":", 1) for step in pad.split(",")))
        g.send("timing script")
        g.send("timing step %d" % (8 if (self.name, n) in CHUTES else 33))  # the jump begins at once: not too deep when the driver takes over
        self.to_lesson(n)
        time.sleep(0.05 if (self.name, n) in CHUTES else 0.3)  # he falls already
        g.send("timing step 0")
        g.send("timing cap %s" % (rate if rate[0] != "s" else round(3000 / int(rate[1:]))))  # whole ms, played at three times the speed
        g.send("timing step %s" % (rate[1:] if rate[0] == "s" else 0))
        time.sleep(0.1 if (self.name, n) in CHUTES else 0.8)
        driver = next((d for table, d in ((COURSES, Car), (LAPS, Lap), (TRIPS, Trip), (PITS, Pit), (WATERS, Boat), (CHUTES, Chute), (STUNTS, Stunt), (HOVERS, Hover), (TARGETS, Gunship)) if (self.name, n) in table), Flight if self.name == "flying" else Route)
        route = driver(self, pad) if isinstance(pad, tuple) else None
        g.send("timing script " + (pad if not route else "0:0:0:0"))
        g.send("timing hold %d" % (30 if route else 0))  # the game waits for the driver, a decision each 30 ms of game time
        clock = self.ref(self.s.values.get("clock", self.s.values.get("ms")))
        told = self.ref(self.s.values["done"]) if "done" in self.s.values else NOTHING  # done, failed
        g.send("timing trace 100000 m:0,m:4,m:8,m:10,m:14,m:18,m:20,m:24,m:28,a:%x,v:50,v:54,v:58,a:%x,a:%x,a:%x,a:%x" % (
            clock, told, told + 4, ACTIVE_SCRIPTS, self.known + 0x14) + "".join("," + w for w in (route.more if route else ()) + ((g.watch,) if g.watch else ())))
        self.look()
        begin, over, here, ends = self.time, None, None, [w + 4 for w in self.s.lessons[n][2]]
        base = struct.unpack("<I", guest_bytes(g, self.known + 0x10, 4))[0]
        while over is None and self.time - begin < limit:
            if route:  # sets the pad and sees the newest frame in one question
                if not (row := route.ask()) or int(row[1]) == self.time:
                    continue
                self.time, done, script = int(row[1]), any(row[23:25]), [struct.unpack("<I", struct.pack("<f", v))[0] for v in row[25:27]]
                place = script[1] - base if script[0] == self.known else self.s.entry  # another script is the newest: nothing seen
                if here and math.dist(here, row[4:7]) > 100:  # the visit is over: he stands outside the school
                    over = self.time - begin
                    break
                here = row[4:7]
            else:
                *_, done = self.look(((told, 8),))
                place, done = self.at, any(done)
            if place in ends or done or self.s.entry < place < self.s.entry + 60 or place < 0:  # its end, or failed: it begins again
                over = self.time - begin
            elif route:
                route.tick()
        if route:
            route.hang_up()
            g.send("timing script")  # the gas is also "Try again"
            self.driven = pad_text([(max(t - begin + 33, 0),) + pad for t, pad in route.log])  # acts from the next frame on
            with open(csv_path + ".pad", "w") as f:
                f.write(self.driven.replace(",", "\n"))
        g.send("timing script")
        g.send("timing tracedump " + csv_path)
        g.send("timing trace 0")
        return {k: self.get(v) for k, v in self.s.values.items()}, over, load(csv_path)


class Route:
    """Drives along a way: stick to a point ahead on it, gas and brake to its speed. Each decision is one pad script that holds."""
    more = ()  # what else a driver sees: more of the trace's columns, from row[27] on

    def __init__(self, run, points):
        self.start(run)
        m = struct.unpack("<16f", run.look(((self.mat, 64),))[0])
        right, ahead, here = m[0:3], m[4:7], m[12:15]
        world = [(here[0], here[1], points[0][2])] + [(here[0] + x * right[0] + y * ahead[0], here[1] + x * right[1] + y * ahead[1], v) for x, y, v in points]
        self.way = []  # a point each m
        for (x, y, _), (x2, y2, v) in zip(world, world[1:]):
            n = max(1, int(math.hypot(x2 - x, y2 - y)))
            self.way += [(x + (x2 - x) * i / n, y + (y2 - y) * i / n, v) for i in range(n)]
        self.way.append(world[-1])

    def start(self, run):
        self.run, self.at, self.done, self.last, self.log, self.line = run, 0, False, (0, 0, 0), [], None
        ped = struct.unpack("<I", guest_bytes(run.g, PLAYER_PED, 4))[0]
        flags, vehicle = struct.unpack("<I", guest_bytes(run.g, ped + PED_FLAGS, 4))[0], struct.unpack("<I", guest_bytes(run.g, ped + PED_VEHICLE, 4))[0]
        self.mat = struct.unpack("<I", guest_bytes(run.g, (vehicle if flags & IN_VEHICLE else ped) + 0x14, 4))[0]

    def ask(self):
        """Holds the pad and takes the newest frame of the trace: matrix, speed m/s, turning rad/s. One connection for the whole way (a new
        one costs half a second on some computers); the game listens to nobody else until hang_up."""
        if not self.line:
            self.line = socket.create_connection(("127.0.0.1", self.run.g.port), timeout=60).makefile("rw", encoding="utf-8", newline="\n")
        self.line.write("timing script 0:%x:%g:%g\n" % self.last)
        self.line.flush()
        row = [float(v) for v in self.line.readline().partition(" steps=1 ")[2].split(",") if v]
        if row:
            x, y, z, *speed = row[4:10]
            w = row[10:]
            self.told = w[17:]
            self.state = w[0:3] + [0] + w[3:6] + [0] + w[6:9] + [0, x, y, z, 1], [50 * v for v in speed], [50 * v for v in w[10:13]]
        return row

    def follow(self, reach):
        """where on the way it is now; its place, speed and speed ahead"""
        m, v, _ = self.state
        x, y = m[12:14]
        near = range(self.at, min(self.at + reach, len(self.way)))
        self.at = min(near, key=lambda i: math.hypot(self.way[i][0] - x, self.way[i][1] - y))
        return x, y, math.hypot(v[0], v[1]), v[0] * m[4] + v[1] * m[5]

    def off(self, goal):
        """how far the goal is to the right of the nose, rad"""
        m = self.state[0]
        dx, dy = goal[0] - m[12], goal[1] - m[13]
        return math.atan2(dx * m[0] + dy * m[1], dx * m[4] + dy * m[5])

    def tick(self):
        m = self.state[0]
        x, y, speed, forward = self.follow(12)
        left = len(self.way) - 1 - self.at
        tx, ty, want = self.way[min(self.at + 2 + int(speed * 0.3), len(self.way) - 1)]
        side, front = (tx - x) * m[0] + (ty - y) * m[1], (tx - x) * m[4] + (ty - y) * m[5]
        stick = max(-1.0, min(1.0, 2.8 * math.atan2(side, max(front, 0.1)))) if left > 1 else 0.0
        self.done = self.done or left <= max(1, speed * speed / 16)
        pad = BRAKE if self.done and forward > 0.3 else 0 if self.done else GAS if speed < want else BRAKE if speed > want + 3 else 0
        self.steer(pad, self.live(stick), 0)

    def hang_up(self):
        if self.line:
            self.line.close()
            self.line = None

    @staticmethod
    def live(u):
        """The stick for the share u of its way that counts: the game takes the first 0.3 as nothing."""
        return 0 if abs(u) < 0.04 else round(math.copysign(0.3 + 0.7 * min(abs(u), 1), u), 2)

    def steer(self, *now):
        if now != self.last:
            self.last = now
            self.log.append((self.run.time, now))


class Car(Route):
    """Drives a car along a smooth curve through the points: the speed from its bends and from what the brakes can do before them."""
    side, brakes, top, near, gain, ends = 16.0, 11.0, 40.0, 3.0, 2.2, 0.0  # m/s^2 across and along, m/s; how far ahead it looks; how fast at the end
    slide, free = 0.45, 1.7  # the handbrake: s before the place, rad left where the gas comes again

    def __init__(self, run, points):
        self.start(run)
        m = struct.unpack("<16f", run.look(((self.mat, 64),))[0])
        world = [p if p == "about" else (m[12] + p[0] * m[0] + p[1] * m[4], m[13] + p[0] * m[1] + p[1] * m[5]) for p in ((0, 0),) + points]
        cut = world.index("about") if "about" in world else len(world)
        self.side_out = -1 if points[0][0] > 0 else 1
        self.back, self.turns = world[cut + 1:], False
        self.lay(world[:cut])

    def lay(self, points):
        """the way: a point each half m, (x, y, speed)"""
        p, way = [points[0]] + points + [points[-1]], []
        for a, b, c, d in zip(p, p[1:], p[2:], p[3:]):
            n = max(1, int(2 * math.dist(b, c)))
            for t in (i / n for i in range(n)):
                way.append(tuple(0.5 * (2 * b[k] + (c[k] - a[k]) * t + (2 * a[k] - 5 * b[k] + 4 * c[k] - d[k]) * t * t + (3 * b[k] - a[k] - 3 * c[k] + d[k]) * t ** 3) for k in (0, 1)))
        way.append(points[-1])
        speed = [self.top] * len(way)
        for i in range(5, len(way) - 5):
            a, b, c = way[i - 5], way[i], way[i + 5]
            bend = abs(math.remainder(math.atan2(c[1] - b[1], c[0] - b[0]) - math.atan2(b[1] - a[1], b[0] - a[0]), math.tau)) / max(math.dist(a, c) / 2, 0.5)
            speed[i] = min(self.top, math.sqrt(self.side / max(bend, 1e-3)))
        speed[-1] = self.ends if not self.back else self.top
        for i in range(len(way) - 2, -1, -1):
            speed[i] = min(speed[i], math.sqrt(speed[i + 1] ** 2 + 2 * self.brakes * math.dist(way[i], way[i + 1])))
        self.way = [(x, y, v) for (x, y), v in zip(way, speed)]

    def tick(self):
        m, _, turning = self.state
        x, y, speed, forward = self.follow(16)
        if self.back and len(self.way) - self.at < 2 * self.slide * speed:
            self.turns = True
        if self.turns:
            off = self.off(self.back[1])
            if abs(off) > self.free:
                return self.steer(HANDBRAKE, self.side_out, 0)
            self.turns, (back, self.back), self.at = False, (self.back, ()), 0
            self.lay([(x, y)] + back)
        end = len(self.way) - 1
        goal = self.way[min(self.at + int(2 * (self.near + 0.22 * speed)), end)]
        want = self.way[min(self.at + int(0.12 * speed), end)][2]
        off = self.off(goal)
        self.done = not self.ends and (self.done or self.at >= end - 1)
        if self.done:
            return self.steer(BRAKE if forward > 0.3 else 0, 0, 0)
        pad = GAS if speed < want else BRAKE if speed > want + 1.5 else 0
        if end - self.at < 8 and forward < 2:
            pad = GAS
        self.steer(pad, self.live(max(-1.0, min(1.0, self.gain * off + 0.12 * turning[2]))), 0)


class Trip(Car):
    """Drives through the town by the way the game's own roads give, and back. The streets are emptied: the lesson's own cars stop
    this pilot, who does not look out for them, somewhere else in each run."""
    traffic = False
    side, brakes, top, near, gain, ends = 15.0, 11.0, 60.0, 4.0, 2.2, 9.0

    def __init__(self, run, points):
        self.start(run)
        m = struct.unpack("<16f", run.look(((self.mat, 64),))[0])
        self.turns, self.side_out = False, 1
        run.g.send("timing hold 0")
        self.hills = []  # x, y, m/s
        there, back = (self.roads(run.g, a, b) for a, b in ((m[12:15], points[0]), (points[0], m[12:15])))
        for command in () if self.traffic else ("01EB 0", "0395 %d %d %d 300 1" % m[12:15]):  # SET_CAR_DENSITY_MULTIPLIER, CLEAR_AREA
            if not (answer := run.g.send("native " + command)).startswith("ok"):
                raise OSError("no empty streets: " + answer[:120])
        run.g.send("timing hold 30")
        self.back = back + [m[12:14]]
        self.lay([m[12:14]] + there + [points[0][:2]])
        self.back, self.next, self.stood = [], [points[0][:2]] + self.back, None

    def tick(self):
        m, v, turning = self.state
        now, speed = self.run.time, math.hypot(v[0], v[1])
        if speed > 2 or self.stood is None:
            self.stood = now
        if self.next and math.dist(m[12:14], self.next[0]) < 3.5:  # there: the way back, without a stop: a car that stands ends the lesson
            self.lay([m[12:14]] + self.next[1:])
            self.next, self.at = None, 0
        if now - self.stood > 300:  # against something: back from it, the other lock
            if now - self.stood > 1800:
                self.stood = now
            return self.steer(BRAKE, 1 if self.at % 2 else -1, 0)
        super().tick()

    def roads(self, g, a, b):
        def lua(code):
            answer = g.send("lua exec %s %s" % (WAY_MOD, code), 60)
            if not answer.startswith("ok"):
                raise OSError("lua exec: " + answer[:200])
            return answer[3:]
        n = int(float(lua("local why WAY, why = map.route(%g, %g, %g, %g, %g, %g) return WAY and #WAY or why" % (tuple(a) + tuple(b)))))
        got = "".join(lua("local s = '' for i = %d, %d do local p = WAY[i] s = s .. string.format('%%.1f,%%.1f,%%.1f;', p.x, p.y, p.z) end return s" % (i, min(n, i + 9))) for i in range(1, n + 1, 10))
        p = [tuple(float(v) for v in p.split(",")) for p in got.split(";") if "," in p]
        climbs = [(d[2] - c[2]) / max(math.dist(c[:2], d[:2]), 1) for c, d in zip(p, p[1:])]
        for q, r, c, d in zip(p[1:], p, climbs, climbs[1:]):  # over the top of a hill: not so fast that it flies
            if c - d > 0.08:
                self.hills.append((q[0], q[1], max(12.0, math.sqrt(20.0 * math.dist(q[:2], r[:2]) / (c - d)))))
        return [q[:2] for q in p]

    def lay(self, points):
        super().lay(points)
        for x, y, top in self.hills:
            at = min(range(len(self.way)), key=lambda i: math.hypot(self.way[i][0] - x, self.way[i][1] - y))
            for i in range(max(0, at - 80), min(len(self.way), at + 40)):
                far = max(0, at - i - 10) / 2
                self.way[i] = self.way[i][:2] + (min(self.way[i][2], math.sqrt(top * top + 2 * self.brakes * far)),)


class Lap(Route):
    """Up and down on both sides of a row of cones, full gas; the car turns about on the handbrake at each end."""
    slide, offset, free, gain = 0.45, 3.5, 1.7, 5.0  # s before the end; m from the row; rad left where the gas comes again

    def __init__(self, run, how):
        self.start(run)
        self.home = struct.unpack("<16f", run.look(((self.mat, 64),))[0])
        self.side, self.row, *self.ends = how
        self.up, self.turns = True, False

    def tick(self):
        m, v, turning = self.state
        h, dx, dy = self.home, m[12] - self.home[12], m[13] - self.home[13]
        x, y = dx * h[0] + dy * h[1], dx * h[4] + dy * h[5]
        speed = v[0] * h[4] + v[1] * h[5]
        nose = math.atan2(m[4] * h[0] + m[5] * h[1], m[4] * h[4] + m[5] * h[5])  # 0 up the course, to the right more than 0
        if not self.turns:
            left = self.ends[0] - y if self.up else y - self.ends[1]
            self.turns = left < self.slide * abs(speed)
            self.up ^= self.turns
        want = 0 if self.up else math.pi
        off = math.remainder(want - nose, math.tau)
        if self.turns:
            self.turns = abs(off) > self.free
            return self.steer(HANDBRAKE, self.side, 0)
        lane = self.row - self.side * self.offset * (1 if self.up else -1)
        off = math.remainder(want + (1 if self.up else -1) * math.atan2(lane - x, 12) - nose, math.tau)
        self.steer(GAS, self.live(max(-1.0, min(1.0, self.gain * off + 0.12 * turning[2]))), 0)


class Pit(Route):
    """The P.I.T. Maneuver: beside the other car's rear, then into it, until that car has turned round."""

    def __init__(self, run, _):
        self.start(run)
        word = lambda at: struct.unpack("<I", guest_bytes(run.g, at, 4))[0]  # noqa: E731
        car = word(word(VEHICLES)) + (word(SCRIPT_SPACE + 784) >> 8) * VEHICLE_SIZE  # $196
        at = word(car + 0x14)
        self.more = tuple("a:%x" % (at + n) for n in (0x30, 0x34, 0x10, 0x14)) 
        self.ram, self.seen = False, []

    def tick(self):
        m, v, turning = self.state
        x, y, ax, ay = self.told[:4]
        rx, ry = m[12] - x, m[13] - y
        beside, along = rx * ay - ry * ax, rx * ax + ry * ay  # in the other car's frame: to its right, ahead of it
        speed = v[0] * m[4] + v[1] * m[5]
        self.seen = self.seen[-7:] + [(self.run.time, x, y)]  # its speed is not kept in the car as long as it follows its road: from its places
        theirs = 1000 * math.dist(self.seen[0][1:], (x, y)) / max(self.run.time - self.seen[0][0], 1)
        self.ram = self.ram or along > self.overlap
        if self.ram:
            goal, want = (x - 0.5 * ax, y - 0.5 * ay), 100
        else:
            ahead = along + 7
            goal, want = (x + self.gap * ay + ahead * ax, y - self.gap * ax + ahead * ay), theirs + (9 if along < -9 else 5)
        off = self.off(goal)
        self.steer(GAS if speed < want else BRAKE if speed > want + 3 else 0, self.live(max(-1.0, min(1.0, 2.5 * off + 0.15 * turning[2]))), 0)

    # m beside it. At 33 ms frames 1.85 to 2.3 pass, at 4 ms only about 2.1 to 2.25 (tyre repair or not: a hit in short frames goes less deep)
    gap, overlap = 2.15, -2.0


class Boat(Route):
    """Drives a boat from one pair of buoys to the next, in the order the script asks for them: it goes on when the script does."""
    more = tuple("a:%x" % (MISSION_LOCALS + 4 * n) for n in (198, 199, 195, 196))  # the pair the script waits for
    slides, gain, calm, cut, turns, back = 0.6, 3.0, 0.8, 0.4, 18, 30  # one boat's ways; the others': HULLS
    HULLS = {("boat", 2): dict(calm=0.5, cut=4, back=15), ("boat", 4): dict(calm=0.5)}
    loose = 12  # m before the ramp: no steering from here on

    def __init__(self, run, points):
        self.start(run)
        m = struct.unpack("<16f", run.look(((self.mat, 64),))[0])
        self.via = [p[0] == "via" for p in points]
        self.gates = [p[1:] if p[0] == "w" else (m[12] + p[0] * m[0] + p[1] * m[4], m[13] + p[0] * m[1] + p[1] * m[5]) for p in (q[1:] if q[0] == "via" else q for q in points)]
        self.begin, self.jump = m[12:14], any(self.via)
        self.__dict__.update(self.HULLS.get((run.name, run.lesson), {}))

    def tick(self):
        m, v, turning = self.state
        x, y, speed = m[12], m[13], math.hypot(v[0], v[1])
        a, b, c, d = self.told[:4]
        middle = ((a + c) / 2, (b + d) / 2)
        ahead = range(self.at, min(self.at + 3, len(self.gates)))
        self.at = next((i for i in ahead if math.dist(self.gates[i], middle) < 6), self.at)
        if self.via[self.at] and math.dist(self.gates[self.at], (x, y)) < 25:
            self.at += 1
        gate = self.gates[self.at]
        if self.jump and (m[14] > 1.5 or not self.via[self.at] and math.dist(gate, (x, y)) < self.loose):  # up the ramp, in the air
            return self.steer(GAS, 0, 0)
        before = self.gates[self.at - 1] if self.at else self.begin
        after = self.gates[self.at + 1] if self.at + 1 < len(self.gates) else gate
        away = math.dist(gate, (x, y))
        way = (math.atan2(gate[1] - before[1], gate[0] - before[0]), math.atan2(after[1] - gate[1], after[0] - gate[0]))
        bend = 0.0 if after == gate else math.remainder(way[1] - way[0], math.tau)
        through = way[0] + bend * 0.5  # the direction to pass in: a pair of buoys straight between them, the ramp straight on
        if self.jump and not self.via[self.at]:
            through = way[1]
        elif not self.via[self.at] and math.dist(gate, middle) < 6:
            across = math.atan2(d - b, c - a) + math.pi / 2
            across += 0 if math.cos(across - through) > 0 else math.pi
            through = across + max(-self.cut, min(self.cut, math.remainder(through - across, math.tau)))
        left = (gate[0] - x) * math.cos(through) + (gate[1] - y) * math.sin(through)
        back = max(away - 60, 0) if self.jump and not self.via[self.at] else left - 8 - 0.9 * speed if left > 0 and len(self.gates) == 15 else min(away * (0.4 if self.back > 20 else 0.25), self.back)
        aim = (gate[0] - back * math.cos(through), gate[1] - back * math.sin(through))
        nose = math.atan2(m[5], m[4])
        goes = nose + self.slides * math.remainder(math.atan2(v[1], v[0]) - nose, math.tau) if speed > 4 else nose
        off = math.remainder(math.atan2(aim[1] - y, aim[0] - x) - goes, math.tau)  # to the left: more than 0
        stick = max(-1.0, min(1.0, -self.gain * off + self.calm * turning[2]))
        want = 100 if self.jump or len(self.gates) == 8 else 28 if away > 1.5 * speed and abs(off) < 0.4 else 27 - 12 * min(max(abs(math.remainder(way[1] - through, math.tau)) if after != gate else 0, abs(off)), 1.2) / 1.2
        self.steer(GAS if speed < want or abs(off) > 0.25 and speed < self.turns else BRAKE if speed > want + 4 and abs(off) < 0.25 else 0, self.live(stick), 0)  # without its screw it hardly steers


class Flight(Route):
    """Flies a plane through points of the world: bank to the bearing, nose to the climb; behind the last one it lands."""

    def __init__(self, run, points):
        self.start(run)
        self.way, self.gear, self.begin = points, 0, run.look(((self.mat + 0x30, 12),))[0]
        self.begin = struct.unpack("<3f", self.begin)

    def tick(self):
        m, v, turning = self.state
        here, speed = m[12:15], math.sqrt(sum(c * c for c in v))
        goal = self.way[self.at]
        while goal != "land" and self.at + 1 < len(self.way):
            before = self.way[self.at - 1] if self.at else self.begin
            if (goal[0] - here[0]) * (goal[0] - before[0]) + (goal[1] - here[1]) * (goal[1] - before[1]) > 0:
                break  # not past it yet
            self.at += 1
            goal = self.way[self.at]
        down = goal == "land"
        slow = len(self.way) > 11 and self.at > 5  # after the rings down on the strip
        x, y, z = (here[0] + (80 if slow else 200) * (1 if self.way[0][0] > -200 or self.at > 3 else -1), 2502.31, 17.5) if down else goal
        away = max(math.hypot(x - here[0], y - here[1]), 1)
        if not down:  # aims behind the ring where the way goes on straight, or the nose swings at the ring itself
            before = self.way[self.at - 1] if self.at else self.begin
            after = self.way[self.at + 1] if self.at + 1 < len(self.way) and self.way[self.at + 1] != "land" else goal
            leg, on = (goal[0] - before[0], goal[1] - before[1]), (after[0] - goal[0], after[1] - goal[1])
            size = (math.hypot(*leg) or 1) * (math.hypot(*on) or 1)
            if (leg[0] * on[0] + leg[1] * on[1]) / size > 0.95 or after == goal:
                x, y = x + 100 * leg[0] / math.hypot(*leg), y + 100 * leg[1] / math.hypot(*leg)
        side, front = ((x - here[0]) * m[5] - (y - here[1]) * m[4]), ((x - here[0]) * m[4] + (y - here[1]) * m[5])
        turn = math.atan2(side, front)
        bank, nose = math.asin(max(-1, min(1, -m[2]))), math.asin(max(-1, min(1, m[6])))
        rolling, pitching = sum(a * b for a, b in zip(turning, m[4:7])), sum(a * b for a, b in zip(turning, m[0:3]))
        climb = max(-0.14, min(0.38, 0.02 * (speed - 20), (1.5 if here[2] < z else 1) * math.atan2(z - here[2], away))) if goal != "land" and goal[2] > 25 else max(-0.17, 0.02 - max(here[2] - 17.3, 0) / 50) if slow else 0.05 - max(here[2] - 17.3, 0) / 60  # a long flare
        if len(self.way) > 6 and 0 < self.at < len(self.way) - 2:  # round the rings: the way of the plane counts, not its nose
            climb = max(-0.2, min(0.3, math.atan2(z - here[2], min(away, 150))))
            climb += 0.8 * (climb - v[2] / max(speed, 1))
        grounded = here[2] < (18.5 if down else 22) and (down or speed < 25)
        roll = 0.0 if grounded else max(-1, min(1, max(-1.15, min(1.15, 2.2 * turn)) - bank - 0.35 * rolling))
        pull = 0.0 if grounded else max(-1, min(1, 2.2 * (climb - nose) + 0.8 * abs(bank) - 1.1 * pitching))
        pad = (BRAKE if here[2] < 19.5 or speed > 34 else 0) if down else GAS if speed < (35 if slow else 44 if goal[2] > 50 and self.at else 90 if goal[2] > 50 else 30) else 0 if goal[2] > 50 and not slow else BRAKE if speed > 38 else 0
        pad |= 0 if abs(turn) > 0.3 else YAW_RIGHT if turn > 0.04 else YAW_LEFT if turn < -0.04 else 0
        if self.at == 0 and (self.way[0][2] > 100 or len(self.way) == 3) and here[2] > 20 and self.gear < 6:  # up after taking off, down to land
            self.gear += 1
            pad |= GEAR
        elif slow and self.at > len(self.way) - 5 and self.gear < 12:  # down again behind the last ring: they brake too
            self.gear += 1
            pad |= GEAR
        if down and grounded:  # to a stop in the marked place, the tail held down
            left, pad = (308 if self.way[0][0] > -200 or self.at > 3 else here[0] - 200) - here[0], 0
            pad = BRAKE if left < 4 or speed * speed / (2 * left) > 3 else GAS if speed < 8 else 0
            pull = 0.7 if speed < 42 else 0.0
            if slow:  # he comes down early: rolls to the place on the middle line
                want = min(28.0, math.sqrt(max(0.0, 5 * (left - 1))))
                pad = GAS if speed < want - 1.5 else BRAKE if speed > want + 1 or left < 1 else 0
                yaw = turn + 0.6 * turning[2]
                pad |= YAW_RIGHT if yaw > 0.04 else YAW_LEFT if yaw < -0.04 else 0
                roll = max(-1, min(1, -2.0 * bank - 0.35 * rolling))  # the wings level: the stick to a side throws him round
                pull = 0.7 if speed < 12 else max(-0.5, min(0.5, -2.2 * nose - 1.1 * pitching))
        self.steer(pad, self.live(roll), self.live(pull))


class Hover(Flight):
    """Flies the Hunter: straight up to the first point's height, then the nose to the next point and there; "land": down on the pad."""

    def tick(self):
        m, v, turning = self.state
        here, goal = m[12:15], self.way[self.at]
        down = goal[-1] == "land"
        dx, dy = goal[0] - here[0], goal[1] - here[1]
        away = math.hypot(dx, dy)
        flat = math.hypot(m[4], m[5]) or 1.0
        ahead = (m[4] / flat, m[5] / flat)
        turn = math.atan2(dx * ahead[1] - dy * ahead[0], dx * ahead[0] + dy * ahead[1]) if away > 12 else 0.0
        if self.at + 1 < len(self.way) and here[2] > goal[2] - 2:
            self.at += 1
        near = away < 12
        climb = max(-6.0, min(14.0, 0.4 * (goal[2] - here[2]))) if not down else -2.0 if near and here[2] < 30 else -4.0 if near else 0.3 * (30 + 0.12 * away - here[2])
        pad = GAS if v[2] < climb - 0.4 else BRAKE if v[2] > climb + 0.6 else 0
        pad |= 0 if self.at == 0 and len(self.way) > 1 or abs(turn) < 0.06 else YAW_RIGHT if turn > 0 else YAW_LEFT
        along, side = v[0] * ahead[0] + v[1] * ahead[1], v[0] * ahead[1] - v[1] * ahead[0]
        want = 0.0 if self.at == 0 and len(self.way) > 1 or abs(turn) > 0.5 else (dx * ahead[0] + dy * ahead[1]) * 0.2
        want = max(-5.0, min(35.0, want))
        nose, bank = math.asin(max(-1, min(1, m[6]))), math.asin(max(-1, min(1, -m[2])))
        pitching, rolling = sum(a * b for a, b in zip(turning, m[0:3])), sum(a * b for a, b in zip(turning, m[4:7]))
        pull = max(-1, min(1, 2.5 * (max(-0.4, min(0.4, 0.03 * (along - want))) - nose) - 1.6 * pitching))
        roll = max(-1, min(1, 1.2 * (max(-0.25, min(0.25, -0.015 * side)) - bank) - 1.6 * rolling))
        self.steer(pad, self.live(roll), self.live(pull))


class Gunship(Hover):
    """Destroy Targets: from truck to truck with the Hunter's rockets, then the two cars that drive in a ring, then down on its pad."""
    far, close, high = 110.0, 45.0, 9.0  # shoots between these distances; flies this high above its target

    def __init__(self, run, points):
        super().__init__(run, points)
        self.pad_at, self.cars, self.away, self.still = points[-1], None, False, False
        self.more = tuple("a:%x" % (MISSION_LOCALS + 4 * n) for n in (163, 164, 165, 166, 167, 59, 169))  # alive: three trucks, two cars; what is next; all done

    def find_cars(self):
        """The cars are made during the lesson: where their matrices are. The game goes on while it is asked."""
        say = lambda q: (self.line.write(q + "\n"), self.line.flush(), self.line.readline())[2]  # noqa: E731
        word = lambda at: struct.unpack("<I", bytes.fromhex(say("peek 0x%x 4" % at).split()[1]))[0]  # noqa: E731
        say("timing hold 0")
        pool = word(word(VEHICLES))
        self.cars = [word(pool + (word(MISSION_LOCALS + 4 * n) >> 8) * VEHICLE_SIZE + 0x14) + 0x30 for n in (64, 65)]
        self.where = lambda at: struct.unpack("<3f", bytes.fromhex(say("peek 0x%x 12" % at).split()[1]))
        say("timing hold 30")

    def tick(self):
        if self.told[6]:  # all destroyed
            self.way, self.at = (self.pad_at,), 0
            return super().tick()
        if not self.told[5]:
            goal = self.way[next((i for i in range(3) if self.told[i]), 2)]
        else:
            if not self.cars:
                self.find_cars()
            goal = self.where(self.cars[0 if self.told[3] else 1])
        self.shoot(goal)

    def shoot(self, goal):
        m, v, turning = self.state
        dx, dy, dz = (g - h for g, h in zip(goal, m[12:15]))
        away = math.hypot(dx, dy)
        flat = math.hypot(m[4], m[5]) or 1.0
        ahead = (m[4] / flat, m[5] / flat)
        turn = math.atan2(dx * ahead[1] - dy * ahead[0], dx * ahead[0] + dy * ahead[1])
        along, side = v[0] * ahead[0] + v[1] * ahead[1], v[0] * ahead[1] - v[1] * ahead[0]
        nose, bank = math.asin(max(-1, min(1, m[6]))), math.asin(max(-1, min(1, -m[2])))
        pitching, rolling, yawing = sum(a * b for a, b in zip(turning, m[0:3])), sum(a * b for a, b in zip(turning, m[4:7])), turning[2]
        self.away = away < self.close or self.away and away < 0.8 * self.far
        aim = math.atan2(dz, away)
        if self.away or away > self.far:
            want = -14.0 if self.away else min(35.0, 0.35 * (away - self.far) + 12)
            want = want if abs(turn) < 0.6 else 0.0
            level = max(-0.35, min(0.35, 0.03 * (along - want)))
        else:
            self.still = abs(along) < (5 if self.still else 1.5)
            level = aim if self.still else max(-0.25, min(0.25, 0.05 * along))
        over = self.high + 0.12 * max(away - 150, 0)  # from the hills down to the strip
        climb = max(-8.0, min(10.0, 0.5 * (over + dz)))
        pad = GAS if v[2] < climb - 0.4 else BRAKE if v[2] > climb + 0.6 else 0
        yaw = turn + 0.5 * yawing
        pad |= 0 if abs(yaw) < 0.02 else YAW_RIGHT if yaw > 0 else YAW_LEFT
        if not self.away and away < 1.3 * self.far and abs(turn) < 0.05 and abs(aim - nose) < 0.05:
            pad |= self.trigger if self.run.time // 120 % 2 else 0
        pull = max(-1, min(1, 3.0 * (level - nose) - 1.6 * pitching))
        roll = max(-1, min(1, 1.2 * (max(-0.25, min(0.25, -0.015 * side)) - bank) - 1.6 * rolling))
        self.steer(pad, self.live(roll), self.live(pull))

    trigger = 0x2000


class Stunt(Flight):
    """Through the first ring, one turn ("loop": the stick pulled, "roll": held to the left, the way that the lesson counts), through the second."""

    def tick(self):
        kind = self.way[1]
        m, v, turning = self.state
        if self.at == 0 and m[12] > self.way[0][0] + 3:
            self.at, self.turned, self.seen = 1, 0.0, self.run.time
        if self.at != 1:
            way, self.way = self.way, tuple(p for p in self.way if p != kind)
            at, self.at = self.at, min(self.at, 1)
            super().tick()
            self.way, self.at = way, max(at, 0)
            return
        if kind == "roll" and self.turned == 0 and m[6] < -0.06:  # it falls while it lies on its side: upwards first
            self.seen = self.run.time
            return self.steer(GAS, 0, 1)
        axis = m[0:3] if kind == "loop" else m[4:7]
        self.turned += sum(a * b for a, b in zip(turning, axis)) * (self.run.time - self.seen) / 1000
        self.seen = self.run.time
        level = -math.asin(max(-1, min(1, -m[2]))) * (1 if m[10] > 0 else -1)
        self.steer(GAS, 0 if kind == "loop" and abs(level) < 0.05 else self.live(level) if kind == "loop" else -1, 1 if kind == "loop" else 0)
        if abs(self.turned) > 2 * math.pi * 1.01:
            self.at = 2


class Chute(Flight):
    """The jump: steers in the fall, opens the parachute (Circle) at 300 m, the height that the lesson asks for, then glides to the target, faster or slower as the height left asks."""
    sink = 5.5

    def tick(self):
        m, v, _ = self.state
        dx, dy, high = self.way[0][0] - m[12], self.way[0][1] - m[13], m[14] - self.way[0][2]
        away = math.hypot(dx, dy)
        turn = math.atan2(dx * m[5] - dy * m[4], dx * m[4] + dy * m[5]) if away > 1.5 else 0.0
        if self.at == 0:  # in the fall
            self.at = high < 285
            self.steer(0, self.live(turn), -1 if away > 255 and abs(turn) < 1 else 0)
        elif v[2] < -25 and high > 60:
            self.steer(0x2000 if self.last[0] == 0 else 0, 0, 0)
        else:
            self.sink = -v[2] if 4.9 < -v[2] < 6 else self.sink  # stick forward: 5.7 m/s down at 30 fps, 5.1 at 250; back: 2.5; always 5 ahead
            self.steer(0, self.live(1.5 * turn), 1 if away - 2 > 5 / self.sink * high else -1)


def load(path):
    with open(path, newline="") as f:
        rows = [{k: float(v) for k, v in r.items()} for r in csv.DictReader(f)]
    for r in rows:
        r["t"] = r["time_ms"] - rows[0]["time_ms"]
    return rows


def at(rows, t, keys=("x", "y", "z")):
    """the trace at game time t, between its frames"""
    lo, hi = 0, len(rows) - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        lo, hi = (mid, hi) if rows[mid]["t"] <= t else (lo, mid)
    a, b = rows[lo], rows[hi]
    s = min(max((t - a["t"]) / ((b["t"] - a["t"]) or 1), 0), 1)
    return [a[k] + (b[k] - a[k]) * s for k in keys]


def farthest_apart(a, b):
    """The farthest two paths are from each other at the same game time, m, and when."""
    worst = (0.0, 0)
    for t in range(0, int(min(a[-1]["t"], b[-1]["t"])), 50):
        worst = max(worst, (sum((p - q) ** 2 for p, q in zip(at(a, t), at(b, t))) ** 0.5, t))
    return worst


def way_mod(folder):
    """A mod without a script of its own: `lua exec` asks it for map.route, the way by car (docs/MODS.md)."""
    mod = os.path.join(folder, WAY_MOD)
    os.makedirs(os.path.join(mod, "scripts"), exist_ok=True)
    for name, text in ("mod.ini", "name=%s\nauthor=test\nversion=1\ndescription=asks for the way by car\n" % WAY_MOD), (os.path.join("scripts", "main.lua"), "WAY = {}\n"):
        with open(os.path.join(mod, name), "w") as f:
            f.write(text)
    return mod


def one_school(a, name, port):
    s, rows, bad = SCHOOLS[name], [], 0
    lessons = [int(x) for x in a.lessons.split(",")] if a.lessons else [n for n in s.lessons if (name, n) in PADS or (name, n) in ROUTES]
    mods = [way_mod(os.path.join(a.out, "mods"))] if any((name, n) in TRIPS for n in lessons) else None
    with gamectl.HiddenGame(a.exe, a.iso, a.data, port, prefix="school_%s_" % name, save="school-" + name, keep=a.keep, mods=mods,
                            env={"SA_PARDRAW": a.core, "SA_PC_TRAFFIC": "0"}) as g:
        g.watch = a.watch
        try:
            r = Run(g, name, [x for x in a.only.split(",") if x])
        except (OSError, TimeoutError) as e:
            print("FAIL %s: %s" % (name, e), flush=True)
            return 1
        for n in lessons:
            first, spread = None, []
            tries = a.pad.split("_") if a.pad else [None]
            if a.replay and (name, n) in ROUTES and not a.pad:  # driven once, then the same pad at every rate
                got, over, _ = r.play(n, a.rates.split(",")[0], ROUTES[(name, n)], os.path.join(a.out, "%s%d_driven.csv" % (name, n)), a.limit * 1000)
                print("     %-7s %2d driven: %s  end %s" % (name, n, got, over), flush=True)
                tries = [r.driven] if got["score"] > 0 else []  # not reached: its pad shows nothing
                bad += not tries
            for i, (own, rate) in enumerate((own, rate) for own in tries for rate in a.rates.split(",")):
                try:
                    pad = own or (ROUTES[(name, n)] if (name, n) in ROUTES else PADS[(name, n)])
                    got, over, trace = r.play(n, rate, pad, os.path.join(a.out, "%s%d_%d_%s.csv" % (name, n, i, rate)), a.limit * 1000)
                except (OSError, TimeoutError, RuntimeError) as e:
                    print("FAIL %s %d at %s: %s" % (name, n, rate, e), flush=True)
                    bad += 1
                    if g.proc.poll() is not None:
                        return bad
                    continue
                first = first or trace
                if rate.partition("+")[0] in ("30", "s33"):
                    spread.append(got["score"])
                off = spread and max(min(spread) - got["score"], got["score"] - max(spread), 0) > a.points * (50 if name == "boat" else 1)  # a boat's score is its time in ms
                early = over is not None and over < first[-1]["t"] / 2  # "The 180" was over 57 ms after its start, with the 0 its pad gets anyway
                fault = over is None or off or early
                bad += bool(fault)
                print("%s %-7s %2d %-26s %4s %s  end %s  apart %.1f m at %d ms, %d frames" % (
                    "FAIL" if fault else "ok  ", name, n, s.lessons[n][0], rate, " ".join("%s %s" % (k, "%.1f" % v if isinstance(v, float) else v)
                                                                                         for k, v in got.items()), over, *farthest_apart(first, trace), len(trace)), flush=True)
    return bad


def main():
    p = gamectl.hidden_parser(__doc__, 48450, keep=True)
    for name, default, text in (
            ("--school", ",".join(SCHOOLS), "which, with commas"), ("--lessons", "", "numbers; default: all that have a pad"),
            ("--rates", "30,30,60,120,144,0", "see above"), ("--core", "auto", "SA_PARDRAW: 0, 1 or auto"),
            ("--pad", "", "ms:buttons:x:y,... instead of the table's; several: _ between them"),
            ("--only", "", "these physics repairs off, or name=value"),
            ("--watch", "", "more of the vehicle in the traces: v:680,b:36,... (control command `timing trace`)")):
        p.add_argument(name, default=default, help=text)
    p.add_argument("--replay", action="store_true", help="lessons with a way are driven once, at the first rate; all rates then get that pad again")
    p.add_argument("--points", type=int, default=5)
    p.add_argument("--gap", type=float, default=Pit.gap, help="the P.I.T.: m beside the other car; over which gaps does it pass?")
    p.add_argument("--limit", type=float, default=60, help="s of game time a lesson may take")
    p.add_argument("--out", required=True, help="folder for the traces")
    a = p.parse_args()
    a.out, Pit.gap = os.path.abspath(a.out), a.gap
    os.makedirs(a.out, exist_ok=True)
    names = a.school.split(",")
    with ThreadPoolExecutor(len(names)) as pool:
        bad = sum(pool.map(lambda kn: one_school(a, kn[1], a.port + 2 * kn[0]), enumerate(names)))
    print("schools: %d faults" % bad)
    return 1 if bad else 0


ROUTES.update({("flying", n): way for n, way in FLIGHTS.items()})
ROUTES.update(COURSES)
ROUTES.update(LAPS)
ROUTES.update(PITS)
ROUTES.update(TRIPS)
ROUTES.update(WATERS)
ROUTES.update(HOVERS)
ROUTES.update(TARGETS)
ROUTES.update(STUNTS)
ROUTES.update(CHUTES)

if __name__ == "__main__":
    sys.exit(main())
