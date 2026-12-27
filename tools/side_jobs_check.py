#!/usr/bin/env python3
"""Can the side jobs of the vehicles be done? Taxi driver, paramedic, vigilante and firefighter, played by a script in hidden games.

    python3 tools/side_jobs_check.py EXE ISO DATA [--jobs taxi,paramedic,vigilante,firefighter] [--levels 3] [--steps 33,7] [--port N] [--out FILE]

Each job starts as a player starts it: CJ sits in the vehicle and R3 is pressed. The script then puts the vehicle beside the people, at the
hospital, in front of the fire or beside the gang's car; the job's own variables are only read. Counting, paying, the next level, the
clock and the reward are the game's. --levels: how many levels (fares for the taxi); 12 (taxi 50) is the whole job with its reward.
--steps: game ms a frame (33 = 30 fps, 7 = 142). --drive: this many levels are driven on the road with the pad, nothing is moved.
--vehicle MODEL: another one for the vigilante (432 Rhino, 425 Hunter). DATA: a folder for the game's files. CJ does not lose health.
With the firefighter comes how far the hose of the fire truck reaches (`timing hose`).
Exit 1: a job ended before its last level, a level paid less than the game's own sum, or the water ends 3 m earlier than at the first step.
"""
import argparse
import json
import math
import os
import socket
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
import mission_rates_check as rates  # noqa: E402
import mission_start_check as missions  # noqa: E402
from net_harm_check import target_mod  # noqa: E402
from school_check import MISSION_LOCALS, PED_VEHICLE, PLAYER_PED, TIMER_MS  # noqa: E402

R3, CIRCLE, GAS, BRAKE = 0x0004, 0x2000, 0x4000, 0x8000
FIRES, FIRE_SIZE = 0x7C09B0, 0x28  # CFireManager's list: place at +4, strength at +0x1C
CANNON, CANNON_SIZE = 0x81B320, 0x3DC  # CWaterCannons::aCannons[0]: 32 points at +0xC, their speeds at +0x18C, in use at +0x30C
HEAD = "local F=game.asfloat "


