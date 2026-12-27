#!/usr/bin/env python3
"""Does this source still open the game packs players have? (docs/ANDROID.md "The game pack")

The app refuses a pack with another interface id. The id is a hash over every header of the runtime and src/android/pack_abi.h
(CMakeLists.txt, SA_PACK_ABI), so a declaration added to one of them costs every phone player hours for a new pack. This check works
the id out the way CMake does and compares it with the id of the released packs.

    python3 tools/pack_abi_check.py             exit 1 when the id is not the released one
    python3 tools/pack_abi_check.py --print     only the id

When it fails: move what the recompiled code does not need to third_party/PS2Recomp/ps2xRuntime/host_include. Only when packs really
cannot work any more: put the new id in RELEASED_ABI and say in the release notes that the pack must be made again.
"""
import hashlib
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RELEASED_ABI = "836d7829ec8d5721"  # not released yet: since pmfhl.lw and pinth / pinteh were put right (the packs of 0.1.0 to 0.1.2: c91e44be5dd8e24e)
HEADERS = "third_party/PS2Recomp/ps2xRuntime/include"
OWN = "src/android/pack_abi.h"


def interface_id(root, *own):
    """`own`: the header(s) of the game's pack (San Andreas' by default; src/core/pack_interface.cmake makes the same id)"""
    files = [os.path.join(d, n) for d, _, names in os.walk(os.path.join(root, HEADERS)) for n in names]
    files = sorted(os.path.relpath(f, root).replace(os.sep, "/") for f in files if not f.endswith(".DS_Store"))
    text = ""
    for rel in sorted(files + list(own or (OWN,))):
        with open(os.path.join(root, rel), "rb") as f:
            text += "%s %s\n" % (rel, hashlib.sha1(f.read().replace(b"\r\n", b"\n")).hexdigest())
    return hashlib.sha1(text.encode()).hexdigest()[:16]


def main():
    got = interface_id(ROOT)
    if "--print" in sys.argv[1:]:
        print(got)
        return 0
    if got == RELEASED_ABI:
        print("pack interface id %s: the packs players have still open" % got)
        return 0
    print("FAIL: pack interface id %s, the released packs have %s: the app would refuse every pack players have made.\n"
          "A header below %s (or %s) changed. Put what the recompiled code does not use in ps2xRuntime/host_include." % (got, RELEASED_ABI, HEADERS, OWN))
    return 1


if __name__ == "__main__":
    sys.exit(main())
