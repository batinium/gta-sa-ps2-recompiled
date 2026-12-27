#!/usr/bin/env python3
"""Build and run a headless C++ test with this computer's compiler (no SDL, no game): the shared home of the
`*_check.py` runners (AGENTS Step 0, docs/HELPERS.md). A runner never copies the compiler search / build command itself.

    import headless
    headless.run_cpp_test("mousecap_check", ["tools/tests/mousecap_test.cpp"])   # exits with the test's code
    exe = headless.build_test("touch_check", SOURCES, deps=["src/platform/touch/*.h"], label="touch-check")
    sys.exit(subprocess.call([exe, *args]))
"""
import glob
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FLAGS = ("-std=c++17", "-O1", "-Wall")


def compiler():
    """$CXX, else the first of c++ / clang++ / g++ on PATH, else None."""
    return next((n for n in (os.environ.get("CXX"), "c++", "clang++", "g++") if n and shutil.which(n)), None)


def zlib_args(tag):
    """-> (compiler flags, link items) for a check that includes <zlib.h>. Where zlib is a system library: ([], ["-lz"]). Windows has none: zlib is
    compiled from deps/zlib (the same source the game's build takes; once, into build/zlib_check) and its objects are linked. Neither there: exits
    77 ("could not run", tools/run_gates.py reports a SKIP with the reason), never a pass."""
    if os.name != "nt":
        return [], ["-lz"]
    cxx = compiler()
    src = os.path.join(ROOT, "deps", "zlib")
    sources = sorted(glob.glob(os.path.join(src, "*.c")))
    config = os.path.join(src, "zconf.h.included")  # FetchContent's copy of zconf.h: the build keeps its own, with the same contents
    if not cxx or not sources or not os.path.exists(config):
        print("%s: no zlib: Windows has none, and deps/zlib is not in this tree (python tools/deps.py fetches it)" % tag)
        sys.exit(77)
    out = os.path.join(ROOT, "build", "zlib_check")
    os.makedirs(os.path.join(out, "include"), exist_ok=True)
    header = os.path.join(out, "include", "zconf.h")
    if not os.path.exists(header):
        shutil.copyfile(config, header)
    objects = []
    for c in sources:
        obj = os.path.join(out, os.path.basename(c)[:-2] + ".o")
        if not os.path.exists(obj) or os.path.getmtime(obj) < os.path.getmtime(c):
            if subprocess.run([cxx, "-x", "c", "-O2", "-w", "-I", src, "-I", os.path.join(out, "include"), "-c", c, "-o", obj]).returncode:
                sys.exit("%s: zlib does not build" % tag)
        objects.append(obj)
    return ["-I", src, "-I", os.path.join(out, "include")], objects


# the sources of the mod installer (core::modinstall::install), for every check that links it
MOD_INSTALLER = ("src/core/mods/mod_install.cpp", "src/core/mods/mod_clickteam.cpp", "src/util/unarc.cpp", "src/platform/memory.cpp")


def build_test(tag, sources, exe_name=None, out_dir=None, deps=(), flags=FLAGS, includes=(), libs=(), label=None,
               fail_hint="", incremental=True, windows_exe=True, side_by_side=False):
    """Compiles `sources` (paths from the repository root; src/ and `includes` on the include path, then `libs`) into
    `out_dir` (default build/<tag>/) / `exe_name` (default `tag`; '.exe' added on Windows unless windows_exe=False) and
    returns the executable's path. incremental: skipped when the executable is newer than the sources and `deps` (paths or
    globs from the root). side_by_side: a compiler for each source at the same time, for a gate whose sources take long.
    `label`: prints '[label] building: <sources>' first. Exits '<tag>: no C++ compiler (set CXX)' /
    '<tag>: build failed<fail_hint>' on a problem."""
    cxx = compiler()
    if not cxx:
        sys.exit("%s: no C++ compiler (set CXX)" % tag)
    out = out_dir or os.path.join(ROOT, "build", tag)
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, (exe_name or tag) + (".exe" if windows_exe and os.name == "nt" else ""))
    paths = [os.path.join(ROOT, s) for s in sources]
    if incremental:
        dep_paths = [p for d in deps for p in glob.glob(os.path.join(ROOT, d))]  # a missing header is left out
        if os.path.exists(exe) and os.path.getmtime(exe) >= max(os.path.getmtime(p) for p in paths + dep_paths):
            return exe
    inc = [x for i in includes for x in ("-I", os.path.join(ROOT, i))]
    cmd = [cxx, *flags, "-I", os.path.join(ROOT, "src"), *inc, *paths, *libs, "-o", exe]
    if label:
        print("[%s] building:" % label, " ".join(sources))
    if side_by_side:
        objects = [os.path.join(out, os.path.basename(p) + ".o") for p in paths]
        running = [subprocess.Popen([cxx, *flags, "-I", os.path.join(ROOT, "src"), *inc, "-c", p, "-o", o]) for p, o in zip(paths, objects)]
        if any([p.wait() for p in running]):  # a list: all of them are waited for
            sys.exit("%s: build failed%s" % (tag, fail_hint))
        cmd = [cxx, *flags, *objects, *libs, "-o", exe]
    if subprocess.run(cmd).returncode:
        sys.exit("%s: build failed%s" % (tag, fail_hint))
    return exe


def run_cpp_test(name, sources, args=(), flags=FLAGS):
    """Compiles `sources` (paths from the repository root; src/ on the include path) into build/<name>/ and exits with the
    test's exit code (a missing compiler or a failed build exits non-zero with a message)."""
    exe = build_test(name, sources, flags=flags, incremental=False)
    sys.exit(subprocess.call([exe, *args]))


def run_check(doc, tag, sources, args=(), **build):
    """The whole main() of a check that takes no options: --help prints `doc`; builds (build_test(tag, sources, **build)) and
    exits with the test's exit code."""
    import argparse
    argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    exe = build_test(tag, sources, **build)
    sys.exit(subprocess.call([exe, *args]))
