#!/usr/bin/env python3
"""Hidden-run check of car mod hot-swapping (HOTSWAP, src/game/sa_moddraw.cpp): a car mod turned off / on at runtime changes
the car at once, also while the game holds the car's model (a car of it on the street). Starts the game hidden on its own
control port with a scratch copy of the data and of ONE car mod folder (never your running game, no window):

  1 spawn the mod's car (mod on): drawn as the PC model
  2 `mods disable MOD`: no longer drawn as the PC model (no `held:CAR(old_pc)`); later a new car of it neither
  4 (off) `trainer modreload` (the game loads the disc's model), on: the PC model at once, `held:CAR(disc_ref)`
  5 `trainer modreload` (the game loads the stand-in): the hold ends, still the PC model
  3 off, spawn, `mods enable MOD` (the game still has the stand-in): the PC model at once, no hold

    python3 tools/mods_hotswap_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> \\
        --mods "<mods dir>/Tofas_2007" [--car primo --id 547] [--port 48950] [--shots DIR]

Exits non-zero on a failure. `--env SA_MODDRAW_HOTSWAP=0` shows the CARS8 hold (fails: the car keeps its old model).
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402


def car_state(g, car):
    """(PC models in the registry with this name, held entries of this name) from `moddraw models`."""
    r = g.send("moddraw models")
    held = re.findall(r"held:%s\((\w+)\)" % re.escape(car), r)
    pc = re.findall(r";; %s \(" % re.escape(car), r)
    return len(pc), held


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 48950, mods=True)
    ap.add_argument("--car", default="primo", help="model name the mod replaces")
    ap.add_argument("--id", default="547", help="its vehicle model id (trainer veh)")
    ap.add_argument("--env", nargs="*", default=[], help="K=V for the game")
    ap.add_argument("--shots", help="save a screenshot per step here")
    a = ap.parse_args()
    if len(a.mods) != 1:
        sys.exit("give exactly one car mod folder with --mods")
    mod = os.path.basename(a.mods[0].rstrip("/"))
    env = dict(kv.split("=", 1) for kv in a.env)
    check = gamectl.Checks()

    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=a.mods, env=env, keep=a.keep, timeout=120) as g:
        def step(command, settle, shot=None):
            r = g.send(command)
            time.sleep(settle)
            if shot and a.shots:
                os.makedirs(a.shots, exist_ok=True)
                g.send("screenshot " + os.path.join(os.path.abspath(a.shots), shot + ".png"))
            return r

        def reload_model():  # the game loads the car's model again (what the mods serve now) and respawns one
            g.send("trainer eject")
            time.sleep(2)
            r = g.send("trainer modreload " + a.id)
            print("     modreload: " + r[:160], flush=True)
            return r.startswith("ok")

        if not g.wait(900):
            sys.exit("game did not answer")
        if not g.wait_player(500):
            sys.exit("no player")
        step("trainer tp 2495 -1665 13.4", 10)  # Grove Street, outdoors
        check(step("trainer veh " + a.id, 8, "1_on").startswith("ok"), "spawn %s (mod on)" % a.car)
        pc, held = car_state(g, a.car)
        check(pc >= 1, "1 mod on: %s drawn as a PC model (%d)" % (a.car, pc))
        # (the disc-model case first: modreload despawns only the last spawned car, so one car of the model exists here)
        check(step("mods disable " + mod, 6, "2_off").startswith("ok"), "mods disable " + mod)
        pc, held = car_state(g, a.car)
        check(pc == 0 and "old_pc" not in held, "2 mod off: %s no longer drawn as the PC model (pc=%d held=%s)" % (a.car, pc, held))
        check(reload_model(), "4 trainer modreload (mod off: the game loads the disc's model)")
        time.sleep(8)
        step("mods enable " + mod, 6, "4_on_disc_held")
        pc, held = car_state(g, a.car)
        check(pc >= 1 and held == ["disc_ref"], "4 mod on, the game has the disc's model: the PC model mapped onto it (pc=%d held=%s)" % (pc, held))
        check(reload_model(), "5 trainer modreload (the game loads the stand-in)")
        time.sleep(8)
        step("moddraw", 0, "5_reloaded")
        pc, held = car_state(g, a.car)
        check(pc >= 1 and not held, "5 the hold ended, the PC model is mapped onto the stand-in (pc=%d held=%s)" % (pc, held))
        step("mods disable " + mod, 6)
        step("trainer veh " + a.id, 8, "2_off_spawn")
        pc, held = car_state(g, a.car)
        check(pc == 0 and "old_pc" not in held, "2 mod off: a new %s is not the PC model (pc=%d held=%s)" % (a.car, pc, held))
        check(step("mods enable " + mod, 6, "3_on_again").startswith("ok"), "mods enable " + mod)
        pc, held = car_state(g, a.car)
        check(pc >= 1 and not held, "3 mod on again (the game has the stand-in): the PC model at once, no hold (pc=%d held=%s)" % (pc, held))
    if check.fails:
        sys.exit("FAILED: %d" % len(check.fails))
    print("all ok")


if __name__ == "__main__":
    main()
