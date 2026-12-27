#!/usr/bin/env python3
"""What a friend does to a street car, and what it costs who got into it a moment ago (docs/MULTIPLAYER.md "Rules"), with two real hidden games.

    python3 tools/net_guard_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--old]

The host's news leave late, so for a moment the friend's game still has the street car the host has just got into, and hits or blows it up there.
With "Players can hurt each other" off the host's car and the host must not notice; a car nobody sits in is hit as always. The same for what the
friend blows up beside the host (a car of the friend's streets, one of the host's, the friend's own): it is seen, and costs the host nothing. What
stands beside it on the street is hit in the friend's game, as by a shot, and is only written down here. With the rule on all of it counts, and at once.
What blew up while the host stood in the pause menu is only a wreck afterwards, without an explosion, whatever the rule. --old (SA_NET_GUARD=0): the rules before 0.1.3, which this check
then has to find. Exits non-zero when a check fails.
"""
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from net_boom_check import things  # noqa: E402
from net_echo_check import MODEL_WORD, VEHICLE_POOL, VEHICLE_SIZE  # noqa: E402
from net_feel_check import SPOT  # noqa: E402
from net_feel import trace_rows  # noqa: E402
from net_hard_check import closeMenu, inMenu  # noqa: E402
from net_harm_check import lua, with_target_mod  # noqa: E402
from net_play_check import together, waitFor  # noqa: E402
from mission_start_check import guest_bytes  # noqa: E402

ADDRESS, CAR, NEAR, LATE_MS = "127.0.0.1:7841", 400, 404, 700
WHOLE_MAP, HURT = 4, 2  # sa_net::Rules


def cars_of(game, model):
    """the script handles of all cars of this model in a game's world"""
    pool = struct.unpack("<I", guest_bytes(game, VEHICLE_POOL, 4))[0]
    first, flags, size = struct.unpack("<3I", guest_bytes(game, pool, 12))
    used = [(s, f) for s, f in enumerate(guest_bytes(game, flags, size)) if not f & 0x80]
    return [s << 8 | f for s, f in used if struct.unpack("<I", guest_bytes(game, first + s * VEHICLE_SIZE + MODEL_WORD, 4))[0] >> 16 == model]


