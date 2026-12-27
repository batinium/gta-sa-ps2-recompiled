#!/usr/bin/env python3
"""The pad navigation check (tests/pad_nav/pad_nav_check.cpp, docs/UX_MENUS.md section 3 "Pad navigation", docs/CONTROLS.md "Opening the
menus with a pad"): builds the plain C++ act map of src/ui/pad_nav_core.h (stick / D-pad, shoulders = tabs, triggers = pages, repeat and
dead zone), the F5 menu's pad filter (src/core/input/pad_lock.h) and the pad's menu chord (src/core/input/pad_chord_core.h: Select then Start,
tap passes Select, Start alone is the game's) the Modern gamepad layout (src/game/sa_padlayout_core.h), sprinting by a click of the left stick
(src/core/input/stick_sprint.h) and by holding (src/game/sa_sprint_core.h), fast forward in scenes (src/game/sa_sceneskip_core.h) with this computer's C++ compiler - no SDL, no game - and runs it.

    python3 tools/pad_nav_check.py

Exits non-zero on a failure.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import headless  # noqa: E402

CORE = ["src/ui/pad_nav_core.h", "src/core/input/pad_lock.h", "src/core/input/pad_chord_core.h", "src/game/sa_padlayout_core.h", "src/core/input/stick_sprint.h", "src/core/input/hold_toggle.h", "src/game/sa_sceneskip_core.h", "src/game/sa_sprint_core.h", "src/game/sa_stickwalk_core.h", "src/platform/platform.h"]


def main():
    missing = [f for f in CORE if not os.path.exists(os.path.join(HERE, "..", f))]
    if missing:
        sys.exit("pad_nav_check: missing " + ", ".join(missing))
    headless.run_check(__doc__, "pad_nav_check", ["tests/pad_nav/pad_nav_check.cpp"], label="pad-nav-check", deps=CORE)


if __name__ == "__main__":
    main()
