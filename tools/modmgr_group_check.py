#!/usr/bin/env python3
"""Pack groups of the mod lists (sa_modmgr_group), checked headless (tests/modmgr_group/modmgr_group_check.cpp,
src/game/sa_modmgr_group.cpp): mods with one `pack=` become one group row; on / off counts, the group's category, conflicts
split inside / outside the pack, the list with a filter ("N of M match"), open / closed and the group switch. Builds with this
computer's C++ compiler; no game, no disc, no files.

    python3 tools/modmgr_group_check.py

Exits non-zero on a failure.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402


def main():  # dup-ok: the same three-line runner as every headless check
    exe = headless.build_test("modmgr_group_check", ["tests/modmgr_group/modmgr_group_check.cpp", "src/game/sa_modmgr_group.cpp"],
                              flags=headless.FLAGS + ("-Wextra",), includes=["third_party/PS2Recomp/ps2xRuntime/include"],
                              incremental=False, windows_exe=False)
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
