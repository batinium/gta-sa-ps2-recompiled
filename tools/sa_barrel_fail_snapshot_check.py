#!/usr/bin/env python3
"""Check the passive Barrel Roll failure snapshot without starting a game."""
import headless


if __name__ == "__main__":
    headless.run_check(__doc__, "sa_barrel_fail_snapshot", ["tests/sa_barrel_fail_snapshot/check.cpp"],
                       deps=["src/game/sa_schoolflight_failure.h"])
