#!/usr/bin/env python3
"""A mod's font sheet with blank glyph cells (src/game/sa_fontfill.h): builds and runs tests/fontfill.

    python3 tools/fontfill_check.py
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402


def main():
    exe = headless.build_test("fontfill_check", ["tests/fontfill/fontfill_check.cpp"], out_dir=os.path.join(headless.ROOT, "build", "fontfill_check"),
                              deps=["src/game/sa_fontfill.h", "src/game/sa_fontwidth.h"], flags=headless.FLAGS + ("-Wextra",), label="fontfill-check")
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
