#!/usr/bin/env python3
"""The headless check of the bound on held-back checkpoints (tests/hold_bound/check.cpp, runtime/ps2_hold_bound.h): a game call that waits for an
interrupt inside a hook is cut, many short calls and a loaded computer never lead to a cut. Made-up clock, no game.

    python3 tools/hold_bound_check.py

Exits non-zero on a failed check."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

RUNTIME = "third_party/PS2Recomp/ps2xRuntime/host_include"

if __name__ == "__main__":
    headless.run_check(__doc__, "hold_bound", ["tests/hold_bound/check.cpp"], deps=[RUNTIME + "/runtime/ps2_hold_bound.h"], includes=[RUNTIME], label="hold bound")
