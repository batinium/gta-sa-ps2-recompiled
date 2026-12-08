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


def build_test(tag, sources, exe_name=None, out_dir=None, deps=(), flags=FLAGS, includes=(), libs=(), label=None,
               fail_hint="", incremental=True, windows_exe=True):
    """Compiles `sources` (paths from the repository root; src/ and `includes` on the include path, then `libs`) into
    `out_dir` (default build/<tag>/) / `exe_name` (default `tag`; '.exe' added on Windows unless windows_exe=False) and
    returns the executable's path. incremental: skipped when the executable is newer than the sources and `deps` (paths or
    globs from the root). `label`: prints '[label] building: <sources>' first. Exits '<tag>: no C++ compiler (set CXX)' /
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
