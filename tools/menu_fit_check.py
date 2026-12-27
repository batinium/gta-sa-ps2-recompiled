#!/usr/bin/env python3
"""The menu layout check (tests/menu_fit/menu_fit_check.cpp, docs/UX_MENUS.md): builds the plain C++ half of
src/ui/menu_fit (row heights, padding, help lines, the fitted width, the bottom sheet's place on a phone) with this
computer's C++ compiler - no SDL, no Dear ImGui, no game, no phone - and runs it.

    python3 tools/menu_fit_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = [
    "tests/menu_fit/menu_fit_check.cpp",
    "src/ui/menu_fit.cpp",
    "src/ui/theme_size.cpp",
]


def main():
    headless.run_check(__doc__, "menu_fit_check", SOURCES, label="menu-fit-check", deps=["src/ui/menu_fit.h", "src/ui/theme_size.h"])


if __name__ == "__main__":
    main()
