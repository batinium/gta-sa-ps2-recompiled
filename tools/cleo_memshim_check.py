#!/usr/bin/env python3
"""CLEO PC-memory shim check (tools/tests/cleo_memshim_test.cpp): builds src/game/sa_cleo_memshim.cpp with this computer's
C++ compiler and runs it on a fake guest RAM (fake pools, player, matrices) - no game, no disc.

    python3 tools/cleo_memshim_check.py

The in-game check is tools/cleo_memshim_live.py (a hidden run with tests/cleo/memshim.txt). Exits non-zero on a failure.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = ["tools/tests/cleo_memshim_test.cpp", "src/game/sa_cleo_memshim.cpp"]
HEADERS = ["src/game/sa_cleo_memshim.h"]


def main():
    exe = headless.build_test("cleo_memshim_check", SOURCES, "cleo_memshim_test", deps=HEADERS, label="cleo-memshim-check")
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
