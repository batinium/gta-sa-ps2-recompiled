#!/usr/bin/env python3
"""Headless F9 readback check. Fake GPU results exercise row pitch, completion, errors and frame order."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "bugshot_readback", ["tests/bugshot_readback/check.cpp"],
                       deps=["src/core/capture/problem_frames.h", "src/rhi/rhi.h", "src/rhi/upscale.h"],
                       label="bugshot-readback")