class Run:
    """a hidden game, asked over one connection"""

    def __init__(self, a, step):
        self.g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=[target_mod(a.data)], save="outside", prefix="side_jobs_")
        self.step, self.line, self.log, self.repairs, self.turn = step, None, [], 0, -1

    def begin(self):
        self.g.boot()
        self.g.send = self.send
        self.send("trainer god 1")
        self.send("trainer time 12 0 freeze")
        self.send("trainer weather 1")
        self.send("timing cap unlimited")
        self.send("timing step %d" % self.step)

    def send(self, line, _timeout=None):
        if not self.line:
            self.line = socket.create_connection(("127.0.0.1", self.g.port), timeout=120).makefile("rw", encoding="utf-8", newline="\n")
        self.line.write(line + "\n")
        self.line.flush()
        r = self.line.readline().strip()
        if not r:
            raise OSError("the game no longer answers")
        return r

    def close(self):
        if self.line:
            self.line.close()
            self.line = None
        del self.g.send
        self.g.close()

    lua = rates.Run.lua

    def numbers(self, code):
        return [float(v) for v in self.lua(HEAD + code).replace("\\t", " ").replace(",", " ").split() if v not in ("nil", "true", "false")]

    def bytes(self, at, size):
        return missions.guest_bytes(self.g, at, size)

    def var(self, *k):
        """the scripts' variables $k"""
        v = [struct.unpack("<i", self.bytes(missions.SCRIPT_SPACE + 4 * n, 4))[0] for n in k]
        return v if len(k) > 1 else v[0]

    def local(self, count=280):
        """the running mission's own variables, whole numbers; as_float() for the others"""
        out = b""
        while len(out) < 4 * count:
            out += self.bytes(MISSION_LOCALS + len(out), min(256, 4 * count - len(out)))
        return struct.unpack("<%di" % count, out)

    def now(self):
        return struct.unpack("<I", self.bytes(TIMER_MS, 4))[0]

    def wait(self, ms):
        end = self.now() + ms
        while self.now() < end:
            pass

    def press(self, bits, ms=200):
        self.send("padhold %x" % bits)
        self.wait(ms)
        self.send("padhold 0")

    def job(self):
        """name of the mission that runs, or ''"""
        return next((n for n, v in missions.scripts(self.g).items() if v[3]), "")

    def put(self, x, y, z, heading=None):
        """the vehicle with CJ in it stands there"""
        self.log = self.log[-5:] + ["%d: %.0f %.0f %.0f" % (self.now(), x, y, z)]
        n = self.lua("local c=player.vehicle() if not c then return 'none' end local h=vehicle.health(c) local x,y,z=%f,%f,%f "
                     "game.native(0x04E4,x,y) player.teleport(x,y,z) %s game.native(0x04BA,c,0.0) vehicle.freeze(c,true) "
                     "if h<600 then vehicle.repair(c) end return h" % (
                         x, y, z, "" if heading is None else "vehicle.setHeading(c,%f)" % heading))
        if n != "none" and float(n) < 600:  # set down hundreds of times: the bumps of that are not the job's
            self.repairs += 1
        self.wait(250)  # the ground there is loaded: without it the vehicle falls through the map
        self.lua("local c=player.vehicle() if c then vehicle.freeze(c,false) end return 1")

    def road(self, x, y, z):
        return self.numbers("local a,b,c,h=map.road(%f,%f,%f) return a..' '..b..' '..c..' '..h" % (x, y, z))

    def ground(self, x, y, z):
        """height of the ground below z + 3 there"""
        return self.numbers("local x,y,z=%f,%f,%f game.native(0x04E4,x,y) game.native(0x03CB,x,y,z) z=game.native(0x02CE,x,y,z,game.OUT) "
                            "return math.type(z)=='integer' and F(z) or z" % (x, y, z + 3))[0]

    def person(self, h):
        """x, y, z of a person, None when there is none"""
        if h <= 0:
            return None
        v = self.numbers("if ped.isDead(%d) then return 'nil' end local x,y,z=ped.position(%d) return z and x..' '..y..' '..z or 'nil'" % (h, h))
        return v if len(v) == 3 else None

    def beside(self, at, attempt=0):
        """the vehicle to a person: on the road when it is near enough, else a few metres beside him, each attempt on another side"""
        x, y, z = at
        rx, ry, rz, h = self.road(x, y, z)
        d = math.hypot(rx - x, ry - y)
        if attempt or not (3.5 < d < 8.5 and abs(rz - z) < 1.5):
            first, spots = math.atan2(ry - y, rx - x), []
            for metres in (5, 7):
                for k in range(8):
                    a = first + k * math.pi / 4
                    px, py = x + math.cos(a) * metres, y + math.sin(a) * metres
                    low = self.ground(px, py, z)
                    if abs(low + 1 - z) < 1.5:  # (inside a house there is none)
                        spots.append((px, py, low, (math.degrees(a) + 180) % 360))  # the passenger's side towards him
            rx, ry, rz, h = spots[attempt % len(spots)] if spots else (x + 5, y, z - 1, 0)
        self.put(rx, ry, rz + 0.8, h)

    def money(self):
        return int(float(self.lua("return player.money()")))

    def inside(self, h):
        """is the person in CJ's vehicle"""
        return self.lua("return (ped.vehicle(%d)==player.vehicle()) and 1 or 0" % h).startswith("1")

    def aim(self, at, metres, side):
        """the vehicle so far away from a point, its front towards it; side: degrees off the direction of the street there"""
        x, y, z = at
        h = math.radians(self.road(x, y, z)[3] + side)
        x, y = x + math.sin(h) * metres, y - math.cos(h) * metres
        low = self.ground(x, y, z)
        if abs(low - z) > 4 or low < 0.6:  # (the sea)
            return False
        self.put(x, y, low + 1.0, math.degrees(h) % 360)
        self.wait(100)
        self.lua("game.native(0x0373) return 1")  # the hose points where the camera looks
        return True

    def stream(self):
        """the points of the hose's water, x, y, z"""
        b = b"".join(self.bytes(CANNON + k, min(256, CANNON_SIZE - k)) for k in range(0, CANNON_SIZE, 256))
        return [struct.unpack_from("<3f", b, 12 + 12 * k) for k in range(32) if b[0x30C + k]]

    def hose(self, where, still, tries=6):
        """the hose on where(), 20 m away, till `still` is no longer true: the truck is moved by as much as the water comes down beside it,
        and to another side when a wall is in between"""
        ways = [(0, 20), (180, 20), (90, 20), (270, 20), (45, 16), (225, 16), (135, 13), (315, 13), (0, 11), (180, 11), (0, 26), (180, 26)]
        self.turn += 1  # another way first the next time
        for side, metres in ways[self.turn % 4:] + ways[:self.turn % 4]:
            at = where()
            if not at:
                return
            if not self.aim(at, metres, side):
                continue
            self.send("padhold %x" % CIRCLE)
            for _ in range(tries):
                end = self.now() + 1000
                while self.now() < end:
                    if not still():
                        return
                at = where() or at
                q = min(self.stream(), key=lambda q: math.dist(q, at), default=None)
                if q:
                    dx, dy = at[0] - q[0], at[1] - q[1]
                    if 1.0 < math.hypot(dx, dy) < 15:
                        x, y, z = self.numbers("local x,y,z=vehicle.position(player.vehicle()) return x..' '..y..' '..z")
                        self.put(x + dx, y + dy, self.ground(x + dx, y + dy, z) + 1.0)

    def water(self, v):
        """firefighter: the hose on the next person that burns (they die of it, the cars do not), then on the next car; False when there is none"""
        level = self.var(8212)
        for k, h in enumerate(range(40, 49)):
            at = self.person(v[h]) if v[95 + k] == 1 else None
            if at:
                self.hose(lambda: self.person(v[h]), lambda: self.local(130)[95 + k] == 1 and self.var(8212) == level, 3)
                return True
        for h, s, fire in ((35, 92, 50), (36, 93, 51), (37, 94, 52)):
            if v[h] > 0 and v[s] != 10 and v[88] and level > 4 * (h - 35):
                self.hose(lambda: struct.unpack("<3f", self.bytes(FIRES + FIRE_SIZE * (self.local(130)[fire] & 0xFFFF) + 4, 12)),
                          lambda: self.local(130)[s] != 10 and self.var(8212) == level)
                return True
        self.send("padhold 0")
        return False


