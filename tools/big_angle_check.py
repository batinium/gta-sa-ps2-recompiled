#!/usr/bin/env python3
"""The headless check of the PS2's huge angles (tests/big_angle/check.cpp, runtime/ps2_big_angle.h): the sine and cosine of numbers the host
reads as NaN are the bounded ones the PS2 computes. No game.

    python3 tools/big_angle_check.py

Exits non-zero on a failed check."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

RUNTIME = "third_party/PS2Recomp/ps2xRuntime/host_include"

if __name__ == "__main__":
    headless.run_check(__doc__, "big_angle", ["tests/big_angle/check.cpp"], deps=[RUNTIME + "/runtime/ps2_big_angle.h"], includes=[RUNTIME],
                       flags=("-std=c++20", "-O1", "-Wall"), label="big angles")
