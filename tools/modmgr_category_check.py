#!/usr/bin/env python3
"""The mod categories, checked headless (tests/modmgr_category/modmgr_category_check.cpp, src/game/sa_modmgr_meta.h): fake mod
folders are classified (vehicles, weapons, skins, maps, audio, scripts, interface, other), a mod with several kinds of files
has the biggest share as its primary category, `category=` in mod.ini overrides it, and the file order never matters.
Builds with this computer's C++ compiler; no game, no disc, a scratch folder only.

    python3 tools/modmgr_category_check.py

Exits non-zero on a failure.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

ROOT = headless.ROOT


def main():
    out = os.path.join(ROOT, "build", "modmgr_category_check")
    exe = headless.build_test("modmgr_category_check", ["tests/modmgr_category/modmgr_category_check.cpp"],
                              flags=headless.FLAGS + ("-Wextra",), incremental=False, windows_exe=False)
    sys.exit(subprocess.call([exe, out]))


if __name__ == "__main__":
    main()
