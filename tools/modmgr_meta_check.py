#!/usr/bin/env python3
"""The Mod Bay's text helpers, checked headless (tests/modmgr_meta/modmgr_meta_check.cpp, src/game/sa_modmgr_meta.h): readme
encodings, readme choice, first useful paragraph, the generated summary, that describing the same fake mod twice (files
created in a different order) gives byte-identical metadata, and that the player's edits in mod.ini are never overwritten.
Builds with this computer's C++ compiler; no game, no disc, a scratch folder only.

    python3 tools/modmgr_meta_check.py

Exits non-zero on a failure.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402



def main():
    exe = headless.build_test("modmgr_meta_check", ["tests/modmgr_meta/modmgr_meta_check.cpp"], flags=headless.FLAGS + ("-Wextra",),
                              incremental=False, windows_exe=False)
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
