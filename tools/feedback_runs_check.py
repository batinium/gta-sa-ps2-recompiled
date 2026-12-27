#!/usr/bin/env python3
"""Draws that read their own render target, without a game or a disc: sprites that share one copy of it (third_party/.../gs/gs_feedback_runs.h)
must give the picture that one copy per sprite gives (tests/feedback_runs).

    python3 tools/feedback_runs_check.py [SEED] [CASES]

In a running game: SA_FEEDBACK_SPLIT=3, lines "[gs-hw] feedback verify".
"""
import sys

from unit_check import run_unit_check

if __name__ == "__main__":
    sys.exit(run_unit_check("feedback_runs", sys.argv[1:]))
