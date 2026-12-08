#!/usr/bin/env python3
"""The "30 fps when the phone is hot" headless check (tests/cooling/check.cpp, src/game/sa_cooling_core.h): the hot
threshold, the cool minute, the player's own choice, every kind of frame rate. No phone, no game.

    python3 tools/cooling_check.py

Exits non-zero on a failed check."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "cooling", ["tests/cooling/check.cpp"], deps=["src/game/sa_cooling_core.h"], label="cooling")
