#!/usr/bin/env python3
"""The overlay menus' text size check (tests/ui_theme/ui_theme_check.cpp): builds the plain C++ size rule of the
menus (src/ui/theme_size: 100 % from the screen's physical size, ui.scale, rounding) with this computer's C++ compiler -
no SDL, no Dear ImGui, no game, no phone - and runs it on a phone's, a foldable's, an iPad's and computers' screens.

    python3 tools/ui_theme_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = [
    "tests/ui_theme/ui_theme_check.cpp",
    "src/ui/theme_size.cpp",
]


def main():
    headless.run_check(__doc__, "ui_theme_check", SOURCES, deps=["src/ui/theme_size.h", "src/ui/theme_colors.h"], label="ui-theme-check")


if __name__ == "__main__":
    main()
