#!/usr/bin/env python3
"""The achievements core on a computer (tests/achievements/check.cpp, src/core/achievements/client.*, sa_achievements_tables.h):
made-up memory, made-up achievements through the real rc_client (rcheevos v12.5.0, MIT) and a fake server with canned JSON.
No account, no network (the rcheevos source is the only download, from the official repository at its pinned tag, and only when
deps/rcheevos or a build tree has none), no game data.

    python3 tools/achievements_check.py

Exits non-zero on a failed check."""
import glob
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

ROOT = headless.ROOT
# the pin (the same as third_party/rcheevos/CMakeLists.txt and tools/android_pins.py)
URL, TAG, COMMIT = "https://github.com/RetroAchievements/rcheevos.git", "v12.5.0", "1433173220a7eaede6a9ed7a18e94117be1821e0"
# what rc_client needs (third_party/rcheevos/CMakeLists.txt): no file hashers, no RAIntegration
C_FILES = (["src/rapi/rc_api_%s.c" % n for n in ("common", "runtime", "user", "info", "editor")] +
           sorted(os.path.relpath(p, os.path.join("deps", "rcheevos")) for p in []) +
           ["src/rc_client.c", "src/rc_compat.c", "src/rc_util.c", "src/rc_version.c", "src/rhash/md5.c"])


def source_dir():
    """deps/rcheevos, a CMake build tree's copy, or one shallow clone of the official repository at the tag into build/achievements/."""
    for d in (os.path.join(ROOT, "deps", "rcheevos"), os.path.join(ROOT, "build", "release", "_deps", "rcheevos-src"),
              os.path.join(ROOT, "build", "achievements", "rcheevos-src")):
        if os.path.isfile(os.path.join(d, "include", "rc_client.h")):
            return d
    dest = os.path.join(ROOT, "build", "achievements", "rcheevos-src")
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    print("[achievements] fetching rcheevos %s from the official repository" % TAG)
    subprocess.check_call(["git", "clone", "--quiet", "--depth", "1", "--branch", TAG, URL, dest])
    got = subprocess.check_output(["git", "-C", dest, "rev-parse", "HEAD"], text=True).strip()
    if got != COMMIT:
        shutil.rmtree(dest, ignore_errors=True)
        sys.exit("achievements_check: the tag %s is at %s, expected %s" % (TAG, got, COMMIT))
    shutil.rmtree(os.path.join(dest, ".git"), ignore_errors=True)
    return dest


def objects(src):
    out = os.path.join(ROOT, "build", "achievements", "obj")
    os.makedirs(out, exist_ok=True)
    cc = next((c for c in (os.environ.get("CC"), "cc", "clang", "gcc") if c and shutil.which(c)), None)
    if not cc:
        sys.exit("achievements_check: no C compiler (set CC)")
    files = C_FILES + sorted(os.path.relpath(p, src) for p in glob.glob(os.path.join(src, "src", "rcheevos", "*.c")))
    objs = []
    for rel in files:
        o = os.path.join(out, rel.replace("/", "_") + ".o")
        c = os.path.join(src, rel)
        if not os.path.exists(o) or os.path.getmtime(o) < os.path.getmtime(c):
            cmd = [cc, "-c", "-O1", "-w", "-std=c99", "-I", os.path.join(src, "include"), "-I", os.path.join(src, "src"),
                   "-I", os.path.join(src, "src", "rcheevos"), "-I", os.path.join(src, "src", "rapi"),
                   "-I", os.path.join(src, "src", "rhash"), c, "-o", o]
            if subprocess.run(cmd).returncode:
                sys.exit("achievements_check: compiling %s failed" % rel)
        objs.append(o)
    return objs


if __name__ == "__main__":
    import argparse
    argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    src = source_dir()
    exe = headless.build_test(
        "achievements_check", ["tests/achievements/check.cpp", "src/core/achievements/client.cpp", "src/core/achievements/journal.cpp"],
        deps=["src/core/achievements/*.h", "src/game/sa_achievements_*.h", "src/game/sa_wideids.h", "games/stories/common/*achievements*.h"], libs=objects(src) + ["-lpthread"],
        includes=[os.path.relpath(os.path.join(src, "include"), ROOT)], label="achievements-check",
        flags=headless.FLAGS + ("-Wno-sign-compare",), incremental=False)
    sys.exit(subprocess.call([exe]))
