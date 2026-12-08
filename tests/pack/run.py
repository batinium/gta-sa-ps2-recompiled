#!/usr/bin/env python3
"""The game pack loader on this computer (macOS / Linux): builds stand-in packs (tests/pack/fake_pack.cpp with the real
src/android/pack_entry.cpp) and the real loader (src/android/pack_loader.cpp), then checks with dlopen what the loader
accepts and refuses. No disc, no generated code, no Android device: the interface and the checks only.

    python3 tests/pack/run.py          (CXX picks the compiler; default clang++)
"""
import glob
import os
import platform
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
RT = os.path.join(ROOT, "third_party", "PS2Recomp", "ps2xRuntime")
SHA1 = "f5f1965481d93dc1ff9d25a09ccc3fab0bede3bf"  # src/disc/sa_disc_id.h


def main():
    if os.name == "nt":
        sys.exit("tests/pack: macOS or Linux (dlopen)")
    cxx = os.environ.get("CXX") or shutil.which("clang++") or sys.exit("no clang++")
    flags = ["-std=c++20", "-O1", "-fPIC", "-I" + os.path.join(ROOT, "src"), "-I" + os.path.join(RT, "include"),
             "-I" + os.path.join(RT, "src", "lib", "Kernel"),
             "-I" + os.path.join(ROOT, "third_party", "PS2Recomp", "ps2xIOP", "include")]
    if platform.machine().lower() in ("arm64", "aarch64"):  # the runtime's SSE through sse2neon (fetched by a build)
        found = sorted(glob.glob(os.path.join(ROOT, "build", "**", "sse2neon.h"), recursive=True))
        if not found:
            sys.exit("tests/pack: sse2neon.h not found under build/ (any build of the game or the Android app fetches it)")
        flags += ["-DUSE_SSE2NEON", "-I" + os.path.dirname(found[0])]
    shared = ["-shared"] + (["-undefined", "dynamic_lookup"] if sys.platform == "darwin" else [])
    out = tempfile.mkdtemp(prefix="sa-pack-test-")
    entry = os.path.join(ROOT, "src", "android", "pack_entry.cpp")
    fake = os.path.join(ROOT, "tests", "pack", "fake_pack.cpp")

    def build(name, sources, defines, link):
        path = os.path.join(out, name)
        cmd = [cxx] + flags + ["-D" + d for d in defines] + sources + link + ["-o", path]
        r = subprocess.run(cmd)
        if r.returncode != 0:
            sys.exit("tests/pack: build failed: " + " ".join(cmd))
        return path

    os.makedirs(os.path.join(out, "good"))
    good = build("good/libsa_game.so", [entry, fake], ['SA_PACK_ABI="test-abi"', 'SA_PACK_ELF_SHA1="%s"' % SHA1,
                                                       "SA_PACK_HAVE_OVERLAYS=1"], shared)
    os.makedirs(os.path.join(out, "abi"))
    abi = build("abi/libsa_game.so", [entry, fake], ['SA_PACK_ABI="other-abi"', 'SA_PACK_ELF_SHA1="%s"' % SHA1], shared)
    os.makedirs(os.path.join(out, "sha"))
    sha = build("sha/libsa_game.so", [entry, fake], ['SA_PACK_ABI="test-abi"', 'SA_PACK_ELF_SHA1="0000"'], shared)
    os.makedirs(os.path.join(out, "plain"))
    plain = build("plain/libsa_game.so", [fake], [], shared)
    test = build("pack_loader_test", [os.path.join(ROOT, "tests", "pack", "pack_loader_test.cpp"),
                                      os.path.join(ROOT, "src", "android", "pack_loader.cpp")],
                 ["PS2X_SPLIT_RUNTIME=1", 'SA_PACK_ABI="test-abi"'], ["-ldl"] if sys.platform.startswith("linux") else [])
    r = subprocess.run([test, good, abi, sha, plain, os.path.join(out, "missing", "libsa_game.so")])
    shutil.rmtree(out, ignore_errors=True)
    sys.exit(r.returncode)


if __name__ == "__main__":
    main()
