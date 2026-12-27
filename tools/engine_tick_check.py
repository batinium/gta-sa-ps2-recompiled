#!/usr/bin/env python3
"""The headless check of the engine sounds' 30-a-second step (tests/engine_tick/check.cpp, src/game/sa_timing_engine_core.h):
the rate at every frame rate and the wait after a gear change; and the script constants (src/game/sa_timing_scripts_core.h)
and the rhythm games (src/game/sa_timing_rhythm_core.h); the whole steps of a dumper's bed (src/game/sa_timing_beds_core.h); a fire truck's hose (src/game/sa_timing_hose_core.h); the HUD's blink clock and camera frame guard. No game.

    python3 tools/engine_tick_check.py

Exits non-zero on a failed check."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "engine_tick", ["tests/engine_tick/check.cpp"], deps=["src/game/sa_timing_hud_core.h", "src/game/sa_timing_engine_core.h", "src/game/sa_timing_beds_core.h", "src/game/sa_timing_hose_core.h", "src/game/sa_timing_scripts_core.h", "src/game/sa_timing_rhythm_core.h", "src/game/sa_gang_core.h", "src/game/sa_hudscript.h"], label="engine tick")
