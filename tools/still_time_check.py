#!/usr/bin/env python3
"""The freeze watch's count (src/debug/still_time.h, tests/still_time/still_time_check.cpp), without a game: time in the background, behind a
pause or asleep is no freeze; standing still in front of the player is.

    python3 tools/still_time_check.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_cpp_test("still_time_check", ["tests/still_time/still_time_check.cpp"])
