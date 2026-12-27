#!/usr/bin/env python3
"""The touch controls' desktop check (tests/touch/touch_check.cpp): builds the platform-neutral core
(src/platform/touch: schema, layout, hit test, state machine) with this computer's C++ compiler - no SDL, no game, no
phone - and runs it on the layout files.

    python3 tools/touch_check.py                 San Andreas' (src/platform/touch/layouts), GTA Stories' and Bully's layout
    python3 tools/touch_check.py my_layout.json  another layout file (SA_TOUCH_LAYOUT's format)

Exits non-zero on a failure. tools/android.py touch-check runs the same check.
"""
import argparse
import glob
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

ROOT = headless.ROOT
SOURCES = [
    "tests/touch/touch_check.cpp",
    "src/platform/input_router.cpp",
    "src/platform/touch/touch_layout.cpp",
    "src/platform/touch/touch_controller.cpp",
    "src/platform/touch/touch_editor.cpp",
    "src/platform/touch/touch_json.cpp",
    "src/platform/touch/touch_slots.cpp",
    "src/platform/touch/touch_gestures.cpp",
]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("layouts", nargs="*", help="layout files (default: src/platform/touch/layouts/*.json, GTA Stories' and Bully's)")
    a = ap.parse_args()
    layouts = a.layouts or sorted(glob.glob(os.path.join(ROOT, "src/platform/touch/layouts/*.json"))) + [
        os.path.join(ROOT, "games/stories/touch_layout.json"), os.path.join(ROOT, "games/bully/touch_layout.json")]
    exe = headless.build_test("touch_check", SOURCES, deps=["src/platform/touch/*.h"], label="touch-check")
    sys.exit(subprocess.call([exe, *layouts]))


if __name__ == "__main__":
    main()
