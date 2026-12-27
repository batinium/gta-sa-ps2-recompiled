#!/usr/bin/env python3
"""Frame interpolation pairing test and benchmark (tests/interp_pair/check.cpp).

    python3 tools/interp_pair_check.py [DRAWS=6000] [FRAMES=40]
    python3 tools/interp_pair_check.py --dump FILE      replay a game's SA_INTERP_DUMP file (first 120 frames of draw descriptions)

Builds the check with the system C++ compiler (no game, no disc), runs the pairing of third_party/.../gs/interp_pair.h and
the reference (the pairing as it was before the speed-up) on the same frames and fails when any pairing differs; the shipped
pairing is also compared result for result (pairings, shifts, camera delta, counters) with tests/interp_pair/interp_pair_ref.h, a
frozen copy of the pairing before the host-side speed-up, in every mode (chained keys, keys from the caller, not chained, fast = false).
"""
import sys

from unit_check import run_unit_check

if __name__ == "__main__":
    sys.exit(run_unit_check("interp_pair", sys.argv[1:]))
