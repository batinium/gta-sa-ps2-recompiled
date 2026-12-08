#!/usr/bin/env python3
"""The Mod keys scan check (tests/modkeys/modkeys_check.cpp, docs/MODS.md "Mod keys"): builds the plain C++ scanner of
src/game/sa_modkeys_scan (CLEO bytes, Lua text, ini text to keys) with this computer's C++ compiler - no SDL, no game, no
mod files (the inputs are synthetic bytes written in the test) - and runs it.

    python3 tools/modkeys_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "modkeys_check", ["tests/modkeys/modkeys_check.cpp", "src/game/sa_modkeys_scan.cpp"],
                       label="modkeys-check",
                       deps=["src/game/sa_modkeys_scan.h", "src/game/sa_vk.h", "src/util/kv.h", "src/util/str.h"])