def state(r):
    """for a job that ended: where CJ is, in what, and the last places he was put"""
    return r.lua("local c=player.vehicle() local x,y,z=player.position() return x..' '..y..' '..z..' vehicle '..(c and vehicle.model(c)..' health '"
                 "..vehicle.health(c) or 'none')..' CJ '..player.health()") + " put " + "; ".join(r.log)


class Driver:
    """drives on the road with the pad (nothing is moved): map.route is the way, the stick points at a place ahead on it"""

    def __init__(self, r):
        self.r, self.way, self.stuck, self.turns = r, [], 0, 0
        r.send("timing hold 0")
        r.send("timing trace 2 v:50")  # `timing script` holds the stick at once only when a trace has begun
        r.wait(200)

    def look(self):
        """x, y, z, heading, speed m/s forward, health of CJ's vehicle"""
        v = self.r.numbers("local c=player.vehicle() if not c then return 'nil' end local x,y,z=vehicle.position(c) return x..' '..y..' '..z..' '"
                           "..vehicle.heading(c)..' '..vehicle.speed(c)..' '..vehicle.health(c)")
        if len(v) != 6:
            raise RuntimeError("CJ is no longer in the vehicle")
        return v

    def pad(self, bits, x=0.0, y=0.0):
        self.r.send("timing script 0:%x:%.2f:%.2f" % (bits, x, y))

    def route(self, me, goal, last):
        """a place each 2 m; last: the goal itself is driven to, not only the street 6 m beside it"""
        out = self.r.lua("local w=map.route(%f,%f,%f,%f,%f,%f) if not w then return 'none' end local t={} "
                         "for _,p in ipairs(w) do t[#t+1]=string.format('%%.1f:%%.1f',p.x,p.y) end return table.concat(t,' ')" % (*me[:3], *goal[:3]))
        way = [tuple(float(v) for v in q.split(":")) for q in out.split() if ":" in q]
        if way:  # the goal lies beside the last stretch, not at its end
            n = min(range(len(way)), key=lambda i: math.dist(way[i], goal[:2]))
            way = way[:n + 1]
        while len(way) > 1 and math.dist(way[0], way[1]) > 0 and (way[1][0] - way[0][0]) * (me[0] - way[0][0]) + (way[1][1] - way[0][1]) * (
                me[1] - way[0][1]) > math.dist(way[0], way[1]) ** 2:
            way = way[1:]
        way = [tuple(me[:2])] + way + ([tuple(goal[:2])] if last or not way or math.dist(way[-1], goal[:2]) > 6 else [])
        self.way = []
        for a, b in zip(way, way[1:]):
            n = max(1, int(math.dist(a, b) / 2))
            self.way += [(a[0] + (b[0] - a[0]) * i / n, a[1] + (b[1] - a[1]) * i / n) for i in range(n)]
        self.way.append(way[-1])

    def go(self, goal, near, limit, last=True, going=lambda: True, top=24.0, stop_there=True, more=0, every=4000, bold=1.0):
        """to goal() and stop within `near` m of it; False when it took more than `limit` s or going() is no longer true"""
        r, at, fresh = self.r, 0, None
        begin, slow, aim = r.now(), r.now(), goal()
        while r.now() - begin < limit * 1000:
            me, now = self.look(), r.now()
            if (fresh is None or now - fresh > every) and going():
                aim = goal() or aim
                self.route(me, aim, last)
                at, fresh = 0, now
            elif now - (fresh or 0) > every:
                self.pad(BRAKE if me[4] > 1 else 0)
                return False
            away, speed, h = math.dist(me[:2], aim[:2]), me[4], math.radians(me[3])
            if away < near:
                self.pad(BRAKE if speed > 0.6 and stop_there else 0)
                if speed < 1 or not stop_there:
                    return True
                continue
            at = min(range(at, min(at + 30, len(self.way))), key=lambda i: math.dist(self.way[i], me[:2]))
            p = self.way[min(at + 3 + int(speed * 0.3), len(self.way) - 1)]
            if bold > 1 and away < 25:  # right behind him
                aim = goal() or aim
                p = aim
            dx, dy = p[0] - me[0], p[1] - me[1]
            side, front = dx * math.cos(h) + dy * math.sin(h), -dx * math.sin(h) + dy * math.cos(h)
            turn = math.atan2(side, front)
            want = top
            for i in range(at, min(at + 45, len(self.way) - 6), 3):  # the bends within 90 m: slower before them
                a, b, c = self.way[i], self.way[i + 3], self.way[i + 6]
                bend = abs(math.remainder(math.atan2(c[1] - b[1], c[0] - b[0]) - math.atan2(b[1] - a[1], b[0] - a[0]), 2 * math.pi))
                corner = bold * max(6.0, 7.0 / max(bend, 0.05) ** 0.5)
                want = min(want, math.sqrt(corner ** 2 + 2 * 4.5 * bold * 2 * (i - at)))
            left = 2 * (len(self.way) - 1 - at)
            if stop_there:
                want = min(want, max(3.0, math.sqrt(2 * 4 * max(0, min(left, away) - near * 0.6))))
            if abs(turn) > 1.2:
                want = min(want, 5.0)
            if speed > 1.0 or now - slow > 9000:
                slow = now if speed > 1.0 else slow
            if now - slow > 2500:  # against something: back, the wheels the other way
                self.stuck += 1
                self.pad(BRAKE, 0.9 if turn < 0 else -0.9)
                r.wait(1800)
                self.pad(0)
                slow, fresh = r.now(), None
                continue
            stick = max(-1.0, min(1.0, 2.0 * turn))
            stick = 0 if abs(stick) < 0.04 else math.copysign(0.3 + 0.7 * abs(stick), stick)
            self.pad((GAS if speed < want else BRAKE if speed > want + 3 else 0) | more, stick)
        self.pad(0)
        return False


