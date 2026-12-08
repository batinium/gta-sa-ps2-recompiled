#!/usr/bin/env python3
"""The tool keys check (tests/toolkeys/toolkeys_check.cpp, docs/UX_MENUS.md section 3, docs/MODS.md "Mod keys"): builds the plain
C++ decisions of src/game/sa_toolkeys_core.h (mode x chord x key matrix, what a mod script must not see), the F5 menu's pad filter
(src/game/sa_padlock.h, ui.menu_locks_input) and the numpad menu aliases (src/ui/key_repeat.h) with this computer's C++ compiler -
no SDL, no game - and runs it.

    python3 tools/toolkeys_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "toolkeys_check", ["tests/toolkeys/toolkeys_check.cpp"], label="toolkeys-check",
                       deps=["src/game/sa_toolkeys_core.h", "src/game/sa_padlock.h", "src/ui/key_repeat.h", "src/platform/platform.h"])
