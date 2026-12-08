#!/usr/bin/env python3
"""The on-phone pack build's runner (tools/device_pack.py) without a compiler or a disc: how the generated code is cut
into units, that a stopped build goes on where it was, the pause file, a failing compile, and the .sapack it writes.

Usage:  python3 tools/device_pack_check.py
"""
import json
import os
import shutil
import sys
import tempfile
import threading
import time
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import device_pack as dp  # noqa: E402

failures = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures.append(what)


# stands for the compiler: writes the -o file and notes the unit it compiled; a source with "boom" in it fails
FAKE = """import sys
a = sys.argv[2:]
src, out = a[a.index("-c") + 1], a[a.index("-o") + 1]
if "boom" in open(src).read():
    sys.exit("boom")
open(out, "w").write("obj")
open(sys.argv[1], "a").write(src + "\\n")
"""


def put(path, text="x"):
    dp.write_if_changed(path, text)


def main():
    work = tempfile.mkdtemp(prefix="sa_device_pack_")
    try:
        gen, w = os.path.join(work, "gen"), os.path.join(work, "w")
        for i in range(70):
            put(os.path.join(gen, "ee", "fn_%04d.cpp" % i))
        for name in ("register_functions.cpp", "register_functions_part00.cpp"):
            put(os.path.join(gen, "ee", name))
        for name in ("vu1_compiled.cpp", "vu1_compiled_part00.cpp", "vu1_compiled_part01.cpp"):
            put(os.path.join(gen, "vu1", name))
        for name in ("ovl_mc.cpp", "sa_overlay_registry.cpp"):
            put(os.path.join(gen, "overlays", name))
        put(os.path.join(work, "kit", "src", "android", "pack_entry.cpp"))
        units = dp.plan_units(gen, w, os.path.join(work, "kit"), "abc")
        names = [u.name for u in units]
        check(len(units) == 3 + 2 + 1 + 2 + 3, "70 game files make 3 batches; VU1, overlays, tables and the entry are units of their own")
        check(names[:2] == ["vu1_compiled_part01", "vu1_compiled_part00"], "the VU1 parts start first")
        by = {u.name: u for u in units}
        check("-Dsa_overlays=sa_overlays_pack" in by["sa_overlay_registry"].flags, "the overlay registry's namespace is renamed")
        check("pch" in by["u0000"].flags and "pch" not in by["vu1_compiled_part00"].flags, "batches use the precompiled header, VU1 not")
        check('-DSA_PACK_ELF_SHA1="abc"' in by["pack_entry"].flags, "the entry carries the disc's checksum")

        put(os.path.join(work, "fake.py"), FAKE)
        log, pch = os.path.join(work, "compiled.txt"), os.path.join(w, "pch")
        put(pch)
        base = [sys.executable, os.path.join(work, "fake.py"), log]

        def compiled():
            lines = open(log).read().split() if os.path.exists(log) else []
            if os.path.exists(log):
                os.remove(log)
            return len(lines)

        dp.compile_all(units, base, pch, w, 4, 4000)
        check(compiled() == len(units), "a first build compiles every unit")
        dp.compile_all(units, base, pch, w, 4, 4000)
        check(compiled() == 0, "a second run compiles nothing")
        os.remove(os.path.join(w, "obj", "u0001.o"))
        put(os.path.join(gen, "ee", "fn_0000.cpp"), "changed")
        dp.compile_all(units, base, pch, w, 4, 4000)
        check(compiled() == 2, "a lost object and a changed source: those two units only")

        shutil.rmtree(os.path.join(w, "obj"))
        put(os.path.join(w, "pause"))
        t = threading.Thread(target=dp.compile_all, args=(units[:3], base, pch, w, 2, 4000), daemon=True)
        t.start()
        time.sleep(1.0)
        held = compiled()
        os.remove(os.path.join(w, "pause"))
        t.join(20)
        check(held == 0 and not t.is_alive() and compiled() == 3, "nothing starts while the pause file is there")

        put(os.path.join(gen, "overlays", "ovl_mc.cpp"), "boom")
        try:
            dp.compile_all(units, base, pch, w, 1, 100)
            check(False, "a failing compile stops the build")
        except SystemExit as e:
            check("ovl_mc" in str(e), "a failing compile stops the build and names the unit")

        lib = os.path.join(work, "lib.so")
        put(lib, "library")
        out = os.path.join(work, "out", "a.sapack")
        dp.write_pack(lib, out, {"abi": "1"})
        with zipfile.ZipFile(out) as z:
            info = json.loads(z.read("pack.json"))
            check(z.namelist() == ["pack.json", dp.PACK_LIBRARY] and info["size"] == 7 and info["format"] == dp.PACK_FORMAT
                  and info["abi"] == "1", "the pack: its description first, then the library")
        check(dp.codegen_flags('/c++ --target=a -DX=1 -DSA_PACK_ABI=\\"z\\" -DPS2X_SPLIT_RUNTIME=1 -DSA_ID_EXTRA=1u -Iinc -g -O2 -std=gnu++20 -c f.cpp')
              == ["--target=a", "-DX=1", "-O2", "-std=gnu++20"], "the kit keeps the code generation flags only")
        check({"device_pack", "recompile", "toolchain", "sa_paths", "progress"} <= set(dp.tool_modules(dp.KIT_SCRIPTS)),
              "the kit has the tools and what they import")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("device_pack_check:", "FAILED (%d)" % len(failures) if failures else "ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
