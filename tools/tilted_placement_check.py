#!/usr/bin/env python3
"""Hidden game: a map mod whose rotation is a rounding error above 1 (w = -1.000007) does not stop the game, and is no object with an absurd matrix.

    python3 tools/tilted_placement_check.py --exe build/sa --iso DISC --data DIR [--port N] [--case fixed|guard|old]

The mod is one line, made here: a beer bottle (model 1544) on the beach. acosf of such a number is the PS2's largest number, and the host's
sine of that was NaN. The bottle was then filed in every sector of the map while loading (it takes all "ptr nodes (double)" that a small mod
gets), and its matrix, when it became an object, made CPhysical::Add fill the pool of entry info nodes for ever.
fixed (the default): the bottle stands there and the guard had nothing to do. guard: with the old sine (PS2X_BIG_ANGLES=0) the guard alone keeps
the game going. old: with both off the game has to stop, which shows that the check still finds the fault. Exits 1 on a failure."""
import argparse
import math
import os
import re
import struct
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

MODEL, AT = 1544, (2815.443848, -2152.713867, 13.041154)
ENV = {"fixed": {}, "guard": {"PS2X_BIG_ANGLES": "0"}, "old": {"PS2X_BIG_ANGLES": "0", "SA_PHYS_BOUNDS": "0"}}
OBJECT = 0x19C


def make_tilted_mod(root):
    folder = os.path.join(root, "tilted", "modloader", "Tilted")
    os.makedirs(folder)
    with open(os.path.join(folder, "tilted.ipl"), "w", encoding="ascii") as f:
        f.write("inst\n%d, CJ_BEER_B_1, 0, %f, %f, %f, 0.0, 0.0, 0.0, -1.000007, -1\nend\n" % ((MODEL,) + AT))
    return os.path.join(root, "tilted")


def frames(reply):
    return int(re.search(r"frames=(\d+)", reply).group(1))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47905, save="outside")
    ap.add_argument("--case", choices=sorted(ENV), default="fixed")
    a = ap.parse_args()
    with open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "game", "sa_addr.h"), encoding="utf-8") as f:
        gp = int(re.search(r"kGp = (0x[0-9A-Fa-f]+)", f.read()).group(1), 16)
    with tempfile.TemporaryDirectory() as root:
        game = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, keep=a.keep, save=a.save, prefix="tilted_", start=False, env=ENV[a.case], mods=[make_tilted_mod(root)])

        def words(at, n):
            return struct.unpack("<%dI" % n, bytes.fromhex(game.send("peek 0x%x %d" % (at, 4 * n)).split()[1]))
        bottles, stopped, guard = [], False, ""
        try:
            game.start()
            game.boot()
            game.send("trainer god 1")
            try:
                game.send("trainer tp %f %f %f" % (AT[0], AT[1] + 4.0, AT[2] + 1.0), timeout=25.0)
                first = frames(game.send("physguard", timeout=10.0))
                time.sleep(4)
                guard = game.send("physguard", timeout=10.0)
                stopped = frames(guard) <= first
                objects, flags, count = words(words(gp + 0x834, 1)[0], 3)
                used = bytes.fromhex(game.send("peek 0x%x %d" % (flags, count)).split()[1])
                for i in range(count):
                    e = objects + i * OBJECT
                    if used[i] & 0x80 or words(e + 0x20, 1)[0] >> 16 != MODEL:
                        continue
                    matrix = struct.unpack("<16f", struct.pack("<16I", *words(words(e + 0x14, 1)[0], 16)))
                    if math.hypot(matrix[12] - AT[0], matrix[13] - AT[1]) < 3.0:
                        bottles.append(all(math.isfinite(v) and abs(v) < 1.001 for v in matrix[0:3] + matrix[4:7] + matrix[8:11]))
            except (OSError, RuntimeError, ValueError) as error:
                stopped, guard = True, "no answer: %s" % error
            with open(game.log_path, encoding="utf-8", errors="replace") as f:
                log = f.read()
        finally:
            game.close()
    full = bool(re.search(r"nodes(?: \(double\))? pool full", log))
    said = len(re.findall(r"\((?:bounds|add)\): \S+ \S+ of model %d" % MODEL, log))
    print("%s: %s | bottles near the place %s | pool full %s | guard spoke of the bottle %d times" % (a.case, guard, bottles, full, said))
    if a.case == "old":
        ok = full
    else:
        ok = not stopped and not full and bottles and all(bottles) and (said > 0) == (a.case == "guard")
    print("ok" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
