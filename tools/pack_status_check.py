#!/usr/bin/env python3
"""The launcher's game pack code (launcher/model/pack_status.cpp), checked on a computer: no phone, no window, no game.

Builds tests/pack_status/pack_status_cli.cpp with the launcher's pack code and runs it on small fake packs made here (a
zip of pack.json and a library that starts with the ELF magic; stored and deflated). Checks:

  * the status of a pack folder: none, ready, made for another version (old), damaged (a size that is off; the same size
    with one byte changed, seen by the deep check), pack.json gone
  * a .sapack's verification and import: ready, replaced in place (the old library is out, the new one in, read-only),
    refused with the right code and the installed pack untouched: another interface id, game, format, executable, library
    name, a checksum that does not match, a library that is no ELF, no pack.json, no library, not a zip, a missing file
  * a descriptor in place of a path (what a document picker hands over)
  * the SHA-256 against Python's hashlib on a 3 MB library
  * the launcher itself, hidden (--caps mobile --touch --screenshot, no window), when one is built: Home and the pack
    step for each --demo pack:none|ok|old|bad, and a scripted finger on "Choose the pack" (the pick is
    SA_LAUNCHER_PICK_PACK) importing a pack into a scratch folder (SA_PACK_DIR), refusing one for another version

Usage:  python3 tools/pack_status_check.py [--keep] [--no-launcher] [path/to/GTASALauncher]
Exit code 0 when everything holds. Standard library and a C++ compiler (zlib for deflated packs) only; nothing outside the
scratch folder is written.
"""
import hashlib
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import launcher_hits  # noqa: E402  launcher_exe: the launcher a check drives

ROOT = headless.ROOT
SOURCES = ["tests/pack_status/pack_status_cli.cpp", "launcher/model/pack_status.cpp", "launcher/model/json.cpp", "launcher/core/i18n.cpp"]
ABI = "0123456789abcdef"
ELF_SHA1 = "f5f1965481d93dc1ff9d25a09ccc3fab0bede3bf"
failures = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures.append(what)


def compiler():
    return headless.compiler() or sys.exit("pack_status_check: no C++ compiler (set CXX)")


def build(out_dir):
    exe = os.path.join(out_dir, "pack_status_cli")
    cmd = [compiler(), "-std=c++20", "-O1", "-Wall", "-Wextra", "-DSA_MODS_ZLIB", "-I", os.path.join(ROOT, "src"), "-I",
           os.path.join(ROOT, "launcher"), *[os.path.join(ROOT, s) for s in SOURCES], "-lz", "-o", exe]
    print("[pack-status] building the pack code")
    if subprocess.run(cmd).returncode:
        sys.exit("pack_status_check: the pack code does not build")
    return exe


def run(exe, *args, abi=ABI, commit=""):
    p = subprocess.run([exe, *args], capture_output=True, text=True, env=dict(os.environ, SA_PACK_ABI=abi, SA_PACK_COMMIT=commit))
    if p.returncode or not p.stdout.strip():
        return {"state": "crash", "code": p.stderr.strip()[:200], "ok": False, "line": "", "size": 0, "verified": False}
    return json.loads(p.stdout.strip().splitlines()[-1])


