#!/usr/bin/env python3
"""Free roam's "Create your CJ" without a game (src/game/sa_net_create_core.h, docs/MULTIPLAYER.md "Free roam"): builds tests/net/create_test.cpp and
runs it: the next piece of a part, what comes off to see a tattoo or a haircut, the steps of fat and muscle. Seconds; no disc.

    python3 tools/net_create_check.py

Exits non-zero on a failure. With real games: tools/net_createcj_check.py.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "net_create_check", ["tests/net/create_test.cpp"], deps=["src/game/sa_net_create_core.h", "tests/net/test_parts.h"], flags=headless.FLAGS + ("-Wextra",))