def hose_by_hand(r, d, fire, still, limit=25):
    """the truck stands 15 to 25 m away; the hose follows the camera, and the mouse turns the camera till the water comes down on fire()"""
    begin = r.now()
    fast = d.look()[4]
    while fast > 1:  # the brake held on is the reverse gear
        d.pad(CIRCLE | BRAKE)
        r.wait(100)
        last, fast = fast, d.look()[4]
        if fast > last:
            break
    d.pad(CIRCLE)
    r.wait(900)
    while r.now() - begin < limit * 1000 and still():
        me, at = d.look(), fire()
        d.pad(CIRCLE)
        if not at:
            return
        away, water = math.dist(me[:2], at[:2]), r.stream()
        if water:
            q = min(water, key=lambda q: abs(math.dist(q[:2], me[:2]) - away))  # the water as far away as the fire
            turn = math.remainder(math.atan2(q[1] - me[1], q[0] - me[0]) - math.atan2(at[1] - me[1], at[0] - me[0]), 2 * math.pi)  # + : too far left
            high = q[2] - at[2] - 0.4
            r.send("mouse %d %d" % (max(-400, min(300, 220 * turn)), max(-60, min(40, 7 * high)) if abs(high) > 0.5 else 0))
        r.wait(700)


def as_float(i):
    return struct.unpack("<f", struct.pack("<i", i))[0]


