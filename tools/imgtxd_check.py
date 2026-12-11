#!/usr/bin/env python3
"""Texture dictionaries read inside a mod's .img (src/game/sa_imgtxd.h) and the mod installers' size rules
(src/game/sa_mod_limits.h): builds and runs tests/imgtxd, and compares the numbers with tools/mods.py's.

    python3 tools/imgtxd_check.py
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import mods  # noqa: E402


def main():
    text = open(os.path.join(headless.ROOT, "src", "game", "sa_mod_limits.h"), encoding="utf-8").read()
    bad = 0
    for name, mine in (("kMaxFileBytes", mods.MAX_FILE), ("kMaxTotalBytes", mods.MAX_TOTAL), ("kMaxImgArchived", mods.MAX_IMG_ARCHIVED),
                       ("kMaxImgFolder", mods.MAX_IMG_FOLDER), ("kDiskReserve", mods.DISK_RESERVE)):
        theirs = int(re.search(r"%s = (?:SA_MODEXT_RUNS \? )?(\d+)ull << 20" % name, text).group(1)) << 20
        bad += theirs != mine
        print("%s %s is the same in tools/mods.py" % ("ok  " if theirs == mine else "FAIL", name))
    out = os.path.join(headless.ROOT, "build", "imgtxd_check")
    exe = headless.build_test("imgtxd_check", ["tests/imgtxd/imgtxd_check.cpp", "src/game/sa_mod_install.cpp"], out_dir=out,
                              deps=["src/game/sa_imgtxd.h", "src/game/sa_mod_limits.h", "src/game/sa_mod_install.h", "src/game/sa_mod_external.h"],
                              flags=headless.FLAGS + ("-Wextra",), label="imgtxd-check")
    sys.exit(subprocess.call([exe, os.path.join(out, "tmp")]) or bool(bad))


if __name__ == "__main__":
    main()
