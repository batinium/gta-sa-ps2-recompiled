#!/usr/bin/env python3
"""Do the things missions are decided by move as fast at every frame rate? A hidden game with a fixed game time per frame (`timing step`),
so the load of the computer does not matter; each number is compared with the one at 30 fps.

    python3 tools/mission_rates_check.py EXE ISO DATA [--checks recorded,barrier,crane,meat,catch,jump,plane,beds] [--steps 33,17,7,2] [--port N] [--without]

recorded  cars on recorded ways: Just Business (250), the jet of Stowaway (168): where they are after 5 s, how long the way takes
barrier   the police pound's barrier: degrees after 3 s
crane     the magnet crane at the docks: metres after 1, 3 and 5 s with the stick held for 3 s
meat      The Meat Business: metres of the hanging meat in 4 s
catch     End of the Line: 100 frames of Sweet's fall from the ladder last 3.3 s
jump      a jump with the parachute from 420 m, far from the flying school: forward and sink speed in the fall and under the canopy, time and way to the ground
plane     the same out of an aeroplane, left in flight
beds      the dumper's bed, the dozer's blade, the packer's ramp: units a second with the stick held (`--without`: `timing beds 0`)
--without the repairs off (`timing scripts 0`, `timing beds 0`): the differences they take away. DATA: a folder for the game's files.
Exit 1: a number is more than its tolerance away from the first step's.
"""
import argparse
import math
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
import mission_start_check as missions  # noqa: E402
from net_harm_check import MOD, target_mod  # noqa: E402
from school_check import PED_VEHICLE, PLAYER_PED  # noqa: E402

GAME_MS = 0x66BA14      # the game's clock
BED_ANGLE = 0x8C8        # s16 in a car: where its moving part stands (sa_timing_beds.cpp)
LOCALS = 0x6F3AC0        # the running mission's variables (addr::kMissionLocals)
SCRIPT_LOCALS = 0x3C     # of another running script
RECORDED = ((250, 581, 1671.8, -1695.1, 19.5), (168, 592, 339.9, 2499.8, 15.5))  # recording, model, a place near its way
FLOAT = "local F=function(i) return (string.unpack('<f',string.pack('<i4',i))) end "  # a native without a table row gives raw numbers

RECORD = """WAY=nil thread(function() game.native(0x07C0,%d) while not game.native(0x07C1,%d) do wait() end
 local c=world.spawnVehicle(%d,%g,%g,%g+3,0) game.native(0x05EB,c,%d) local t0,out,t=game.native(0x01BD,game.OUT),nil,0
 while game.native(0x060E,c) and t<40000 do t=game.native(0x01BD,game.OUT)-t0 local x,y,z=vehicle.position(c)
 if t>=5000 and not out then out=string.format('%%.3f %%.3f %%.3f',x,y,z) end wait() end
 WAY=(out or '0 0 0')..' '..t world.deleteVehicle(c) end) return 1"""
FOLLOW = """STOP=nil local T,B=%d,%d local lx,ly events.on('frame',function() if STOP then return end
 local x,y,z=vehicle.position(T) local bx,by,bz=vehicle.position(B) if not x or not bx then return end
 local h=math.rad(vehicle.heading(T)) local fx,fy=-math.sin(h),math.cos(h) if lx and (x-lx)*fx+(y-ly)*fy<0 then fx,fy=-fx,-fy end lx,ly=x,y
 local wx,wy=x+fy*7-fx*2,y-fx*7-fy*2 vehicle.setHeading(B,math.deg(math.atan(-fx,fy)))
 if (bx-wx)^2+(by-wy)^2>9 or math.abs(bz-z)>4 then vehicle.setPosition(B,wx,wy,z) end game.native(0x04BA,B,vehicle.speed(T)) end) return 1"""


