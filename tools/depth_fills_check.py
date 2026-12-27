#!/usr/bin/env python3
"""Clears of the depth buffer the renderer leaves out because they repeat the one before (third_party/.../gs/gs_depth_fills.h) must leave
the same depth, without a game or a disc (tests/depth_fills).

    python3 tools/depth_fills_check.py

In a running game: PS2X_HW_FILL_ONCE=verify, lines "[gs-hw] depth clear verify".
"""
import sys

from unit_check import run_unit_check

if __name__ == "__main__":
    sys.exit(run_unit_check("depth_fills"))
