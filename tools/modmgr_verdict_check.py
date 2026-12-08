#!/usr/bin/env python3
"""The Mod Bay verdict chips, checked headless (tests/modmgr_verdict/modmgr_verdict_check.cpp, src/game/sa_modmgr_verdict.cpp):
canned loader reports (a Misterix-like total conversion, a car mod, a sound mod, a map mod, an .asi-only mod, a weapon pack and
the edge cases) must give WORKS / PARTLY / NOT SUPPORTED / NEEDS PERMISSION / CHECK / OFF with the right reasons, and the same
report always the same verdict. Builds with this computer's C++ compiler; no game, no disc, no files.

    python3 tools/modmgr_verdict_check.py

Exits non-zero on a failure.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402



def main():  # dup-ok: the same three-line runner as every headless check
    exe = headless.build_test("modmgr_verdict_check", ["tests/modmgr_verdict/modmgr_verdict_check.cpp", "src/game/sa_modmgr_verdict.cpp"],
                              flags=headless.FLAGS + ("-Wextra",), includes=["third_party/PS2Recomp/ps2xRuntime/include"],
                              incremental=False, windows_exe=False)
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
