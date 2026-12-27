#!/usr/bin/env python3
"""The second screen's layout (src/ui/second_screen_layout.h), headless: tools/tests/screen2_layout_test.cpp.

    python3 tools/screen2_layout_check.py

The HUD of San Andreas and of both cities of GTA Stories, and a HUD of many parts, on seven screen sizes, with 0-8 buttons, in every
layout, both ways round: everything stays on the screen, nothing overlaps, each group keeps its shape, the buttons are tall enough for a
thumb, and San Andreas' default is where it was before other games had this. Exits non-zero on a failure. The whole feature: tools/screen2_check.py.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "screen2_layout_check", ["tools/tests/screen2_layout_test.cpp"], deps=["src/ui/second_screen_layout.h"])
