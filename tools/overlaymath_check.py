#!/usr/bin/env python3
"""F3 Target page pick + overlay sync math check (tools/tests/overlaymath_test.cpp), headless.

    python3 tools/overlaymath_check.py

src/game/sa_targetpick.h: a box that holds the camera or lies between the camera and CJ is not inspected (the user's F9:
a traffic light beside the camera, its box over the road, showed whatever the crosshair pointed at), peds and vehicles
before objects, the lock-on target first, the nearest ped / car on the picture when the ray meets nothing.
src/game/sa_overlaymath.h: the ray / box test, the two recorded game frames around the picture's game time and their
blend (sa_overlaysync.h: boxes and labels drawn where the picture has the car). Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "overlaymath_check", ["tools/tests/overlaymath_test.cpp"])
