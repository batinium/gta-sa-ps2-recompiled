#!/usr/bin/env python3
"""The phone launcher's ready-to-play check (launcher/model/readiness.cpp) on a computer: no phone, no window, no game.

Usage:  python3 tools/readiness_check.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

headless.run_check(__doc__, "readiness", ["tests/readiness/readiness_test.cpp", "launcher/model/readiness.cpp",
                                          "launcher/core/i18n.cpp"], includes=("launcher",))
