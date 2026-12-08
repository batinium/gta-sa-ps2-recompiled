#!/usr/bin/env python3
"""The Lua 0.3 HUD check (tests/lua_hud/lua_hud_check.cpp, docs/MODS.md "Drawing"): the store and the 640 x 448 mapping of
src/game/sa_lua_hud_model.h, and the Lua prelude (free text, hud.text / hud.rect, ui.menu, camera, key_up, pad) run in a plain
Lua state with stubbed host functions - no SDL, no game, no window. Compiles third_party/lua with the C compiler first.

    python3 tools/lua_hud_check.py

Exits non-zero on a failure.
"""
import glob
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402


def lua_library():
    """build/lua_hud_check/liblua.a from third_party/lua (the interpreter's own main files left out)."""
    out = os.path.join(headless.ROOT, "build", "lua_hud_check", "obj")
    lib = os.path.join(headless.ROOT, "build", "lua_hud_check", "liblua.a")
    srcs = [p for p in sorted(glob.glob(os.path.join(headless.ROOT, "third_party", "lua", "*.c")))
            if os.path.basename(p) not in ("lua.c", "luac.c")]
    if os.path.exists(lib) and os.path.getmtime(lib) >= max(os.path.getmtime(p) for p in srcs):
        return lib
    cc = next((c for c in (os.environ.get("CC"), "cc", "clang", "gcc") if c and shutil.which(c)), None)
    if not cc:
        sys.exit("lua_hud_check: no C compiler (set CC)")
    os.makedirs(out, exist_ok=True)
    objs = []
    for s in srcs:
        o = os.path.join(out, os.path.basename(s)[:-2] + ".o")
        if subprocess.run([cc, "-O1", "-w", "-c", s, "-o", o]).returncode:
            sys.exit("lua_hud_check: lua build failed")
        objs.append(o)
    if os.path.exists(lib):
        os.remove(lib)
    if subprocess.run(["ar", "rcs", lib, *objs]).returncode:
        sys.exit("lua_hud_check: ar failed")
    return lib


if __name__ == "__main__":
    import argparse
    argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    exe = headless.build_test("lua_hud_check", ["tests/lua_hud/lua_hud_check.cpp"], label="lua-hud-check",
                              includes=["third_party/lua"], libs=[lua_library()],
                              deps=["src/game/sa_lua_hud_model.h", "src/game/sa_lua_prelude.inc"])
    sys.exit(subprocess.call([exe, headless.ROOT]))
