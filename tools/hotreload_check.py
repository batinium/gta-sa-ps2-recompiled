#!/usr/bin/env python3
"""The data-file hot reload table, checked headless (tests/hotreload/hotreload_check.cpp, src/game/sa_hotreload_kinds.h): which
disc files are read again while the game plays, the mods.hot_reload_world setting, a failed reload and the whole-run safety net.
Builds with this computer's C++ compiler; no game, no disc.

    python3 tools/hotreload_check.py

Exits non-zero on a failure. The live half (a hidden run) is tools/hotreload_live.py.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402


def main():
    exe = headless.build_test("hotreload_check", ["tests/hotreload/hotreload_check.cpp", "src/game/sa_hotreload_kinds.cpp"],
                              flags=headless.FLAGS + ("-Wextra",), incremental=False, windows_exe=False)
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