def main():
    ap = gamectl.hidden_parser(__doc__, 47980, keep=True, save="outside")
    ap.add_argument("--old", action="store_true", help="the rules before 0.1.3")
    a = ap.parse_args()
    check = gamectl.Checks()
    host, friend = games = with_target_mod(a, 2, "guard", env={"SA_NET_GUARD": "0"} if a.old else {})

    def health(what="vehicle.health(T)"):
        return float(lua(host, "return " + what))

    def shown(owner, x, y=0.0):
        """a parked car of `owner`'s streets, T there, and what the other game calls its copy"""
        other = friend if owner is host else host
        old = cars_of(other, CAR)
        lua(owner, "T = world.spawnVehicle(%d, %.2f, %.2f, %.2f, 0) vehicle.setHealth(T, 1000)" % (CAR, SPOT[0] + x, SPOT[1] + y, SPOT[2]))
        found = []
        waitFor(lambda: found.extend(h for h in cars_of(other, CAR) if h not in old) or found, 15)
        time.sleep(1.5)
        return found[0] if found else 0

    def strike(copy, gone):
        lua(friend, "game.native(0x020B, %s)" % copy if gone else "vehicle.setHealth(%s, vehicle.health(%s) - 150)" % (copy, copy))  # EXPLODE_CAR

    def clear():
        lua(host, "if player.isInVehicle() then local x, y, z = player.position() game.native(0x0362, player.ped(), x + 3, y, z) end")  # WARP_CHAR_FROM_CAR_TO_COORD
        time.sleep(0.5)
        lua(host, "world.deleteVehicle(T) T = nil")
        time.sleep(3)

    def sit_and_strike(gone):
        """the host gets into a street car and the friend, who has not heard of it, hits it; (they really did so, ms until it cost something)"""
        copy = shown(host, -9)  # away from where something burned a moment ago
        if not copy:
            return False, 0
        lua(host, "game.native(0x036A, player.ped(), T)")  # WARP_CHAR_INTO_CAR
        time.sleep(0.15)
        sat = lua(host, "return player.isInVehicle()") == "true"
        still = copy in cars_of(friend, CAR)
        strike(copy, gone)
        t0 = time.time()
        waitFor(lambda: health() < 990, 2.0, 0.02)
        took = (time.time() - t0) * 1000
        time.sleep(2.0 - min(2.0, took / 1000))
        return sat and still, took

    def stand_back():
        host.send("trainer tp %f %f %f" % SPOT)
        friend.send("trainer tp %f %f %f" % (SPOT[0], SPOT[1] - 12, SPOT[2]))
        time.sleep(2)
        lua(host, "ped.setHealth(player.ped(), 100)")

    def blast(name, whose, costs, paused=False):
        """the friend blows a car up 5 m from the host, who has a car and a person of the streets beside them"""
        stand_back()
        place = (SPOT[0] + 5, SPOT[1])
        lua(host, "N = world.spawnVehicle(%d, %.2f, %.2f, %.2f, 90) vehicle.setHealth(N, 1000) W = world.spawnPed(7, 4, %.2f, %.2f, %.2f)" %
            (NEAR, place[0] + 1, place[1] + 6, SPOT[2], place[0] - 1, place[1] - 4, SPOT[2]))
        if whose == "the friend's own car":
            lua(friend, "T = world.spawnVehicle(%d, %.2f, %.2f, %.2f, 0) game.native(0x036A, player.ped(), T)" % (CAR, *place, SPOT[2]))
            time.sleep(4)
        elif not check(shown(host if whose == "the host's streets" else friend, 5), "%s: both games have the car" % name):
            return
        copy = "T"
        if whose == "the host's streets":
            copy = min(cars_of(friend, CAR), key=lambda h: abs(float(lua(friend, "local x = vehicle.position(%d) return x" % h)) - place[0]))
        before = health("player.health()"), health("vehicle.health(N)"), health("ped.health(W)")
        path = os.path.join(host.work, "blast.trace")
        host.send("net trace " + path)
        if paused:
            host.send("press Escape 100")
            check(waitFor(lambda: inMenu(host), 5), "%s: the host is in the pause menu" % name)
        strike(copy, True)
        if paused:
            time.sleep(4)
            check(closeMenu(host), "%s: the host is back" % name)
        time.sleep(2.5)
        host.send("net trace")
        after = health("player.health()"), health("vehicle.health(N)"), health("ped.health(W)")
        seen = [b for b in things(trace_rows(path), "boom") if abs(b[0][1][1] - place[0]) < 4 and abs(b[0][1][2] - place[1]) < 4]
        print("     %s: host %.0f -> %.0f, car beside %.0f -> %.0f, person %.0f -> %.0f" % (name, *(v for pair in zip(before, after) for v in pair)), flush=True)
        if paused:
            check(any(health("vehicle.health(%d)" % h) <= 0 for h in cars_of(host, CAR)), "%s: it is a wreck" % name)
        check(bool(seen) != paused, "%s: %s" % (name, "no explosion any more" if paused else "the host sees it blow up"))
        check((after[0] < before[0] - 1) == costs, "%s: %s" % (name, "it costs the host" if costs else "and is not hurt"))
        lua(host, "world.deleteVehicle(N) world.deletePed(W) N, W = nil, nil")
        lua(friend if whose == "the friend's streets" else host, "if T then world.deleteVehicle(T) T = nil end")

    try:
        together(*[g.boot for g in games])
        for g in games:
            g.run("trainer neverwanted 1", "trainer weather 1", "trainer time 12 0 freeze", "density 0 0")
        host.send("net host " + ADDRESS)
        host.send("net rules %d" % WHOLE_MAP)
        friend.send("net join " + ADDRESS)
        if not check(waitFor(lambda: all("players=3 " in g.send("net") for g in games), 40), "two games are in one session"):
            return 1
        host.send("trainer tp %f %f %f" % SPOT)
        friend.send("trainer tp %f %f %f" % (SPOT[0], SPOT[1] - 12, SPOT[2]))
        time.sleep(6)
        host.send("net link %d 0 0" % LATE_MS)
        time.sleep(3)

        copy = shown(host, 6)
        if check(copy, "the friend's game has the parked car"):
            strike(copy, False)
            time.sleep(1.5)
            check(700 < health() < 990, "nobody sits in it: a friend's hit counts, health %.0f" % health())
        clear()
        for gone, what in ((False, "hit"), (True, "blown up")):
            if gone:
                for whose in ("the friend's streets", "the host's streets"):
                    blast("a car of %s" % whose, whose, a.old)
                stand_back()
            really, _ = sit_and_strike(gone)
            car, body = health(), health("player.health()")
            print("     %s while the host sits in it: car %.0f, host %.0f" % (what, car, body), flush=True)
            check(really, "%s: the host sat in it, and the friend's game still had it on the street" % what)
            unhurt = car > 990 and body > 0
            check(unhurt != a.old, "%s: %s" % (what, "it costs the host (the old rules)" if a.old else "the rule is off: the host and the car are as before"))
            if body > 0:
                clear()
        if not a.old:
            host.send("net rules %d" % (WHOLE_MAP | HURT))
            time.sleep(3)
            stand_back()
            really, took = sit_and_strike(False)
            car = health()
            print("     the rule is on: car %.0f after %.0f ms" % (car, took), flush=True)
            check(really and 700 < car < 990 and took < 500, "the rule is on: a friend's hit on the car the host has just taken counts, and at once")
            clear()
            blast("the rule is on, a car of the friend's streets", "the friend's streets", True)
            blast("the rule is on, during a pause", "the friend's streets", False, True)
            host.send("net rules %d" % WHOLE_MAP)
            time.sleep(3)
            blast("during a pause", "the friend's streets", False, True)
            blast("the friend's own car", "the friend's own car", False)  # the last one: it is the friend's end
        for g in games:
            check(g.send("trainer status").startswith("ok ped="), "game %d still runs" % games.index(g))
    finally:
        for g in games:
            g.close()
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
