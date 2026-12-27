#!/usr/bin/env python3
"""A held gamepad button keeps its job until it is let go (src/core/input/held_jobs.h, used by GTA Stories' "GTA IV style" layout): builds
tests/held_jobs/held_jobs_check.cpp with this computer's compiler and runs it. No game.

    python3 tools/held_jobs_check.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "held_jobs_check", ["tests/held_jobs/held_jobs_check.cpp"], label="held-jobs-check", deps=["src/core/input/held_jobs.h"])
