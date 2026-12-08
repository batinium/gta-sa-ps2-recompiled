#!/usr/bin/env python3
"""The controller assignment check (tests/pad_assign/pad_assign_check.cpp, docs/CONTROLS.md "Which controller is which
player"): builds the plain C++ core of src/platform/pad_assign (stable ids, the saved choices, who plays player 1 / 2)
with this computer's C++ compiler - no SDL, no game, no phone - and runs it on made-up device lists, among them a phone
that reports a virtual controller before the real pad.

    python3 tools/pad_assign_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402


def main():
    headless.run_check(__doc__, "pad_assign_check", ["tests/pad_assign/pad_assign_check.cpp", "src/platform/pad_assign.cpp"],
                       label="pad-assign-check", deps=["src/platform/pad_assign.h", "src/util/str.h"])


if __name__ == "__main__":
    main()
