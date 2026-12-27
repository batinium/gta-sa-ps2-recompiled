#!/usr/bin/env python3
"""Races and fights between players without a game (src/core/net/match.h): builds tests/net/match_test.cpp with the shared rules
(src/core/net/rules) and Lua, and plays whole matches in made-up games: asked, the start, the order, the table, another round, somebody
leaves, nonsense from the line. Seconds; no disc, no build of the game.

    python3 tools/net_match_check.py

Exits non-zero on a failure. The same rules in San Andreas' races: tools/race_mod_check.py.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
from lua_hud_check import lua_library  # noqa: E402

if __name__ == "__main__":
    os.environ["MATCH_ROOT"] = headless.ROOT
    headless.run_check(__doc__, "net_match_check", ["tests/net/match_test.cpp", "src/core/net/match.cpp"], includes=["third_party/lua"], libs=[lua_library()],
                       deps=["src/core/net/match.h", "src/net/protocol.h", "src/net/seal.h"], flags=headless.FLAGS + ("-Wextra",))