def new_vehicle(r, model, spared=True):
    """CJ into a new vehicle on a street, the last one is taken away. No other traffic is about (the script does not see it). spared: nothing
    breaks the vehicle, as it is set down again and again"""
    r.lua("local old,ped=player.vehicle(),player.ped() local x,y,z,h=map.road(1530,-1590,13) "
          "if old then game.native(0x0362,ped,x,y,z+1) game.native(0x00A6,old) else player.teleport(x,y,z+1) end "
          "game.native(0x0395,x,y,z,60.0,1) vehicle.enter(world.spawnVehicle(%d,x,y,z+1,h)) return 1" % model)
    r.wait(500)
    r.lua("game.native(0x02EB) game.native(0x0373) local s=%d local c=player.vehicle() "
          "game.native(0x02AC,c,s,s,s,s,s) game.native(0x01EB,0.0) return 1" % spared)
    # (0x02EB, 0x0373: the camera, and a hose with it, stays with the last vehicle otherwise)
    r.wait(1500)


def give_up(r):
    """the button again: the job is given up"""
    if r.job():
        r.press(R3, 300)
        end = r.now() + 8000
        while r.job() and r.now() < end:
            pass


def begin_job(r, name, tries=3):
    for _ in range(tries):
        r.press(R3, 300)
        end = r.now() + 6000
        while r.now() < end:
            if r.job().upper() == name:
                r.wait(1200)  # (its counters still hold the last run's numbers for some frames)
                return
    raise RuntimeError("R3 did not start %s" % name)


def taxi(r, want, note):
    """fares: the person of @88 gets in (stage @38 1), the place @121 .. @123 is driven to (stage 2), $180 counts"""
    done, first, t0, money, moved, tried, clock, asked = 0, r.var(180), r.now(), r.money(), 0, None, 0, 0
    while done < want:
        if r.job() != "taxiodd":
            return note(fail="ended after %d fares" % done, state=state(r))
        v, now = r.local(150), r.now()
        fares = r.var(180) - first
        if fares > done:
            m = r.money()
            note(level=fares, pay=m - money, clock=r.var(8198), clock_before=clock, seconds=(now - t0) / 1000)
            done, money, t0, moved, tried, asked = fares, m, now, 0, None, 0
            continue
        if now - t0 > 150000:
            return note(fail="fare %d not done in 150 s: stage %d step %d" % (done + 1, v[38], v[39]), state=state(r))
        if v[38] == 1 and v[88] > 0 and v[39] in (0, 1, 2) and now - moved > 9000:
            at = r.person(v[88])
            if at and not r.inside(v[88]):
                if asked < 4:
                    r.beside(at, asked)
                else:  # he does not get in: a driver leaves him, the job then finds somebody else
                    note(left=[round(q) for q in at])
                    x, y, z = r.road(at[0] + 150, at[1] + 150, at[2])[:3]
                    r.put(x, y, z + 0.8)
                    asked = -1
                asked, moved = asked + 1, r.now()
        elif v[38] == 2 and v[39] == 1:
            to = tuple(as_float(v[i]) for i in (121, 122, 123))
            if to != tried or now - moved > 9000:
                clock = r.var(8198)
                r.put(to[0], to[1], to[2] + 0.8)
                tried, moved = to, r.now()
        r.wait(150)


