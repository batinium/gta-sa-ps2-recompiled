#!/usr/bin/env python3
"""The settings profiles' desktop check (tests/profiles/profiles_check.cpp): builds src/settings/profiles.cpp with this
computer's C++ compiler - no SDL, no game - and runs it in a temporary folder.

    python3 tools/profiles_check.py

Covers migration (renamed / removed keys, unknown keys kept, backups, downgrade), profile save / load / rename /
delete / default, export / import round trip and the files a profile must never hold; and that the launcher's Game settings page
leaves a new player's file one (tests/profiles/launcher_settings_check.cpp). Exits non-zero on a failure.
"""
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = ["tests/profiles/profiles_check.cpp", "src/settings/profiles.cpp", "src/settings/settings.cpp", "src/platform/touch/touch_json.cpp"]
PAGE = ["tests/profiles/launcher_settings_check.cpp", "launcher/model/game_settings.cpp", "launcher/model/json.cpp", "launcher/core/i18n.cpp", *SOURCES[1:]]


def main():
    exe = headless.build_test("profiles_check", SOURCES, incremental=False)
    failed = subprocess.call([exe])
    page = headless.build_test("launcher_settings_check", PAGE, includes=("launcher", "launcher/model"), flags=("-std=c++20", "-O1"), incremental=False)
    with tempfile.TemporaryDirectory(prefix="launcher-settings-check-") as work:
        failed += subprocess.call([page, os.path.join(work, "sa.ini")])
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
