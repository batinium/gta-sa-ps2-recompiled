#!/usr/bin/env python3
"""The example mod multiplayer-race without a game: its Lua files and the real API prelude run in up to eight made-up games that send
each other messages, drive along the checkpoints, die, leave and cheat (tests/race_mod/race_check.lua). Before that its texts: every one
(T"...", K"...") is in all words_*.lua, with the same %s and %d in the same order, and nothing in there is unused. Seconds.

    python3 tools/race_mod_check.py

Exits non-zero on a failure. The real game: tools/race_live_check.py.
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import mode_check  # noqa: E402

SCRIPTS = os.path.join(headless.ROOT, "examples", "mods", "multiplayer-race", "scripts")
RULES = os.path.join(headless.ROOT, "src", "core", "net", "rules")  # race.lua, fight.lua and track.lua: every game's


def texts():
    """The number of faults in the translations (what all modes share: modes/lib)."""
    roads = mode_check.read(os.path.join(headless.ROOT, "src", "game", "sa_roads.cpp"))
    # what the game answers and the mod only passes on (map.route)
    faults = mode_check.word_faults(SCRIPTS, every_language=True, also=sorted(mode_check.used_texts(RULES)) + re.findall(r'return "([a-z][a-z ]+)";', roads))
    print("\n".join("FAIL " + f for f in faults) or "ok   the texts in all languages")
    return len(faults)


if __name__ == "__main__":
    import argparse
    argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    exe = mode_check.lua()
    faults = texts()
    sys.exit(subprocess.call([exe, os.path.join(headless.ROOT, "tests", "race_mod", "race_check.lua"), headless.ROOT]) or (1 if faults else 0))
