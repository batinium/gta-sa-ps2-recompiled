#!/usr/bin/env python3
"""Multiplayer without the game (docs/MULTIPLAYER.md): builds tests/net/net_test.cpp and src/net/ with this computer's C++
compiler and runs it: the packets (round trip, cut off, damaged, random), addresses, the interpolation, and whole sessions over
127.0.0.1 (four and eight players, a full game, the host's upload, a flood, a timeout, a bad line), "Check connection" and what the firewall's rules mean. Then tests/net/net_between_test.cpp with the thread sanitizer: src/core/net's
thread between the pictures beside the game's own threads. Half a minute; no disc, no build of the game.

    python3 tools/net_check.py

Exits non-zero on a failure. With two or three real games: tools/net_live_check.py.
"""
import argparse
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = ["tests/net/net_test.cpp", "src/net/session.cpp", "src/net/finder.cpp", "src/net/udp.cpp", "src/net/reach.cpp", "src/net/firewall.cpp"]

# the address / undefined behaviour checks: on macOS and Linux every clang and gcc has them
SANITIZE = () if os.name == "nt" else ("-fsanitize=address,undefined", "-fno-sanitize-recover=undefined")
BUILD = dict(deps=["src/net/*.h", "src/game/sa_net_look_wire.h", "src/util/bytes.h", "src/util/clock.h", "src/util/crc32.h", "src/util/env.h", "src/util/sha256.h"], flags=headless.FLAGS + ("-Wextra",) + SANITIZE,
             libs=("-lws2_32", "-liphlpapi", "-lole32", "-loleaut32", "-lshell32", "-lwinmm") if os.name == "nt" else ())

BETWEEN = ["tests/net/net_between_test.cpp", "src/core/net/play.cpp", "src/net/meet.cpp"] + SOURCES[1:]
BETWEEN_BUILD = dict(BUILD, deps=BUILD["deps"] + ["src/core/net/*.h"], includes=("third_party/PS2Recomp/ps2xRuntime/include",),
                     flags=headless.FLAGS + ("-Wextra",) + (() if os.name == "nt" else ("-g", "-fsanitize=thread")))

if __name__ == "__main__":
    argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    failed = [tag for tag, sources, build in (("net_check", SOURCES, BUILD), ("net_between_check", BETWEEN, BETWEEN_BUILD))
              if subprocess.call([headless.build_test(tag, sources, **build)])]
    sys.exit("failed: " + ", ".join(failed) if failed else 0)
