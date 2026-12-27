#!/usr/bin/env python3
"""Exercise a desktop port's F5 pages, F2 handoff, key bindings and replacement pictures without booting a game."""
import headless


if __name__ == "__main__":
    headless.run_check(
        __doc__, "port_menu_check",
        ["tests/port_menu/check.cpp", "src/core/input/button_art.cpp", "src/ui/unified_nav.cpp"],
        includes=["third_party/PS2Recomp/ps2xRuntime/include"],
        deps=["src/core/input/*.h", "src/ui/port*.h", "src/ui/tab_menu.h", "src/ui/unified_nav.h",
              "third_party/PS2Recomp/ps2xRuntime/include/runtime/gs/gs_hw.h"],
    )
