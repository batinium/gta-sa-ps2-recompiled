#!/usr/bin/env python3
"""The overlay menus' touch check (tests/menu_touch/menu_touch_check.cpp): builds the plain C++ half of
src/ui/menu_touch (taps, drags, flings, what a tap on each part of a row does) with this computer's C++ compiler - no
SDL, no Dear ImGui, no game, no phone - and runs it.

    python3 tools/menu_touch_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = [
    "tests/menu_touch/menu_touch_check.cpp",
    "src/ui/menu_touch.cpp",
    "src/ui/list_scroll.cpp",
]


def main():
    headless.run_check(__doc__, "menu_touch_check", SOURCES, deps=["src/ui/menu_touch.h", "src/ui/list_scroll.h"], label="menu-touch-check")


if __name__ == "__main__":
    main()
