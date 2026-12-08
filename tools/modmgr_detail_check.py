#!/usr/bin/env python3
"""What a mod changes (sa_modmgr_detail), checked headless (tests/modmgr_detail/modmgr_detail_check.cpp, src/game/sa_modmgr_detail.cpp):
canned loader reports (a car mod with a conflict, a map + data mod, Lua / CLEO scripts, a weapon mod that is off, unmatched files)
must sort into the right kinds with the game asset each thing replaces, the mods that share it and the summary line. Builds with
this computer's C++ compiler; no game, no disc, no files.

    python3 tools/modmgr_detail_check.py

Exits non-zero on a failure.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402



def main():  # dup-ok: the same three-line runner as every headless check
    exe = headless.build_test("modmgr_detail_check", ["tests/modmgr_detail/modmgr_detail_check.cpp", "src/game/sa_modmgr_detail.cpp"],
                              flags=headless.FLAGS + ("-Wextra",), includes=["third_party/PS2Recomp/ps2xRuntime/include"],
                              incremental=False, windows_exe=False)
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
