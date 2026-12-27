#!/usr/bin/env python3
"""What Mods > Catalogue shows (tests/catalogue_view/catalogue_view_check.cpp, docs/MOD_PACKS.md "The page"): builds
launcher/model/catalogue_view.cpp with this computer's C++ compiler (no window, no list) and runs it. The page itself:
tools/launcher_catalogue_check.py.

    python3 tools/catalogue_view_check.py

Exits non-zero on a failure.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

if __name__ == "__main__":
    headless.run_check(__doc__, "catalogue_view_check", ["tests/catalogue_view/catalogue_view_check.cpp", "launcher/model/catalogue_view.cpp"],
                       label="catalogue-view-check", includes=["launcher"],
                       deps=["launcher/model/catalogue_view.h", "src/core/mods/mod_meta.h", "src/util/str.h"])
