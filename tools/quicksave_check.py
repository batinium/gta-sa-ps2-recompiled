#!/usr/bin/env python3
"""The quick saves' files, checked headless (tests/quicksave/quicksave_check.cpp, src/util/quicksave_file.h, docs/SAVES.md "Quick
saves and autosaves"): three of each kind stay, the game's bytes are unchanged, damaged and foreign saves are refused, half a file
of an ended game goes, a disk that cannot be written is said. Builds with this computer's C++ compiler; no game, no disc.

    python3 tools/quicksave_check.py

Exits non-zero on a failure. The live half (hidden runs of the game) is tools/quicksave_live.py.
"""
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="quicksave-check-") as work:
        headless.run_check(__doc__, "quicksave_check", ["tests/quicksave/quicksave_check.cpp"], args=[work], includes=("tests", "src"), deps=["src/util/quicksave_file.h", "src/game/sa_quicksave_car.h"])
