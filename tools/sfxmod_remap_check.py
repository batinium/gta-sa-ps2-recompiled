#!/usr/bin/env python3
"""Sound mods: PC GENRL numbering -> the console's (src/game/sa_sfxmod_remap.h, docs/MODS.md "Sounds"), headless.

    python3 tools/sfxmod_remap_check.py

PC Bank_137 (weapons) has 89 sounds, the console 85: PC 55 and 79-81 do not exist there, so the PC numbers 56-89 name
other console sounds; Bank_053 is shifted by one and Bank_132 has two sounds swapped. Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_cpp_test("sfxmod_remap_check", ["tools/tests/sfxmod_remap_test.cpp"])
