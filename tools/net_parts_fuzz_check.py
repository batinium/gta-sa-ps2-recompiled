#!/usr/bin/env python3
"""Playing together against a player with a changed game, without a game: builds tests/net/parts_fuzz.cpp with the address and undefined behaviour
checks and gives races, fights, "NAME wants to start X" and the host's world on its way to a guest and San Andreas' looks messages made to break them. No disc, no build of the
game, no network. The session below them: tools/net_fuzz_check.py.

    python3 tools/net_parts_fuzz_check.py                  # a minute
    python3 tools/net_parts_fuzz_check.py --seconds 5 --seed 4711

Exits non-zero when something broke, with the seed that does it again.
"""
import argparse
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
from lua_hud_check import lua_library  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--seconds", type=float, default=60)
    parser.add_argument("--seed", type=int, default=1)
    a = parser.parse_args()
    if os.name == "nt":
        print("SKIP: not on Windows (macOS and Linux have the checks this needs)")
        return 77
    exe = headless.build_test("net_parts_fuzz_check", ["tests/net/parts_fuzz.cpp", "src/core/net/match.cpp"], includes=["third_party/lua"], libs=[lua_library()],
                              deps=["src/core/net/match.h", "src/net/gather.h", "src/net/protocol.h", "src/net/seal.h", "games/bully/net_people_rules.h", "games/bully/net_traffic_rules.h", "games/bully/net_world_block.h", "src/game/sa_net_crowd_rules.h", "src/game/sa_net_keep.h", "src/game/sa_net_look_wire.h"],
                              flags=headless.FLAGS + ("-std=c++20", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"))
    out = subprocess.run([exe, str(a.seconds), str(a.seed)], env=dict(os.environ, MATCH_ROOT=headless.ROOT), stderr=subprocess.PIPE, text=True, errors="replace")
    lines = [line for line in out.stderr.splitlines() if not line.startswith("[net] match:")] # (nonsense that ended a call, as it should)
    print("\n".join(lines[-60:]))
    return out.returncode


if __name__ == "__main__":
    sys.exit(main())
