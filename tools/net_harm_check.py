#!/usr/bin/env python3
"""What a passenger's bullets cost (docs/MULTIPLAYER.md), shot by shot, with three real hidden games: the host drives, a guest rides and shoots,
a third player stands on the street.

    python3 tools/net_harm_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--link 25 5 1]

A car, a person and the third player stand at a fixed place beside the parked car, one at a time. Every bullet's line is known (`net trace`): the ones
that go through the target count as hits, and the target's health is asked in its owner's own game. The same car and person shot by the
driver, once with the session open and once after `net leave`, are the measure: a hit must cost the same. Exits non-zero when a check fails.
"""
import math
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from net_feel_check import SPOT, last_row, new_shots, trace_rows, wrap  # noqa: E402
from net_play_check import field, together, waitFor  # noqa: E402

ADDRESS, MOD, UZI, SIDE = "127.0.0.1:7837", "harmtest", 28, 7.0
HOLD = "game.native(0x0173, T, %d) game.native(0x04D7, T, 1)"  # SET_CHAR_HEADING: seen from the side a person is 0.2 m wide, and the crosshair stood beside them; FREEZE_CHAR_POSITION


def lua(g, code):
    r = g.send("lua exec %s %s" % (MOD, code), 30.0)
    if not r.startswith("ok"):
        sys.exit("lua: %s: %s" % (code, r))
    return r[3:].strip()


def target_mod(folder):
    mod = os.path.join(folder, MOD)
    os.makedirs(os.path.join(mod, "scripts"), exist_ok=True)
    with open(os.path.join(mod, "mod.ini"), "w") as f:
        f.write("name=%s\nauthor=test\nversion=1\ndescription=places targets for net_harm_check\npermissions=native_any\n" % MOD)
    with open(os.path.join(mod, "scripts", "main.lua"), "w") as f:
        f.write("log('ready')\n")
    return mod


def with_target_mod(a, count, prefix, **more):
    """so many hidden games for the options of gamectl.hidden_parser, all with the mod that lua() talks to"""
    mod = target_mod(os.path.join(a.data if os.access(a.data, os.W_OK) else ".", "..", prefix + "_mod"))
    return [gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + i, mods=[mod], keep=a.keep, prefix="%s_%d_" % (prefix, i), save=a.save, **more) for i in range(count)]


def passes(row, shot, at, car):
    """does this bullet go through a car (side on) or a standing person? The game's line starts at the camera and goes through the crosshair,
    not at the gun: from a car the two are a metre apart beside somebody 6 m away"""
    gun, to = row["cam"][1:4], shot[5:8]
    flat = math.dist(gun[:2], to[:2])
    ux, uy = (to[0] - gun[0]) / flat, (to[1] - gun[1]) / flat
    along = (at[0] - gun[0]) * ux + (at[1] - gun[1]) * uy
    beside = abs((at[0] - gun[0]) * -uy + (at[1] - gun[1]) * ux)
    if along <= 0 or flat < along - (1.6 if car else 0.6):
        return False
    high = gun[2] + (to[2] - gun[2]) * min(1.0, along / flat) - at[2]
    return beside < (1.9 if car else 0.3) and -(0.6 if car else 0.9) < high < (0.4 if car else 0.8)