def library(size, seed=1, elf=True):
    data = bytearray(hashlib.sha256(b"seed%d" % seed).digest() * (size // 32 + 1))[:size]
    if elf:
        data[:4] = b"\x7fELF"
    return bytes(data)


def info_for(lib, **over):
    info = {"format": 1, "game": "sa", "abi": ABI, "elf_sha1": ELF_SHA1, "source": "0.1.0 (abc1234567)", "library": "libsa_game.so",
            "size": len(lib), "sha256": hashlib.sha256(lib).hexdigest(), "made": 1700000000}
    info.update(over)
    return info


def make_pack(path, lib, info=None, deflate=False, drop=()):
    info = info_for(lib) if info is None else info
    kind = zipfile.ZIP_DEFLATED if deflate else zipfile.ZIP_STORED
    with zipfile.ZipFile(path, "w", kind) as z:
        if "pack.json" not in drop:
            z.writestr("pack.json", json.dumps(info, indent=1))
        if "library" not in drop:
            z.writestr("libsa_game.so", lib)
    return path


def snapshot(folder):
    out = {}
    for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
        with open(os.path.join(folder, name), "rb") as f:
            out[name] = hashlib.sha256(f.read()).hexdigest()
    return out


def launcher_flow(work, packs):
    """The phone's screens on a computer, hidden (no window): Home and Setup for each pack state, then a finger on
    "Choose the pack" with the pick scripted (SA_LAUNCHER_PICK_PACK) imports a real fake pack into a scratch pack folder."""
    exe = launcher_hits.launcher_exe()
    exe = exe if os.path.isfile(exe) else None
    if not exe or "--no-launcher" in sys.argv:
        print("skip launcher flow (no launcher built; pass its path to run it)")
        return
    shots = os.path.join(work, "shots")
    os.makedirs(shots)

    def shot(name, screen, demo=None, script=None, extra_env=None, wait="1.2"):
        path = os.path.join(shots, name + ".png")
        cmd = [exe, "--caps", "mobile", "--touch", "--screenshot", path, "--screen", screen, "--viewport", "390x844",
               "--safe-area", "47,0,34,0", "--wait", wait]
        if demo:
            cmd += ["--demo", demo]
        if script:
            cmd += ["--touch-script", script]
        env = dict(os.environ, SA_PACK_DIR=os.path.join(work, "app-pack"), SA_PACK_ABI=ABI, **(extra_env or {}))
        env.pop("SA_LAUNCHER_PICK_PACK", None)
        env.update(extra_env or {})
        r = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=120)
        if r.returncode or not os.path.isfile(path):
            return None
        with open(path, "rb") as f:
            return hashlib.sha256(f.read()).hexdigest()

    seen = {}
    for demo in ("none", "ok", "old", "bad"):
        for screen in ("home", "setup:pack"):
            for vp in ("390x844",):
                h = shot("%s_%s" % (screen.replace(":", "_"), demo), screen, "pack:" + demo)
                check(h is not None, "hidden screenshot: %s --demo pack:%s at %s" % (screen, demo, vp))
                seen[(screen, demo)] = h
    check(len({seen[("home", d)] for d in ("none", "ok", "old", "bad")}) == 4, "Home differs for the four pack states")
    check(len({seen[("setup:pack", d)] for d in ("none", "ok", "old", "bad")}) == 4, "the pack step differs for the four pack states")

    # a finger on the primary button (the pack step's footer, 390x844: x 195, y 646 dp) imports the scripted pick
    good = make_pack(os.path.join(packs, "flow.sapack"), library(2 * 1024 * 1024, 9), deflate=True)
    before = shot("flow_before", "setup:pack", extra_env={"SA_LAUNCHER_PICK_PACK": good})
    check(not os.path.exists(os.path.join(work, "app-pack", "libsa_game.so")), "nothing is imported before the tap")
    after = shot("flow_after", "setup:pack", script="d:195,646@0.6;u:195,646@0.7", wait="3", extra_env={"SA_LAUNCHER_PICK_PACK": good})
    lib_path = os.path.join(work, "app-pack", "libsa_game.so")
    check(after is not None and os.path.isfile(lib_path), "a tap on Choose the pack imports the picked pack into the app's folder")
    check(os.path.isfile(lib_path) and open(lib_path, "rb").read() == library(2 * 1024 * 1024, 9), "...byte for byte")
    check(before != after, "...and the screen changes (a toast and the ready state)")
    # the same screen with that pack imported reads it from disk (no demo): the pack step says it is ready
    again = shot("flow_disk", "setup:pack")
    check(again is not None and again != before, "the pack folder is read again at the next start (no demo): the screen is not the empty one")
    # a tap with a refused pack changes nothing
    bad = make_pack(os.path.join(packs, "flow_bad.sapack"), library(1024, 8), info_for(library(1024, 8), abi="other"))
    shutil.rmtree(os.path.join(work, "app-pack"), ignore_errors=True)
    shot("flow_refused", "setup:pack", script="d:195,646@0.6;u:195,646@0.7", wait="3", extra_env={"SA_LAUNCHER_PICK_PACK": bad})
    check(not os.path.exists(os.path.join(work, "app-pack", "libsa_game.so")), "a pack made for another version is not imported by the tap")


def main():
    keep = "--keep" in sys.argv
    work = tempfile.mkdtemp(prefix="sa_pack_")
    try:
        exe = build(work)
        packs = os.path.join(work, "packs")
        os.makedirs(packs)
        dest = os.path.join(work, "pack")  # the app's pack folder

        r = run(exe, "inspect", dest)
        check(r["state"] == "none" and r["code"] == "none" and r["line"] == "No game pack yet", "no pack folder: none, \"No game pack yet\"")
        os.makedirs(dest)
        check(run(exe, "inspect", dest)["state"] == "none", "an empty pack folder: none")

        lib1 = library(3 * 1024 * 1024, 1)
        good = make_pack(os.path.join(packs, "good.sapack"), lib1)
        goodz = make_pack(os.path.join(packs, "good_z.sapack"), lib1, deflate=True)

        r = run(exe, "verify", good)
        check(r["state"] == "ready" and r["verified"] and r["size"] == len(lib1), "verify a stored pack: ready, whole, %d bytes" % len(lib1))
        check(run(exe, "verify", goodz)["state"] == "ready", "verify a deflated pack (zlib): ready")
        check(snapshot(dest) == {}, "verifying installs nothing")

        # the SHA-256 against hashlib: pack.json carries hashlib's digest and it verifies; one digit off does not
        bad_sha = info_for(lib1)
        bad_sha["sha256"] = bad_sha["sha256"][:-1] + ("0" if bad_sha["sha256"][-1] != "0" else "1")
        r = run(exe, "verify", make_pack(os.path.join(packs, "sha.sapack"), lib1, bad_sha))
        check(r["state"] == "bad" and r["code"] == "damaged", "a checksum that does not match: damaged")

        # import
        r = run(exe, "import", goodz, dest)
        check(r["ok"] and r["state"] == "ready", "import a deflated pack")
        lib_path = os.path.join(dest, "libsa_game.so")
        check(os.path.isfile(lib_path) and open(lib_path, "rb").read() == lib1, "the library is in the pack folder, byte for byte")
        check(not os.path.exists(lib_path + ".part"), "no .part file left")
        check(not os.stat(lib_path).st_mode & (stat.S_IWUSR | stat.S_IWGRP | stat.S_IWOTH), "the library is read-only")
        check(json.load(open(os.path.join(dest, "pack.json")))["sha256"] == hashlib.sha256(lib1).hexdigest(), "pack.json is next to it")
        r = run(exe, "inspect", dest)
        check(r["state"] == "ready" and r["size"] == len(lib1) and r["line"].startswith("Ready: 3 MB"), "inspect: ready, \"%s\"" % r["line"])
        check(run(exe, "inspect", dest, "deep")["verified"], "inspect deep: the library's SHA-256 matches pack.json's")
        r = run(exe, "inspect", dest, abi="ffff")
        check(r["state"] == "old" and r["line"] == "Made for another version", "another interface id on the app side: old")
        check(run(exe, "inspect", dest, abi="")["state"] == "ready", "an app that does not know its id calls no pack old")
        # the commit (pack.json "commit" against the app's): the same interface id is not enough
        commit = "0123456789abcdef0123456789abcdef01234567"
        check(run(exe, "inspect", dest, commit=commit)["state"] == "ready", "a pack without a commit (made before) stays accepted by an app that knows its commit")
        lib4 = library(1024 * 1024, 11)
        same = make_pack(os.path.join(packs, "commit_same.sapack"), lib4, info_for(lib4, commit=commit))
        other = make_pack(os.path.join(packs, "commit_other.sapack"), lib4, info_for(lib4, commit="f" * 40))
        r = run(exe, "verify", same, commit=commit)
        check(r["ok"] and r["state"] == "ready", "a pack from the app's own commit: ready")
        r = run(exe, "verify", other, commit=commit)
        check(not r["ok"] and r["state"] == "old" and r["code"] == "commit" and r["line"] == "Made for another version",
              "a pack from another commit: old (commit)")
        check("prepare it again" in r["help"].lower() and "another version" in r["help"] and "another version" in r["reason"],
              "...in plain words: \"%s\"" % r["help"])
        check(run(exe, "verify", other)["state"] == "ready", "an app that does not know its commit calls no pack old")

        before = snapshot(dest)
        # refused: nothing changes
        lib2 = library(1024 * 1024, 2)
        cases = [
            ("abi", make_pack(os.path.join(packs, "abi.sapack"), lib2, info_for(lib2, abi="deadbeef")), "old", "abi"),
            ("game", make_pack(os.path.join(packs, "game.sapack"), lib2, info_for(lib2, game="vcs")), "bad", "game"),
            ("format", make_pack(os.path.join(packs, "format.sapack"), lib2, info_for(lib2, format=2)), "bad", "format"),
            ("elf", make_pack(os.path.join(packs, "elf.sapack"), lib2, info_for(lib2, elf_sha1="00" * 20)), "bad", "elf"),
            ("library name", make_pack(os.path.join(packs, "libname.sapack"), lib2, info_for(lib2, library="other.so")), "bad", "library"),
            ("size", make_pack(os.path.join(packs, "size.sapack"), lib2, info_for(lib2, size=len(lib2) + 1)), "bad", "damaged"),
            ("not an ELF", make_pack(os.path.join(packs, "notelf.sapack"), library(4096, 3, elf=False)), "bad", "not_elf"),
            ("no pack.json", make_pack(os.path.join(packs, "noinfo.sapack"), lib2, drop=("pack.json",)), "bad", "not_pack"),
            ("no library", make_pack(os.path.join(packs, "nolib.sapack"), lib2, drop=("library",)), "bad", "no_library"),
        ]
        for name, path, state, code in cases:
            r = run(exe, "import", path, dest)
            check(not r["ok"] and r["state"] == state and r["code"] == code, "import refused: %s (%s/%s)" % (name, r["state"], r["code"]))
        junk = os.path.join(packs, "junk.sapack")
        open(junk, "wb").write(b"this is not a zip" * 100)
        r = run(exe, "import", junk, dest)
        check(not r["ok"] and r["code"] == "not_pack", "import refused: not a zip")
        r = run(exe, "import", os.path.join(packs, "missing.sapack"), dest)
        check(not r["ok"] and r["code"] == "unreadable", "import refused: no such file")
        check(snapshot(dest) == before, "after eleven refusals the installed pack is byte for byte what it was")
        check(not [n for n in os.listdir(dest) if n.endswith(".part")], "...with no .part left")

        # a descriptor, and a new pack replaces the old one in place
        lib3 = library(2 * 1024 * 1024, 4)
        r = run(exe, "import-fd", make_pack(os.path.join(packs, "new.sapack"), lib3), dest)
        check(r["ok"] and r["size"] == len(lib3), "import through a file descriptor")
        check(open(lib_path, "rb").read() == lib3, "...the new library replaced the old one (a read-only file)")

        # the installed pack changes under the app: one byte, then the size, then pack.json
        data = bytearray(lib3)
        os.chmod(lib_path, 0o644)
        data[len(data) // 2] ^= 0xFF
        open(lib_path, "wb").write(bytes(data))
        check(run(exe, "inspect", dest)["state"] == "ready", "one byte changed, same size: the cheap check says ready")
        r = run(exe, "inspect", dest, "deep")
        check(r["state"] == "bad" and r["code"] == "damaged", "...the deep check says damaged")
        open(lib_path, "wb").write(bytes(data[:-100]))
        r = run(exe, "inspect", dest)
        check(r["state"] == "bad" and r["code"] == "size" and r["line"] == "The pack is damaged", "a shorter library: damaged (size)")
        os.remove(os.path.join(dest, "pack.json"))
        r = run(exe, "inspect", dest)
        check(r["state"] == "bad" and r["code"] == "no_info", "pack.json gone: no description")
        os.remove(lib_path)
        check(run(exe, "inspect", dest)["state"] == "none", "the library gone: none")

        launcher_flow(work, packs)
    finally:
        if keep:
            print("kept:", work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("pack_status_check:", "FAILED (%d)" % len(failures) if failures else "ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
