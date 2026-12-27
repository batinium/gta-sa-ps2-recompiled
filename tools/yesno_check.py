#!/usr/bin/env python3
"""Which button a San Andreas help text names for yes and for no (tests/yesno/yesno_check.cpp, src/game/sa_yesno_text.h): the
game's questions and texts that only look like one. No game, no SDL.

    python3 tools/yesno_check.py [TEXTS.txt]     (one text per line: lists the questions found; only read)
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402


def main():
    exe = headless.build_test("yesno_check", ["tests/yesno/yesno_check.cpp"], label="yesno-check", deps=["src/game/sa_yesno_text.h"])
    return subprocess.call([exe] + sys.argv[1:])


if __name__ == "__main__":
    sys.exit(main())