class Run:
    def __init__(self, a, work):
        self.g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=[target_mod(work)], save="outside", prefix="mission_rates_")

    def send(self, line):
        return self.g.send(line, 60.0)

    def lua(self, code):
        r = self.send("lua exec %s %s" % (MOD, " ".join(code.split("\n"))))
        if not r.startswith("ok"):
            raise RuntimeError("%s (%s)" % (r, code[:120]))
        return r[3:].strip().strip('"')

    def number(self, at, form="<i"):
        return struct.unpack(form, missions.guest_bytes(self.g, at, 4))[0]

    def put(self, at, value, form="<i"):
        self.send("poke 0x%x %s" % (at, struct.pack(form, value).hex()))

    def until(self, ask, wall, tick=0.5, each=None):
        end = time.time() + wall
        while time.time() < end:
            if ask():
                return True
            if each:
                each()
            time.sleep(tick)
        return False

    def trace(self, seconds, step, watch, pad=None):
        """rows (second, watched numbers ...) of every frame"""
        n = int(seconds * 1000 / step) + 1
        self.send("timing trace %d %s" % (n, ",".join("a:%x" % w for w in watch)))
        if pad:
            self.send("timing script " + pad)
        path, rows, end = os.path.join(self.g.work, "trace.csv"), [], time.time() + 300
        while len(rows) < n and time.time() < end:
            time.sleep(0.5)
            self.send("timing tracedump " + path)
            with open(path) as f:
                rows = [[float(v) for v in line.split(",")] for line in f.read().splitlines()[1:]]
        return [[(r[1] - rows[0][1]) / 1000] + r[10:] for r in rows]

    def place(self):
        return next((v[2] - v[1] for v in missions.scripts(self.g).values() if v[3]), 0)

    def start(self, number, place, wall=300):
        """mission `number`, its scenes skipped, until its script is at or behind `place`"""
        if not missions.start_mission(self.g, number) or not self.until(lambda: self.place() >= place, wall, 1, lambda: self.send("press Shift 150")):
            raise RuntimeError("mission %d did not get to %d (it is at %d)" % (number, place, self.place()))

    def jump(self, place):
        for at, base, _place, mission, _depth in missions.scripts(self.g).values():
            if mission:
                self.put(at + missions.WAKE, missions.NEVER)
                time.sleep(0.3)
                self.put(at + missions.PLACE, base + place)
                self.put(at + missions.WAKE, 0)


def at_second(rows, t, col=1):
    for a, b in zip(rows, rows[1:]):
        if b[0] >= t:
            return a[col] + (b[col] - a[col]) * ((t - a[0]) / (b[0] - a[0]) if b[0] > a[0] else 0)
    return rows[-1][col]


def var(k):
    return missions.SCRIPT_SPACE + 4 * k


def local(k):
    return LOCALS + 4 * k


# each check: once (r) -> its state; every (r, state, step) -> [(what, value, tolerance)]
def recorded(r, _state, _step):
    out = []
    for rec, model, x, y, z in RECORDED:
        r.lua("player.teleport(%g,%g,%g) return 1" % (x, y, z))
        time.sleep(3)
        r.lua(RECORD % (rec, rec, model, x, y, z, rec))
        r.until(lambda: r.lua("return WAY or 0") != "0", 240, 0.5)
        v = [float(n) for n in r.lua("return WAY").split()]
        out += [("%d %s after 5 s" % (rec, n), c, 0.5) for n, c in zip("xyz", v)] + [("%d takes ms" % rec, v[3], 60)]
    return out


def barrier_once(r):
    r.lua("player.teleport(1560,-1640,13.5) return 1")
    if not r.until(lambda: "impnd" in missions.scripts(r.g), 60):
        raise RuntimeError("the police pound's script did not start")
    time.sleep(5)


def barrier(r, _state, step):
    r.put(var(10724), -90.0, "<f")
    r.put(var(10720), 1)
    return [("degrees after 3 s", at_second(r.trace(3.5, step, [var(10724)]), 3) + 90, 1.5)]


def crane_once(r):
    r.put(var(1912), 0)  # the crane is out of use before its part of the story
    r.lua("player.teleport(-1550,125,20) return 1")
    if not r.until(lambda: "crane2" in missions.scripts(r.g), 60):
        raise RuntimeError("the crane's script did not start")
    mine = missions.scripts(r.g)["crane2"][0] + SCRIPT_LOCALS
    r.until(lambda: r.number(mine) == 1, 20)
    r.lua("player.teleport(%f,%f,%f) return 1" % tuple(r.number(mine + 4 * k, "<f") + (k == 3) for k in (1, 2, 3)))
    time.sleep(2)

    def triangle():
        r.send("padhold 1000")
        time.sleep(0.4)
        r.send("padhold 0")
    if not r.until(lambda: r.number(mine) >= 3, 40, 1.5, triangle):
        raise RuntimeError("CJ did not get into the crane")
    time.sleep(3)
    return [1]


