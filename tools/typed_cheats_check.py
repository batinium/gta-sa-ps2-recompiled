#!/usr/bin/env python3
"""The PC's cheat words (tests/typed_cheats/typed_cheats_check.cpp, docs/TRAINER.md "Typed cheat codes"): builds the word list and the matcher
of src/game/sa_typedcheats_core.h with this computer's C++ compiler - no SDL, no game - and types every word.

    python3 tools/typed_cheats_check.py

Exits non-zero on a failure.
"""
import headless

CORE = ["src/game/sa_typedcheats_core.h", "src/util/str.h"]

if __name__ == "__main__":
    headless.run_check(__doc__, "typed_cheats_check", ["tests/typed_cheats/typed_cheats_check.cpp"], label="typed-cheats-check", deps=CORE)
