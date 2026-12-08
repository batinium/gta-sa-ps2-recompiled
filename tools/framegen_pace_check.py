#!/usr/bin/env python3
"""The frame generation pacing's headless check (tests/framegen_pace/check.cpp, src/rhi/framegen_pace.h): where the generated
and the real picture of each real frame are shown, the real / shown rate counters, the frame limit's wait. No GPU, no game.

    python3 tools/framegen_pace_check.py

Exits non-zero on a failed check."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "framegen_pace", ["tests/framegen_pace/check.cpp"], deps=["src/rhi/framegen_pace.h"], label="framegen-pace")