def crane(r, state, step):
    state[0] = -state[0]
    rows = r.trace(5.2, step, [var(2732), var(2733)], "0:0:0:%d,3000:0:0:0" % state[0])
    way = lambda t: math.hypot(at_second(rows, t) - rows[0][1], at_second(rows, t, 2) - rows[0][2])  # noqa: E731
    return [("metres after %d s" % t, way(t), 0.6) for t in (1, 3, 5)]


def meat_once(r):
    r.start(90, 1283)
    r.lua("game.native(0x04BB,1) return 1")  # the inside of the building; its part of the mission from there
    r.jump(3553)
    if not r.until(lambda: r.place() >= 10552, 240, 1, lambda: r.send("press Shift 150")):
        raise RuntimeError("the abattoir's part did not start")
    time.sleep(1)


def meat(r, _state, _step):
    r.put(local(161), 1)
    r.put(local(176), 0.06, "<f")
    r.put(local(177), 0.0001, "<f")
    r.lua("WAY=nil " + FLOAT + """local h=%d local t0,s,lx,ly,done=nil,0 events.on('frame',function() if done then return end local t=game.native(0x01BD,game.OUT) t0=t0 or t
 local x,y=game.native(0x01BB,h,game.OUT,game.OUT,game.OUT) x,y=F(x),F(y) if lx then s=s+math.sqrt((x-lx)^2+(y-ly)^2) end lx,ly=x,y
 if t-t0>=4000 then done=true WAY=string.format('%%.3f',s) end end) return 1""" % r.number(local(154)))
    r.until(lambda: r.lua("return WAY or 0") != "0", 120)
    return [("metres in 4 s", float(r.lua("return WAY")), 0.5)]


def catch_once(r):
    r.start(112, 1)
    if not r.until(lambda: r.number(local(191)) == 1, 120, 0.3, lambda: r.send("press Shift 150")):
        raise RuntimeError("the chase of the fire truck did not start")
    r.lua(FOLLOW % (r.number(local(152)), r.number(local(153))))  # CJ's car stays with the truck: too far behind ends the mission


def catch(r, _state, step):
    r.put(local(171), 100.0, "<f")
    r.put(local(191), 2)
    rows = r.trace(4, step, [local(171)])
    return [("frames left after %d s" % t, at_second(rows, t), 2) for t in (1, 2, 3)]


def jumped(r, step, plane):
    """Stick forward in the fall, the parachute at a set second, then the stick let go."""
    r.send("timing step 16")
    r.lua("player.teleport(210,2502,18) return 1")
    time.sleep(3)
    r.send("trainer weapon 46 1")
    ped = r.number(PLAYER_PED)
    if plane:
        r.send("trainer veh 593 drive")
        time.sleep(3)
    thing = r.number(ped + PED_VEHICLE) if plane else ped
    r.send("timing step 1")  # little game time goes by until all is set
    at = r.number(thing + 0x14) + 0x30
    for k, v in enumerate((300.0, 2502.0, 420.0)):
        r.put(at + 4 * k, v, "<f")
    r.send("poke 0x%x %s" % (thing + 0x44, struct.pack("<3f", *((-0.8, 0, 0.1) if plane else (0, 0, -0.1))).hex()))
    r.send("timing script 0:%s:0:0,300:0:0:0,3000:0:0:-1,9000:2000:0:0,9200:0:0:0" % ("1000" if plane else "0"))
    r.send("timing cap %d" % round(3000 / step))  # at three times the speed
    r.send("timing step %d" % step)
    mine = r.number(ped + 0x14) + 0x30
    rows = r.trace(45, step, [mine, mine + 4, mine + 8])
    r.send("timing script")
    r.send("timing cap 0")
    down = next(q[0] for q in rows if q[0] > 9 and q[3] < rows[-1][3] + 0.3)
    out = []
    for name, a, b in (("the fall", 6.0, 8.5), ("the glide", 14.0, 24.0)):
        p, q = ([at_second(rows, t, k) for k in (1, 2, 3)] for t in (a, b))
        out += [("m/s forward in " + name, math.dist(p[:2], q[:2]) / (b - a), 0.7), ("m/s down in " + name, (p[2] - q[2]) / (b - a), 0.7)]
    end = [at_second(rows, down, k) for k in (1, 2)]
    if plane:  # he comes down on a hillside, each time at another height: the way down counts, not the ground
        return out + [("m high at %d s" % t, at_second(rows, t, 3), 15) for t in (3, 5, 9)]
    return out + [("s to the ground", down, 6), ("m from the start", math.dist(end, rows[0][1:3]), 40)]


