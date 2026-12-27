#!/usr/bin/env python3
"""The frame rate strip's rules (tests/stats_bar/stats_bar_check.cpp): builds src/ui/stats_bar_core (what it says, the colours, the room
of its numbers, its size and its place) with this computer's C++ compiler - no Dear ImGui, no game, no phone - and runs it.

    python3 tools/stats_bar_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = ["tests/stats_bar/stats_bar_check.cpp", "src/ui/stats_bar_core.cpp", "src/ui/gametext.cpp"]

if __name__ == "__main__":
    headless.run_check(__doc__, "stats_bar_check", SOURCES, deps=["src/ui/stats_bar_core.h", "src/ui/rect.h"], label="stats-bar-check")
