#!/usr/bin/env python3
"""Full-pool report limits (tools/tests/limits_log_test.cpp, src/core/limits/limits.h), headless: a pool asked 194,000 times
writes a few lines and one toast (public issue 49).

    python3 tools/limits_log_check.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_cpp_test("limits_log_check", ["tools/tests/limits_log_test.cpp"])
