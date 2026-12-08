#!/usr/bin/env python3
"""The performance profiles' desktop check (tests/profile/profile_check.cpp): builds the profile pick
(src/game/sa_profile_pick.cpp: which profile a phone or tablet gets from its GPU and memory, and the profiles' values)
with this computer's C++ compiler - no SDL, no game, no phone - and runs it.

    python3 tools/profile_check.py

Exits non-zero on a failure.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = ["tests/profile/profile_check.cpp", "src/game/sa_profile_pick.cpp"]


def main():
    exe = headless.build_test("profile_check", SOURCES, incremental=False)
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