class Shooter:
    """`number` leans out, brings the crosshair onto a place by where the last bullet went, and keeps it there"""

    def __init__(self, g, number, fine=0.009):  # fine: how far off (radians) still counts as on it; a rifle's spread needs that much
        self.g, self.number, self.file, self.fine = g, number, None, fine

    def start(self, name):
        self.file = os.path.join(self.g.work, name + ".trace")
        self.g.send("net trace " + self.file)
        self.g.run("key MouseRight down", "key MouseLeft down")

    def onto(self, at, seconds=25):
        last, good, end = None, 0, time.time() + seconds
        while time.time() < end and good < 3:
            row = last_row(self.file)
            shot = row.get("shot%d" % self.number) if row else None
            if not shot or shot[0] == last:
                time.sleep(0.03)
                continue
            if last is not None:
                gun = row["cam"][1:4]
                off = wrap(math.atan2(-(at[0] - gun[0]), at[1] - gun[1]) - math.atan2(-(shot[5] - gun[0]), shot[6] - gun[1]))
                up = math.atan2(at[2] - gun[2], math.dist(at[:2], gun[:2])) - math.atan2(shot[7] - gun[2], math.dist(shot[5:7], gun[:2]))
                good = good + 1 if abs(off) < self.fine and abs(up) < 0.02 else 0
                if not good:
                    self.g.send("mouse %d %d 1" % (round(-off * 200), round(-up * 200)))
                    time.sleep(0.15)  # the next bullet that knows of it
                    row = last_row(self.file)
                    shot = row["shot%d" % self.number] if row and "shot%d" % self.number in row else shot
            last = shot[0]
        return good >= 3

    def hold(self, seconds, until=lambda: False):
        """shoots on; two seconds after the last move of the mouse the game turns a driver's view back to the road, so it moves by a hair"""
        end, way = time.time() + seconds, 1
        while time.time() < end and not until():
            self.g.send("mouse %d 0 1" % way)
            way = -way
            time.sleep(0.4)

    def stop(self):
        self.g.run("key MouseLeft up", "key MouseRight up")
        self.g.send("net trace")
        return trace_rows(self.file)


