#!/usr/bin/env python3
"""Guest RAM bounds, checked headless (tools/tests/guest_bounds_test.cpp, src/game/sa_guest.h): inSpan / inRam never wrap,
so the addresses 0xFFFFFFFC..0xFFFFFFFF (and the folded last 3 bytes of RAM) are refused by every reader and writer, and
every valid address keeps the answer of the old `a + n <= size` test (bugs3). Builds with this computer's C++ compiler; no
game, no disc, no files.

    python3 tools/guest_bounds_check.py

Exits non-zero on a failure.
"""
import os
import platform
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402


def main():
    if "-h" in sys.argv[1:] or "--help" in sys.argv[1:]:
        print(__doc__)
        return
    flags = headless.FLAGS + ("-Wextra",)
    includes = ["third_party/PS2Recomp/ps2xRuntime/include"]
    if platform.machine().lower() in ("arm64", "aarch64"):
        # runtime/ps2_memory.h takes the SSE types from sse2neon on ARM (the game's build sets USE_SSE2NEON the same way)
        # deps/ (tools/deps.py) or, in a clone, what the game's build downloaded
        places = [os.path.join(headless.ROOT, *p) for p in (("deps", "sse2neon"), ("build", "release", "_deps", "sse2neon-src"))]
        found = [p for p in places if os.path.isfile(os.path.join(p, "sse2neon.h"))]
        if not found:
            sys.exit("guest_bounds_check: no sse2neon.h in %s - build the game once, or `tools/deps.py fetch deps`" % " or ".join(places))
        flags += ("-DUSE_SSE2NEON", "-isystem", found[0])
    exe = headless.build_test("guest_bounds_check", ["tools/tests/guest_bounds_test.cpp"], flags=flags, includes=includes,
                              incremental=False, windows_exe=False)
    sys.exit(subprocess.call([exe]))


if __name__ == "__main__":
    main()
