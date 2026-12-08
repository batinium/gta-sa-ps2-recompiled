#!/usr/bin/env python3
"""Hidden-run check of the Lua API 0.5 (docs/MODS.md "API"): vehicle.isInAir / isStopped, ped.vehicle, the player's
on-foot / in-vehicle queries, world.distance and the timers, run through `lua exec` in the example mod `stunt-timer`. ONE game
run (silent, hidden, a scratch copy of the data); never your running game.

    python3 tools/lua_api05_live.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> [--port 47963] [--keep]

Exits non-zero on a failure. The pure-Lua side (timers, distances, argument checks) is also in tools/lua_hud_check.py.
"""
import os
import re
import sys
import time
from argparse import ArgumentParser, RawDescriptionHelpFormatter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

MOD = os.path.join(ROOT, "examples", "mods", "stunt-timer")
check = gamectl.Checks()


def main():
    ap = ArgumentParser(description=__doc__, formatter_class=RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47963)
    a = ap.parse_args()
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=[MOD], keep=a.keep, timeout=120) as g:
        g.boot()
        check(g.wait_player(500), "a player after the boot")
        time.sleep(3)

        def ex(code, wait=0.3):
            r = g.send("lua exec stunt-timer " + code)
            print("  exec", code[:90], "->", r[:160], flush=True)
            time.sleep(wait)
            return r

        def vals(r):  # the values of an "ok a, b" reply as words
            return re.split(r"[\s,]+", r[3:].strip()) if r.startswith("ok") else ["ERR:" + r]

        print(g.send("lua list"))
        check("0.5" in ex("return game.api"), "game.api is 0.5")
        check("13" in ex("return world.distance(0, 0, 0, 3, 4, 12)"), "world.distance")
        check(vals(ex("return player.isOnFoot(), player.isInVehicle(), player.isOnBike()")) == ["true", "false", "false"], "on foot: isOnFoot only")
        check("nil" in ex("return ped.vehicle(player.ped())"), "ped.vehicle: nil on foot")

        # move first (also `player.teleport`): in a new game's first spot a car dropped from the air can stay frozen, with no
        # collision loaded under it, and then it is "in the air" for good; after the move it falls and lands like any car
        ex("player.teleport(2495.0, -1690.0, 14.0); return true", 8)
        ex("T = world.spawnVehicle(411); return T ~= nil", 6)               # a car in front of the player, let it settle
        probe = ("local x, y, z = vehicle.position(T); return string.format('z=%.2f ground=%.2f speed=%.2f air=%s stopped=%s', z, "
                 "world.groundZ(x, y, z + 1) or -1, vehicle.speed(T), tostring(vehicle.isInAir(T)), tostring(vehicle.isStopped(T)))")
        ex(probe)
        check("stopped=true" in ex(probe) and "air=false" in ex(probe), "a car at rest: isStopped true, isInAir false")
        ex("local x, y, z = vehicle.position(T); vehicle.setPosition(T, x, y, z + 40); return true", 0.3)
        for _ in range(3):
            ex(probe, 0.3)
        check(vals(ex("return vehicle.isInAir(T), vehicle.isStopped(T)", 0.2)) == ["true", "false"], "isInAir true and isStopped false while it falls")
        for _ in range(16):                                                   # it lands
            time.sleep(0.5)
            if "air=false" in ex(probe, 0):
                break
        check("air=false" in ex(probe), "isInAir: false again after landing")
        check("true" in ex("return vehicle.distanceTo(T, vehicle.position(T)) < 0.01"), "vehicle.distanceTo itself is 0")

        ex("vehicle.enter(T)", 1.5)
        check(vals(ex("return player.isInVehicle(), player.isOnFoot()")) == ["true", "false"], "in the car: isInVehicle only")
        check("true" in ex("return ped.vehicle(player.ped()) == T"), "ped.vehicle is the car")
        check("false" in ex("return player.isOnBike()"), "a car is not a bike")

        ex("N, HIT, AFTER = 0, nil, nil; E = timer.every(200, function() N = N + 1 end); timer.after(500, function(x) HIT = x end, 'arg'); return true", 1.4)
        check("arg" in ex("return HIT"), "timer.after fired once with its argument")
        n = ex("return N")
        check(vals(n)[0].isdigit() and 3 <= int(vals(n)[0]) <= 8, "timer.every ran about every 200 ms in 1.4 s (" + n.strip() + ")")
        check("true" in ex("return timer.cancel(E)") , "timer.cancel")
        ex("M = N", 0.8)
        check("true" in ex("return N == M"), "a cancelled timer stops")

        ex("world.deleteVehicle(T)", 0.5)
        r = ex("return vehicle.isInAir(T)")
        check("nil" in r or "not a live" in r or "error" in r.lower(), "a stale handle is an error message, not a crash")
        print(g.send("lua list"))
        check("errors=0" in g.send("lua list"), "lua list: errors=0")
        log = g.send("lua log stunt-timer")
        check("error" not in log.lower().replace("errors=0", ""), "lua log has no errors")
    sys.exit(1 if check.fails else 0)


if __name__ == "__main__":
    main()
