#!/usr/bin/env python3
"""CARLOGIC S1 check (tools/tests/carlogic_test.cpp): builds src/game/sa_carlogic.cpp with this computer's C++ compiler - no game
running - and runs it.

    python3 tools/carlogic_check.py                       synthetic COL3 -> COLL checks only
    python3 tools/carlogic_check.py --iso DISC.iso --mods MODFOLDER [--mods ...] [--csv out.csv] [--only infernus]
        builds the logic stand-in of every PC vehicle DFF below the mod folders against the disc's own DFF (read from the
        disc image's MODELS/GTA3.IMG) and checks it; your files, read only. Defaults: the disc is build/iso/*.iso when
        --iso is not given and --mods is.

Exits non-zero on a failure.
"""
import glob
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

ROOT = headless.ROOT
SOURCES = ["tools/tests/carlogic_test.cpp", "src/game/sa_carlogic.cpp", "src/game/sa_rwpc.cpp", "src/disc/iso_image.cpp"]
HEADERS = ["src/game/sa_carlogic.h", "src/game/sa_rwpc.h", "src/disc/iso_image.h"]


def main():
    args = sys.argv[1:]
    if "--mods" in args and "--iso" not in args:
        # (a linked worktree inside the checkout has no build/iso of its own: use the checkout's)
        isos = glob.glob(os.path.join(ROOT, "build", "iso", "*.iso")) or glob.glob(os.path.join(ROOT, "..", "..", "..", "build", "iso", "*.iso"))
        if not isos:
            sys.exit("carlogic_check: no --iso given and no build/iso/*.iso")
        args = ["--iso", isos[0]] + args
    exe = headless.build_test("carlogic_check", SOURCES, "carlogic_test", deps=HEADERS, label="carlogic-check")
    sys.exit(subprocess.call([exe, *args]))


if __name__ == "__main__":
    main()
