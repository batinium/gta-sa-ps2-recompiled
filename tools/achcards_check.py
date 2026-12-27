#!/usr/bin/env python3
"""The achievement pop-ups' check (tests/achcards/achcards_check.cpp): builds the plain C++ half of src/ui/achievement_card_core
(queue, text cut, size, place clear of the HUD / touch controls / toasts) with this computer's C++ compiler - no SDL, no
Dear ImGui, no game, no RetroAchievements code - and runs it.

    python3 tools/achcards_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "achcards_check", ["tests/achcards/achcards_check.cpp", "src/ui/achievement_card_core.cpp"],
                       deps=["src/ui/achievement_card_core.h", "src/ui/rect.h", "src/game/sa_hudplace.h", "src/core/hud/hud_place.h"], label="achcards-check")
