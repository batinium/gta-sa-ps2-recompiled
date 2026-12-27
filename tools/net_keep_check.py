#!/usr/bin/env python3
"""San Andreas' multiplayer after three minutes in the pause menu, without the game (tests/net/sa_keep_test.cpp over src/game/sa_net_keep.h and
real sessions on 127.0.0.1): three players, a line that loses datagrams, first a guest's pause, then the host's. About a minute.

    python3 tools/net_keep_check.py

Exits non-zero on a failure."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import net_check  # noqa: E402

if __name__ == "__main__":
    build = dict(net_check.BUILD, deps=net_check.BUILD["deps"] + ["src/game/sa_net_keep.h"])
    headless.run_check(__doc__, "net_keep_check", ["tests/net/sa_keep_test.cpp"] + net_check.SOURCES[1:], **build)
