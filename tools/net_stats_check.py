#!/usr/bin/env python3
"""Free roam's "Stats: same for everyone" without a game (src/game/sa_net_stats_core.h, docs/MULTIPLAYER.md "Free roam"): builds
tests/net/stats_test.cpp and runs it: what the host's message may say, and that health and rewards that are lent come back. Seconds; no disc.

    python3 tools/net_stats_check.py

Exits non-zero on a failure. With two real games: tools/net_freeroam_stats_check.py.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "net_stats_check", ["tests/net/stats_test.cpp"], flags=headless.FLAGS + ("-Wextra",), deps=["src/game/sa_net_stats_core.h", "src/net/protocol.h", "tests/net/test_parts.h"])
