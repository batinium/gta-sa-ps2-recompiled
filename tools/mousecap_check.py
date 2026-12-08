#!/usr/bin/env python3
"""MOUSESTUCK check (tools/tests/mousecap_test.cpp): the mouse capture state machine (src/game/sa_mousecap.h), headless.

    python3 tools/mousecap_check.py

After a menu, an overlay or a lost focus the capture comes back by itself with controls.mouse_recapture on (the wheel works
again without a shot) and stays let go with it off (the old behaviour); Esc without a menu, a held button, hidden runs and
mouse look off never capture. Hidden runs never capture the mouse, so the game side of the wheel is
tools/weaponwheel_check.py. Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_cpp_test("mousecap_check", ["tools/tests/mousecap_test.cpp"])
