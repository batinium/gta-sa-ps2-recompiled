#!/usr/bin/env python3
"""Hidden check: spawning a vehicle with the trainer's driver option while CJ already rides another one
(src/game/sa_trainer.cpp spawnVehicle, SA_TRAINER_DRIVE_SWAP / SA_TRAINER_DRIVE_CAM).

    python3 tools/veh_swap_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/> [--shots DIR]

Cases (each: spawn A, wait, spawn B, wait; read from guest memory): on foot -> BMX, BMX -> car, car -> BMX, car -> same car.
Per case: CJ's vehicle (ped+0x5CC, flag 0x100) is the newest spawn, the old vehicle's driver slot no longer names CJ, and the
ACTIVE camera's target (TheCamera + 0x174 + 0x238 * active + 0x21C) is the new vehicle, not the old one.
"""
import os
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import argparse  # noqa: E402
import gamectl  # noqa: E402

PLAYERS_PED = 0x007095D0
THE_CAMERA = 0x006FE530
CAM_ARRAY, CAM_STRIDE, CAM_TARGET = 0x174, 0x238, 0x21C
PED_FLAGS, PED_VEHICLE, VEH_DRIVER = 0x4A4, 0x5CC, 0x468
BMX, CAR = 481, 411


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47957, keep=False)
    ap.add_argument("--shots", help="folder for screenshots (outside git)")
    ap.add_argument("--tp", default="2495 -1688 14.5", help="open ground: x y z")
    a = ap.parse_args()
    check = gamectl.Checks("  ")
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="vehswap_", skip=("mods*", "recordings")) as g:
        g.boot(300.0)

        def u32(addr):
            return struct.unpack("<I", bytes.fromhex(g.send("peek 0x%x 4" % addr).split()[1]))[0]

        def u8(addr):
            return bytes.fromhex(g.send("peek 0x%x 1" % addr).split()[1])[0]

        def spawn(model):
            for _ in range(4):
                try:
                    r = g.send("trainer veh %d drive" % model, 60.0)
                    break
                except OSError:
                    time.sleep(5)
            time.sleep(4.0)
            return int(r.split("vehicle ")[1].split()[0], 16) if "vehicle " in r else 0

        def state():
            ped = u32(PLAYERS_PED)
            cam = THE_CAMERA + CAM_ARRAY + CAM_STRIDE * u8(THE_CAMERA + 0x59)
            return ped, u32(ped + PED_VEHICLE) if u32(ped + PED_FLAGS) & 0x100 else 0, u32(cam + CAM_TARGET)

        g.send("trainer god 1")
        g.send("trainer time 12 0 freeze")
        g.send("trainer tp " + a.tp)
        time.sleep(8)
        prev = 0
        for n, (name, model) in enumerate((("on foot -> BMX", BMX), ("BMX -> car", CAR), ("car -> BMX", BMX), ("BMX -> BMX", BMX), ("BMX -> car", CAR))):
            veh = spawn(model)
            ped, cur, camt = state()
            print("%s: spawned %08x, CJ in %08x, camera target %08x (old %08x)" % (name, veh, cur, camt, prev), flush=True)
            check(veh != 0 and cur == veh, name + ": CJ sits in the new vehicle")
            check(camt == veh, name + ": the camera follows the new vehicle")
            if prev and prev != veh:
                check(u32(prev + VEH_DRIVER) != ped, name + ": the old vehicle no longer names CJ as its driver")
            if a.shots:
                os.makedirs(a.shots, exist_ok=True)
                g.send("screenshot " + os.path.join(a.shots, "swap_%d.png" % n))
            prev = veh
    if check.fails:
        print("veh_swap: FAIL (%d)" % len(check.fails))
        raise SystemExit(1)
    print("veh_swap: PASS")


if __name__ == "__main__":
    main()