def jump(r, _state, step):
    return jumped(r, step, False)


def plane_jump(r, _state, step):
    return jumped(r, step, True)


def beds(r, _state, step):
    out = []
    for k, (name, model) in enumerate((("dumper", 406), ("dozer", 486), ("packer", 443))):
        x = 390.0 - 45 * k
        r.lua("game.native(0x0247,%d) player.teleport(%g,2492,17.5) return 1" % (model, x))
        time.sleep(3)
        car = r.lua("game.native(0x0395,%g,2502.0,17.0,40.0,0) return world.spawnVehicle(%d,%g,2502.0,17.5,0.0)" % (x, model, x))
        time.sleep(2)
        r.lua("vehicle.enter(%s) return 1" % car)
        if not r.until(lambda: r.lua("return tostring(vehicle.playerIsIn(%s))" % car) == "true", 20):
            raise RuntimeError("CJ is not in the " + name)
        angle = r.number(r.number(PLAYER_PED) + PED_VEHICLE) + BED_ANGLE
        now = lambda: (r.number(GAME_MS), r.number(angle & ~3) << 16 >> 16)  # noqa: E731
        for key, ms in (("K", 4000), ("I", 3000)):  # the right stick down, up
            r.send("key %s down" % key)
            time.sleep(0.3)
            t0, a0 = now()
            r.until(lambda: r.number(GAME_MS) - t0 >= ms, 120, 0.02)
            t1, a1 = now()
            r.send("key %s up" % key)
            out.append(("%s %s units/s" % (name, "up" if key == "K" else "back"), abs(((a1 - a0 + 0x8000) & 0xFFFF) - 0x8000) * 1000 / (t1 - t0), 40))  # read from outside: two frames of 33 ms in 3 s are 11; without the repair 429 and 333 against 485
        r.send("native 0362 %d %g 2492.0 17.5" % (r.number(var(3)), x))
        time.sleep(1)
        r.lua("game.native(0x00A6,%s) return 1" % car)
    return out


CHECKS = {"recorded": (None, recorded), "barrier": (barrier_once, barrier), "crane": (crane_once, crane), "meat": (meat_once, meat),
          "catch": (catch_once, catch), "jump": (None, jump), "plane": (None, plane_jump),
          "beds": (None, beds)}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0], formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe")
    ap.add_argument("iso")
    ap.add_argument("data")
    ap.add_argument("--checks", default=",".join(CHECKS))
    ap.add_argument("--steps", default="33,17,7,2", help="ms per frame; the first one is what the others are compared with")
    ap.add_argument("--port", type=int, default=47990)
    ap.add_argument("--without", action="store_true")
    a = ap.parse_args()
    os.makedirs(a.data, exist_ok=True)
    wrong = 0
    for name in a.checks.split(","):
        once, every = CHECKS[name]
        r, first, state = None, None, None
        try:
            for step in (int(s) for s in a.steps.split(",")):
                if r is None:
                    r = Run(a, os.path.join(a.data, "mission_rates_mod"))
                    r.g.boot(2400.0)
                    r.send("trainer god 1")
                    state = once(r) if once else None
                r.send("timing scripts %d" % (not a.without))
                r.send("timing beds %d" % (not a.without))
                r.send("timing step %d" % step)
                time.sleep(0.5)
                rows = every(r, state, step)
                first = first or rows
                bad = [w for (w, v, slack), (_w, v0, _s) in zip(rows, first) if abs(v - v0) > slack]
                wrong += len(bad)
                print("%-4s %-9s %2d ms  %s%s" % ("BAD" if bad else "ok", name, step, ", ".join("%s %.2f" % (w, v) for w, v, _ in rows),
                                                  "  <- " + ", ".join(bad) if bad else ""), flush=True)
        except RuntimeError as e:
            wrong += 1
            print("BAD  %-9s %s" % (name, e), flush=True)
        finally:
            if r:
                r.g.close()
    print("mission_rates: %s" % ("%d numbers differ" % wrong if wrong else "all alike"))
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
