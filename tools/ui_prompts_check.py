#!/usr/bin/env python3
"""The overlay menus' button prompts check (tests/ui_prompts/ui_prompts_check.cpp): builds the plain C++ half of the
prompts (src/ui/prompts_core + prompts_menus: which hints each menu footer / header shows on which device) with this
computer's C++ compiler - no SDL, no Dear ImGui, no game, no phone - and fails when a touch screen is told about any key or
button, a pad about a PC key (Enter, Esc, F10, Backspace...), or a face button is not the PlayStation symbol / Xbox letter.
Also the button pictures drawn by code (src/core/input/button_art): every button of the three makers has one of its own, whole.

    python3 tools/ui_prompts_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = [
    "tests/ui_prompts/ui_prompts_check.cpp",
    "src/core/input/button_art.cpp",
    "src/core/input/prompt_names.cpp",
    "src/ui/prompts_core.cpp",
    "src/ui/prompts_menus.cpp",
]


def main():
    headless.run_check(__doc__, "ui_prompts_check", SOURCES, deps=["src/ui/prompts*.h"], label="ui-prompts-check")


if __name__ == "__main__":
    main()
