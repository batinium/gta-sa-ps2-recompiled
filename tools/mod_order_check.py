#!/usr/bin/env python3
"""The Mods page's load order changes (tests/mod_order/mod_order_check.cpp, docs/LAUNCHER.md "Mods"): builds launcher/model/mod_order.h
with this computer's C++ compiler (no window, no mods) and runs it.

    python3 tools/mod_order_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "mod_order_check", ["tests/mod_order/mod_order_check.cpp"], label="mod-order-check", includes=["launcher"],
                       deps=["launcher/model/mod_order.h", "src/core/mods/mod_rank.h"])