PATIENTS = ((81, 83), (84, 86), (87, 89), (90, 92), (93, 95), (56, 58), (59, 61), (62, 64), (65, 67), (68, 70), (71, 73), (74, 76))


def paramedic(r, want, note):
    """level $8210 with as many patients; states 1 waiting, 2 getting in, 3 aboard, 4 getting out, 0 at the hospital"""
    level, t0, money, moved, target, most, clock, asked = r.var(8210), r.now(), r.money(), 0, None, 0, 0, 0
    now = t0
    begun = level
    while level < begun + want:
        if r.job() != "ambulan":
            return note(fail="ended in level %d" % level, clock=clock, seconds=(now - t0) / 1000, state=state(r))
        v, now, n = r.local(180), r.now(), r.var(8210)
        states = [v[s] for _h, s in PATIENTS[:level]]
        most = max(most, states.count(3))
        if n > level or r.var(1487) and level == 12:
            m = r.money()
            note(level=level, pay=m - money, clock_before=clock, seconds=(now - t0) / 1000, aboard=most)
            level, money, t0, moved, most = level + 1, m, now, 0, 0
            continue
        clock = r.var(8209)
        if now - t0 > 60000 + 60000 * level:
            return note(fail="level %d not done: states %s" % (level, states), state=state(r))
        waiting = [v[h] for h, s in PATIENTS[:level] if v[s] == 1]
        if 4 in states or v[37] != level:
            pass
        elif 2 in states:
            if now - moved > 12000:
                moved = 0
                target = None
        if 2 not in states and 4 not in states and v[37] == level:
            if waiting and states.count(3) < 3:
                at = r.person(waiting[0])
                if at and (target != waiting[0] or now - moved > 13000):
                    asked = asked + 1 if target == waiting[0] else 0
                    r.beside(at, asked)
                    target, moved = waiting[0], r.now()
            elif 3 in states and (target != "hospital" or now - moved > 9000):
                r.put(as_float(v[167]), as_float(v[168]), as_float(v[169]) + 0.8)
                target, moved = "hospital", r.now()
        r.wait(150)


def vigilante(r, want, note):
    """level $8226, people @36 .. @49 in up to three cars; $8222 counts them"""
    people = (36, 37, 38, 39, 41, 42, 43, 44, 46, 47, 48, 49)
    level, t0, money, clock, moved = r.var(8226), r.now(), r.money(), 0, 0
    now = t0
    begun = level
    while level < begun + want:
        if r.job() != "copcar":
            return note(fail="ended in level %d" % level, clock=clock, seconds=(now - t0) / 1000, state=state(r))
        v, now, n = r.local(100), r.now(), r.var(8226)
        if n > level:
            m = r.money()
            note(level=level, pay=m - money, clock_before=clock, clock=r.var(8221), kills=r.var(8222), seconds=(now - t0) / 1000)
            level, money, t0 = n, m, now
            continue
        clock = r.var(8221)
        if now - t0 > 240000:
            return note(fail="level %d not done: kills %d" % (level, r.var(8222)), state=state(r))
        if now - moved > 1500:
            for h in people:
                at = r.person(v[h]) if v[h] > 0 else None
                if at:
                    r.put(at[0] + 25, at[1], at[2] + 1)
                    r.lua("local x,y,z=ped.position(%d) if x then game.native(0x020C,x,y,z,0) end return 1" % v[h])
                    moved = r.now()
                    break
        r.wait(150)


def firefighter(r, want, note):
    """level $8212: cars @35 .. @37 burn, then the people @40 .. @48 who get out; @89 of @88 are out"""
    level, t0, money, clock = r.var(8212), r.now(), r.money(), 0
    now = t0
    begun = level
    try:
        while level < begun + want:
            if r.job() != "firetru":
                return note(fail="ended in level %d" % level, clock=clock, seconds=(now - t0) / 1000, state=state(r))
            v, now, n = r.local(130), r.now(), r.var(8212)
            if n > level or r.var(1489) and level == 12:
                m = r.money()
                note(level=level, pay=m - money, clock_before=clock, clock=r.var(8214), seconds=(now - t0) / 1000)
                level, money, t0 = level + 1, m, now
                continue
            clock = r.var(8214)
            if now - t0 > 600000:
                return note(fail="level %d not done: %d of %d, cars %s, people %s" % (level, v[89], v[88], v[92:95], v[95:104]), state=state(r))
            if not r.water(v):
                r.wait(150)
    finally:
        r.send("padhold 0")