def cost_of_hits(check, name, shooter, at, car, health, heal, seconds=4.0, floor=300.0):
    """(hits by line, what they cost in the owner's game)"""
    shooter.start(name.replace(" ", "_"))
    if not check(shooter.onto(at), "%s: the bullets go onto it" % name):
        shooter.stop()
        return None
    heal()  # aiming has cost something already; the bullets count from the next frame on
    first, before = last_row(shooter.file)["shot%d" % shooter.number][0], health()
    shooter.hold(seconds, lambda: health() <= floor)
    rows = shooter.stop()
    time.sleep(1.0)
    after = health()
    shots = [(r, s) for r, s in new_shots(rows, shooter.number) if s[0] > first]
    hits = [s for r, s in shots if passes(r, s, at, car)]
    said = sum(s[8] == (2 if car else 3) for _, s in shots)
    cost = (before - after) / said if said else 0.0
    print("     %-34s %3d shots, %3d through it, %3d the game says hit it; health %.0f -> %.0f: %.1f a hit" %
          (name, len(shots), len(hits), said, before, after, cost), flush=True)
    check(abs(said - len(hits)) <= 1 + len(shots) // 10, "%s: what the crosshair is on is hit: %d of %d" % (name, said, len(hits)))
    return said, cost


def main():
    ap = gamectl.hidden_parser(__doc__, 47970, keep=True, save="outside")
    ap.add_argument("--link", type=int, nargs=3, metavar=("DELAY", "JITTER", "LOSS"))
    a = ap.parse_args()
    check = gamectl.Checks()
    games = with_target_mod(a, 3, "harm")
    host, guest, third = games

    def place(g, what="vehicle.position(player.vehicle())"):
        return tuple(float(v) for v in lua(g, "return " + what).replace(",", " ").split()[:3])

    def target(kind, x, y):
        """a car side on, or a person who may not walk, that belongs to the host; where to aim: the door, below the windows, or the chest"""
        at = (x, y)
        lua(host, "if T then if K == 'car' then world.deleteVehicle(T) else world.deletePed(T) end T = nil end K = '%s'" % kind)
        if kind == "car":
            lua(host, "T = world.spawnVehicle(400, %.2f, %.2f, %.2f, 0) vehicle.setHealth(T, 1000)" % (at + (SPOT[2],)))
        else:
            lua(host, "T = world.spawnPed(7, 4, %.2f, %.2f, %.2f) ped.setHealth(T, 1000) %s" % (at + (SPOT[2] - 1, HOLD % (270 if x < here[0] else 90))))
        time.sleep(3)
        x, y, z = place(host, "%s.position(T)" % ("vehicle" if kind == "car" else "ped"))
        return x, y, z - (0.4 if kind == "car" else 0.0)

    def left(kind):
        return lambda: float(lua(host, "return %s.health(T)" % ("vehicle" if kind == "car" else "ped")))

    def heal(kind):
        return lambda: lua(host, "%s.setHealth(T, 1000)" % ("vehicle" if kind == "car" else "ped"))

    try:
        together(*[g.boot for g in games])
        for g in games:
            g.run("trainer god 1", "trainer neverwanted 1", "trainer weather 1", "trainer time 12 0 freeze", "density 0 0")
        host.send("trainer tp %f %f %f" % SPOT)
        time.sleep(5)
        lua(host, "player.setHeading(0)")
        time.sleep(0.5)
        host.run("trainer veh 567 drive", "trainer weapon %d 9000" % UZI)
        waitFor(lambda: lua(host, "return player.isInVehicle()") == "true", 10)
        time.sleep(2)
        here = place(host)
        host.send("net host " + ADDRESS)
        host.send("net rules 6")
        driver, measured = Shooter(host, 0, 0.0035), {}
        for kind in ("car", "ped"):
            at = target(kind, here[0] - SIDE, here[1])
            health = left(kind)
            measured[kind] = cost_of_hits(check, "driver, nobody else there: " + kind, driver, at, kind == "car", health, heal(kind))
            # the same without a session: no lines then, but the crosshair has not moved, so every bullet counts
            driver.start("again")
            ok = driver.onto(at)
            host.send("net leave")
            heal(kind)()
            driver.hold(0.5)
            had, ammo = health(), float(lua(host, "return player.ammo(%d)" % UZI))
            driver.hold(3)
            lost, used = had - health(), ammo - float(lua(host, "return player.ammo(%d)" % UZI))
            host.run("key MouseLeft up", "key MouseRight up")
            print("     single player, the driver: %s: %.0f bullets cost %.0f: %.1f each" % (kind, used, lost, lost / max(used, 1)), flush=True)
            check(ok and used > 5 and lost > 0, "single player: the driver's bullets hurt the %s" % kind)
            measured["alone " + kind] = (used, lost / max(used, 1))
            time.sleep(1)
            host.send("net host " + ADDRESS)
            host.send("net rules 6")
            time.sleep(1)

        for g in (guest, third):
            g.send("net join " + ADDRESS)
        if not check(waitFor(lambda: all("players=7 " in g.send("net") for g in games), 40), "three games are in one session"):
            return 1
        if a.link:
            for g in games:
                g.send("net link %d %d %d" % tuple(a.link))
        third.send("trainer tp %f %f %f" % (SPOT[0] - 15, SPOT[1] - 15, SPOT[2]))
        here = place(host)
        guest.send("trainer tp %f %f %f" % (here[0] + 2.5, here[1], SPOT[2]))
        time.sleep(5)
        guest.send("trainer weapon %d 9000" % UZI)
        guest.send("net ride 0")
        if not check(waitFor(lambda: " me=ride" in guest.send("net"), 10), "the guest sits next to the driver"):
            print(guest.send("net"))
            return 1
        rider = Shooter(guest, 1, 0.0035)
        for kind in ("car", "ped"):
            at = target(kind, here[0] + SIDE, here[1])
            got = cost_of_hits(check, "passenger: the host's " + kind, rider, at, kind == "car", left(kind), heal(kind))
            want = measured[kind]
            check(got and want and got[0] > 5 and want[1] > 0 and abs(got[1] / want[1] - 1) < 0.25,
                  "a passenger's hit costs the host's %s what a driver's does: %.1f and %.1f" % (kind, got[1] if got else 0, want[1] if want else 0))
        target("ped", here[0] - 60, here[1])  # out of the way
        third.run("trainer god 0", "trainer tp %f %f %f" % (here[0] + SIDE, here[1], SPOT[2]))
        time.sleep(5)
        lua(third, "player.setHealth(100)")
        at = place(third, "player.position()")
        got = cost_of_hits(check, "passenger: the third player", rider, at, False, lambda: float(lua(third, "return player.health()")),
                           lambda: lua(third, "player.setHealth(100)"), 4.0, 40.0)
        want = measured["ped"]
        check(got and got[1] > 0, "a passenger's bullets hurt another player: %.1f a hit (a person: %.1f)" % (got[1] if got else 0, want[1] if want else 0))
        print("     a guest said %s States,messages within a second at the most" % field(host, "most"), flush=True)
        for g in games:
            check(g.send("trainer status").startswith("ok ped="), "game %d still runs" % games.index(g))
    finally:
        for g in games:
            g.close()
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
