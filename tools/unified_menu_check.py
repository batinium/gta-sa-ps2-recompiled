#!/usr/bin/env python3
"""The unified menu's navigation check (tests/unified_menu/unified_check.cpp): builds the plain C++ half of
src/ui/unified_nav (tabs, entry registry, which key opens which tab, rail focus) with this computer's C++ compiler - no
SDL, no Dear ImGui, no game, no phone - and runs it.

    python3 tools/unified_menu_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = [
    "tests/unified_menu/unified_check.cpp",
    "src/ui/unified_nav.cpp",
]


def main():
    headless.run_check(__doc__, "unified_check", SOURCES, label="unified-menu-check", deps=["src/ui/unified_nav.h"])


if __name__ == "__main__":
    main()
