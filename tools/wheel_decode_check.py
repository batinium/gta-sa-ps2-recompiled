#!/usr/bin/env python3
"""Mouse wheel decode, desktop headless (tests/wheel_decode/check.cpp): Shift + a notched wheel that macOS delivers as a
horizontal scroll, touchpad fractional deltas added up into notches, the old decode with SA_WHEEL_SHIFT_X=0 /
SA_WHEEL_ACCUM=0. Builds with this computer's C++ compiler (src/platform/wheel_decode.h only: no SDL, no game).

    python3 tools/wheel_decode_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "wheel_decode_check", ["tests/wheel_decode/check.cpp"], deps=["src/platform/wheel_decode.h"])
