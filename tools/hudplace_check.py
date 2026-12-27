#!/usr/bin/env python3
"""Minimap position placement check (tools/tests/hudplace_test.cpp), headless.

    python3 tools/hudplace_check.py

src/game/sa_hudplace.h: the radar moved to the top right (or top left) and the top-right block (clock, weapon, health, money,
wanted stars) beside it, inside the picture's safe area, clear of the touch controls (a 2420x1080 phone's layout, with and
without a camera cutout), of each other and of the help box; the PS2 place moves nothing; the renderer's move
(gsHwSetHudPart) puts them where the placement says. Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "hudplace_check", ["tools/tests/hudplace_test.cpp"], deps=["src/game/sa_hudplace.h", "src/core/hud/hud_place.h", "src/ui/rect.h"])
