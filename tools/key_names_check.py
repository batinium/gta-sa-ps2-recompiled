#!/usr/bin/env python3
"""Key names that follow the keyboard layout (tests/key_names/key_names_check.cpp, src/platform/key_name.h, docs/CONTROLS.md "Key
names follow your keyboard layout"): builds the plain C++ name functions with this computer's C++ compiler - no SDL, no game - and
checks them against small written layout tables (US, French AZERTY, German QWERTZ, Turkish Q, Japanese JIS, Cyrillic): the names the
player reads, the game font's plain-letter names, and which key types Y and N for the question cards.

    python3 tools/key_names_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "key_names_check", ["tests/key_names/key_names_check.cpp"], label="key-names-check",
                       deps=["src/platform/key_name.h", "src/platform/key_codes.h"])
