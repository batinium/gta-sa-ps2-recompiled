#!/usr/bin/env python3
"""Headless check of the production one-frame draw snapshot state."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "bugshot_draw_ids", ["tests/bugshot_draw_ids/check.cpp"],
                       includes=["third_party/PS2Recomp/ps2xRuntime/host_include"],
                       deps=["third_party/PS2Recomp/ps2xRuntime/host_include/runtime/gs/gs_draw_snapshot*.h"],
                       label="bugshot-draw-ids")
