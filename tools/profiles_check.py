#!/usr/bin/env python3
"""The settings profiles' desktop check (tests/profiles/profiles_check.cpp): builds src/settings/profiles.cpp with this
computer's C++ compiler - no SDL, no game - and runs it in a temporary folder.

    python3 tools/profiles_check.py

Covers migration (renamed / removed keys, unknown keys kept, backups, downgrade), profile save / load / rename /
delete / default, export / import round trip and the files a profile must never hold. Exits non-zero on a failure.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = ["tests/profiles/profiles_check.cpp", "src/settings/profiles.cpp", "src/settings/settings.cpp", "src/platform/touch/touch_json.cpp"]


def main():
    exe = headless.build_test("profiles_check", SOURCES, incremental=False)
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
