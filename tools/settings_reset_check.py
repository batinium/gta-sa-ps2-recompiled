#!/usr/bin/env python3
"""Check shared settings writes and resets without a game or a player's settings file."""
import os
import subprocess
import sys
import tempfile

import headless


def main():
    sources = ["tests/settings_reset/settings_reset_check.cpp", "src/settings/settings.cpp",
               "src/settings/profiles.cpp", "src/platform/touch/touch_json.cpp"]
    with tempfile.TemporaryDirectory(prefix="settings-reset-") as work:
        exe = headless.build_test("settings_reset_check", sources, out_dir=work, incremental=False)
        env = dict(os.environ)
        env.pop("PS2X_SETTINGS_RESET_HANDLERS", None)
        env["PS2X_RESET_TEST_OVERRIDE"] = "1"
        for mode in ("enabled", "disabled"):
            if mode == "disabled":
                env["PS2X_SETTINGS_RESET_HANDLERS"] = "0"
            result = subprocess.run([exe, os.path.join(work, mode + ".ini"), mode], env=env)
            if result.returncode:
                return result.returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