def by_road(r, name, want, note):
    """the first levels driven on the street: only the pad is used. Taxi: stop beside the person, then in the destination's circle; paramedic: the
    patients in turn, then the hospital; firefighter: stop 20 m before the fire and roll on with the hose; vigilante: ram the car, then its people"""
    d, var = Driver(r), {"taxi": 180, "paramedic": 8210, "vigilante": 8226, "firefighter": 8212}[name]
    timer, script = {"taxi": 8198, "paramedic": 8209, "vigilante": 8221, "firefighter": 8214}[name], JOBS[name][0].lower()
    first = level = r.var(var)
    begin, clock, metres, money = r.now(), r.var(timer), 0.0, r.money()
    here = d.look()

    def going():
        return r.job() == script and r.var(var) == level

    while level < first + want:
        now = r.var(var)
        if now > level or r.job() != script:
            m = r.money()
            note(level=level, driven=True, ok=now > level, pay=m - money, clock_start=clock, clock_end=left, metres=round(metres), stuck=d.stuck,
                 seconds=(r.now() - begin) / 1000)
            if now <= level:
                break
            level, money, begin, clock, metres = now, m, r.now(), r.var(timer), 0.0
        v, left = r.local(180), r.var(timer)
        me = d.look()
        metres, here = metres + math.dist(me[:2], here[:2]), me
        if name == "taxi":
            if v[38] == 1 and v[88] > 0 and r.person(v[88]) and not r.inside(v[88]):
                if d.go(lambda: r.person(v[88]), 8, 120, False, lambda: going() and r.local(90)[88] == v[88]):
                    r.wait(4000)
            elif v[38] == 2 and v[39] == 1:
                clock = max(clock, left)
                d.go(lambda: tuple(as_float(q) for q in v[121:124]), 2.5, 400, True, lambda: going() and r.local(90)[38] == 2)
        elif name == "paramedic":
            states = [(v[h], v[s]) for h, s in PATIENTS[:level]]
            waiting = [h for h, s in states if s == 1 and r.person(h)]
            if any(s in (2, 4) for _h, s in states):
                d.pad(BRAKE if me[4] > 0.5 else 0)
            elif waiting and sum(s == 3 for _h, s in states) < 3:
                h = min(waiting, key=lambda h: math.dist(r.person(h)[:2], me[:2]))
                d.go(lambda: r.person(h), 8, 200, False, going)
                r.wait(1000)
            elif any(s == 3 for _h, s in states):
                d.go(lambda: tuple(as_float(q) for q in v[167:170]), 4, 300, True, going)
                r.wait(1000)
        elif name == "firefighter":
            fire = (lambda: struct.unpack("<3f", r.bytes(FIRES + FIRE_SIZE * (v[50] & 0xFFFF) + 4, 12))) if v[92] != 10 else (lambda: r.person(v[40]))
            if (v[92] != 10 or v[95] == 1) and fire():
                if not 10 < math.dist(fire()[:2], me[:2]) < 27:
                    d.go(fire, 24, 300, False, going)
                hose_by_hand(r, d, fire, lambda: going() and (r.local(100)[92] != 10 if v[92] != 10 else r.local(100)[95] == 1))
        else:
            alive = [h for h in (v[36], v[37], v[38], v[39]) if h > 0 and r.person(h)]
            if alive:
                d.go(lambda: r.person(alive[0]), 3, 20, True, lambda: going() and bool(r.person(alive[0])), top=32.0,
                     stop_there=False, every=700, bold=1.6)
        r.wait(200)
    d.pad(0)
    r.send("timing script")
    r.send("timing trace 0")


# name: script, vehicle, player, what the game pays for a level
JOBS = {"taxi": ("TAXIODD", 420, taxi, None), "paramedic": ("AMBULAN", 416, paramedic, lambda n: n * n * 50),
        "vigilante": ("COPCAR", 596, vigilante, lambda n: n * n * 50), "firefighter": ("FIRETRU", 407, firefighter, lambda n: (n + 1) * (n + 1) * 50)}


