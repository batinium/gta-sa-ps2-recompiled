#!/usr/bin/env python3
"""[sa] Check the checkpoint identity and caller guards for parallel marker handover. No game or disc required."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "sa_marker_handover", ["tests/sa_marker_handover/check.cpp"],
                       deps=["src/game/sa_pardraw_marker.h", "src/game/sa_addr.h"], label="sa-marker-handover")
