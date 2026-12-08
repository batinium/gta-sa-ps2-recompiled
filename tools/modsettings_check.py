#!/usr/bin/env python3
"""Per-mod settings model (src/game/sa_modsettings.cpp), checked headless (tests/modsettings/modsettings_check.cpp): the mod.ini [settings]
block and settings.json declarations, clamping per type, settings.ini text, the in-place read / write of a mod's own ini (line endings,
comments and other keys kept). Builds with this computer's C++ compiler; no game, no disc.

    python3 tools/modsettings_check.py

Exits non-zero on a failure.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402


def main():  # dup-ok: the same three-line runner as every headless check
    exe = headless.build_test("modsettings_check", ["tests/modsettings/modsettings_check.cpp", "src/game/sa_modsettings.cpp", "src/platform/touch/touch_json.cpp"],
                              flags=headless.FLAGS + ("-Wextra",), incremental=False, windows_exe=False)
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
