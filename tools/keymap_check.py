#!/usr/bin/env python3
"""The keyboard map's rules (tests/keymap/keymap_check.cpp, src/game/sa_keymap_core.*, docs/CONTROLS.md "Keyboard map"): builds the
plain C++ owner resolution and key layout with this computer's C++ compiler - no SDL, no game, no settings (the inputs are written in
the test) - and runs it: who owns each key under the Tool keys modes Off / Chord / Plain, mod clashes, the picture's cells and the
step from key to key.

    python3 tools/keymap_check.py

The live half (the registries, the page) is `keymap` over the control channel, checked in a hidden run by
`python3 tools/ui_audit.py --only keymap`.
Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "keymap_check", ["tests/keymap/keymap_check.cpp", "src/game/sa_keymap_core.cpp"],
                       label="keymap-check", deps=["src/game/sa_keymap_core.h", "src/platform/platform.h"])
