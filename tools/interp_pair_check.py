#!/usr/bin/env python3
"""Frame interpolation pairing test and benchmark (tests/interp_pair/check.cpp).

    python3 tools/interp_pair_check.py [DRAWS=6000] [FRAMES=40]
    python3 tools/interp_pair_check.py --dump FILE      replay a game's SA_INTERP_DUMP file (first 120 frames of draw descriptions)

Builds the check with the system C++ compiler (no game, no disc), runs the pairing of third_party/.../gs/interp_pair.h and
the reference (the pairing as it was before the speed-up) on the same frames and fails when any pairing differs; the shipped
pairing is also compared result for result (pairings, shifts, camera delta, counters) with tests/interp_pair/interp_pair_ref.h, a
frozen copy of the pairing before the host-side speed-up, in every mode (chained keys, keys from the caller, not chained, fast = false).
"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    gs = os.path.join(ROOT, "third_party", "PS2Recomp", "ps2xRuntime", "src", "lib", "gs")
    out = os.path.join(tempfile.mkdtemp(prefix="interp_pair_"), "check")
    cxx = os.environ.get("CXX", "clang++")
    r = subprocess.run([cxx, "-O2", "-std=c++20", "-I", gs, os.path.join(ROOT, "tests", "interp_pair", "check.cpp"), "-o", out])
    if r.returncode:
        return r.returncode
    return subprocess.run([out] + sys.argv[1:]).returncode


if __name__ == "__main__":
    sys.exit(main())