def rewards(r):
    """what the jobs give for good, read from the game"""
    v = r.numbers("return player.health()..' '..player.armour()..' '..F(game.native(0x0653,24,game.OUT))")
    done = r.var(1487, 1488, 1489, 1491, 180)
    return {"health": v[0], "armour": v[1], "health_stat": v[2], "paramedic": done[0], "vigilante": done[1], "firefighter": done[2],
            "taxi": done[3], "fares": done[4]}


def water_reach(r):
    """on the empty airfield: how many metres before the truck the water ends, and how high above the ground"""
    give_up(r)
    new_vehicle(r, 407)
    r.put(1480, -2593, 14.5, 270)
    r.lua("game.native(0x0373) return 1")
    r.wait(2500)
    r.send("padhold %x" % CIRCLE)
    r.wait(2500)
    ground = r.ground(1500, -2593, 14)
    x, _y, z = max(q for q in r.stream() if q[2] > ground)
    r.send("padhold 0")
    return x - 1480, z - ground


def play_job(r, name, levels, model=None, driven=False):
    script, car, player, pay = JOBS[name]
    rows = []

    def note(**k):
        rows.append(k)
        k["sum"] = pay(k["level"]) if pay and "level" in k else None
        print("  %s %d ms: %s" % (name, r.step, json.dumps({a: b for a, b in k.items() if b is not None})), flush=True)
    give_up(r)
    new_vehicle(r, model or car, not driven)
    begin_job(r, script)
    before = rewards(r)
    if driven:
        by_road(r, name, levels, note)
    else:
        player(r, levels, note)
    return {"job": name, "step": r.step, "driven": driven, "levels": rows, "before": before, "after": rewards(r), "repairs": r.repairs}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe")
    ap.add_argument("iso")
    ap.add_argument("data")
    ap.add_argument("--port", type=int, default=48110)
    ap.add_argument("--jobs", default=",".join(JOBS))
    ap.add_argument("--levels", type=int, default=3)
    ap.add_argument("--steps", default="33,7")
    ap.add_argument("--drive", type=int, default=0)
    ap.add_argument("--vehicle", type=int)
    ap.add_argument("--out")
    a = ap.parse_args()
    out, bad, reach = [], 0, {}
    for step in map(int, a.steps.split(",")):
        r = Run(a, step)
        try:
            r.begin()
            if "firefighter" in a.jobs:
                reach[step] = water_reach(r)
            for name in a.jobs.split(","):
                for driven, levels in ((False, a.levels), (True, a.drive)):
                    if levels:
                        out.append(play_job(r, name, levels, a.vehicle if name == "vigilante" else None, driven))
        finally:
            r.close()
    print("\n%-12s %4s %-7s %6s  %s" % ("job", "ms", "way", "levels", "result"))
    for o in out:
        rows = [k for k in o["levels"] if "level" in k and k.get("ok", True)]
        fail = next((k["fail"] for k in o["levels"] if "fail" in k), None) or ("driven" if any(k.get("ok") is False for k in o["levels"]) else None)
        # (the game may pay a little more: what CJ earns on the way)
        less = [k["level"] for k in rows if k.get("sum") and k["pay"] < k["sum"]]
        bad += bool(less) or bool(fail) and not o["driven"]
        given = [n for n, was in o["before"].items() if o["after"][n] > was and n != "fares"]
        print("%-12s %4d %-7s %6d  %s%s%s" % (o["job"], o["step"], "road" if o["driven"] else "set", len(rows), fail and "ended: " + fail or "ok",
                                              "; too little for level %s" % less if less else "", "; given: " + ", ".join(given) if given else ""))
    for step, (metres, high) in reach.items():
        short = metres < next(iter(reach.values()))[0] - 3
        bad += short
        print("hose         %4d ms: the water ends %.1f m before the truck, %.1f m above the ground%s" % (
            step, metres, high, ": too short" if short else ""))
    if a.out:
        with open(a.out, "w", encoding="utf-8") as f:
            json.dump(out, f, indent=1)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
