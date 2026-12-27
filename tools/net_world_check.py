#!/usr/bin/env python3
"""Bully: the host's world lent to a guest, without the game (tests/net/world_test.cpp over games/bully/net_world_block.h): read out of a save
block, sent in pieces, checked against a host who means harm, put into another block, and the guest's own story kept on disk. Seconds.

    python3 tools/net_world_check.py [FOLDER]     FOLDER: one with BullyFile1..6 (read only), to try real saves too

Exits non-zero on a failure."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    import argparse
    import subprocess
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder", nargs="?", help="one with BullyFile1..6")
    a = ap.parse_args()
    exe = headless.build_test("net_world_check", ["tests/net/world_test.cpp"], deps=["games/bully/net_world_block.h", "games/bully/net_passed.h", "games/bully/mission_opens.h", "games/bully/se_save.h", "src/util/*.h"],
                              flags=headless.FLAGS + ("-std=c++20", "-Wextra") + (() if os.name == "nt" else ("-fsanitize=address,undefined", "-fno-sanitize-recover=undefined")))
    trust = headless.build_test("net_trust_check", ["tests/net/trust_test.cpp"], deps=["games/bully/net_trust.h"], flags=headless.FLAGS + ("-std=c++20", "-Wextra"))
    failed = subprocess.call([exe] + ([os.path.abspath(a.folder)] if a.folder else []))
    sys.exit(subprocess.call([trust]) or failed)
