#!/usr/bin/env python3
"""Hidden check of the engine's sound after the trainer put CJ out of one vehicle into the next (src/game/sa_trainer.cpp, public issue 56): the
game's one "who drives" and "who hears the radio" have to name CJ in every new vehicle, else its engine never hears the gas and the brake.

    python3 tools/trainer_swap_check.py --exe build/sa --iso ISO --data DATA

SA_TRAINER_SPAWN_SETTLE=0 in the environment brings the fault back. Exits non-zero when a check fails.
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

DRIVER = 0x0066C9B0  # $gp+0x18C0, the radio's at +0x18C4: CJ's address or 0
MODELS = (411, 522, 560, 520, 411, 487, 522, 460, 481, 520, 560)  # car, motorbike, jet, helicopter, seaplane, bicycle

if __name__ == "__main__":
    a = gamectl.hidden_parser(__doc__, 47747, keep=True, save="outside").parse_args()
    check = gamectl.Checks()
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, keep=a.keep, prefix="trainer_swap_", save=a.save) as g:
        g.boot()
        g.run("trainer god 1", "trainer neverwanted 1", "density 0 0", "trainer tp 1490 -2487 13.6")
        time.sleep(4)
        for before, model in zip((0,) + MODELS, MODELS):
            g.send("trainer veh %d drive" % model)
            time.sleep(2)
            ped, car = (int(re.search(r"\b%s=(\w+)" % k, g.send("trainer status"))[1], 16) for k in ("ped", "veh"))
            hears = bytes.fromhex(g.send("peek 0x%x 8" % DRIVER).split()[1])
            check(car and hears == ped.to_bytes(4, "little") * 2, "%d after %d: CJ sits in it, its engine and radio know: %s" % (model, before, hears.hex()))
    print("%d failed" % len(check.fails))
    sys.exit(1 if check.fails else 0)
