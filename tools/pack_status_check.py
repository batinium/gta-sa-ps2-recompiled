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
    step for each --demo pack:none|ok|newer|old|bad, and a scripted finger on "Choose the pack" (the pick is
    SA_LAUNCHER_PICK_PACK) importing a pack into a scratch folder (SA_PACK_DIR), refusing one for another version

Usage:  python3 tools/pack_status_check.py [--keep] [--no-launcher] [path/to/GTASALauncher]
Exit code 0 when everything holds. Standard library and a C++ compiler (zlib for deflated packs) only; nothing outside the
scratch folder is written.
"""
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import pack_content  # noqa: E402
import launcher_hits  # noqa: E402  launcher_exe: the launcher a check drives

ROOT = headless.ROOT
SOURCES = ["tests/pack_status/pack_status_cli.cpp", "launcher/model/pack_status.cpp", "launcher/model/json.cpp", "launcher/core/i18n.cpp"]
ABI = "0123456789abcdef"
ELF_SHA1 = "f5f1965481d93dc1ff9d25a09ccc3fab0bede3bf"
failures = []
not_run = []  # parts that did not run: the last line says so (an "ok" over a skipped part is not a full pass)


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures.append(what)


def compiler():
    return headless.compiler() or sys.exit("pack_status_check: no C++ compiler (set CXX)")


def build(out_dir):
    exe = os.path.join(out_dir, "pack_status_cli")
    zflags, zlibs = headless.zlib_args("pack_status_check")
    cmd = [compiler(), "-std=c++20", "-O1", "-Wall", "-Wextra", "-DSA_MODS_ZLIB", "-I", os.path.join(ROOT, "src"), "-I",
           os.path.join(ROOT, "launcher"), *zflags, *[os.path.join(ROOT, s) for s in SOURCES], *zlibs, "-o", exe]
    print("[pack-status] building the pack code")
    if subprocess.run(cmd).returncode:
        sys.exit("pack_status_check: the pack code does not build")
    return exe


def run(exe, *args, abi=ABI, content="", layout="", minrev=0, cpu="", rev=0):
    """The app's expectations, as the environment gives them (launcher/model/pack_status.cpp expected())."""
    p = subprocess.run([exe, *args], capture_output=True, text=True,
                       env=dict(os.environ, SA_PACK_ABI=abi, SA_PACK_CONTENT=content, SA_PACK_LAYOUT=layout,
                                SA_PACK_MIN_REVISION=str(minrev), SA_PACK_REVISION=str(rev), SA_PACK_CPU=cpu))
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
        not_run.append("launcher flow")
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
    demos = ("none", "ok", "newer", "fix", "old", "bad")
    for demo in demos:
        for screen in ("home", "setup:pack"):
            for vp in ("390x844",):
                h = shot("%s_%s" % (screen.replace(":", "_"), demo), screen, "pack:" + demo)
                check(h is not None, "hidden screenshot: %s --demo pack:%s at %s" % (screen, demo, vp))
                seen[(screen, demo)] = h
    check(len({seen[("home", d)] for d in demos}) == 6, "Home differs for the six pack states")
    check(len({seen[("setup:pack", d)] for d in demos}) == 6, "the pack step differs for the six pack states")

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
    refused = shot("flow_refused", "setup:pack", script="d:195,646@0.6;u:195,646@0.7", wait="9", extra_env={"SA_LAUNCHER_PICK_PACK": bad})
    check(refused not in (None, before), "what is wrong and what to do stays on the step, also when the short line at the bottom has gone")
    check(not os.path.exists(os.path.join(work, "app-pack", "libsa_game.so")), "a pack made for another version is not imported by the tap")


def host_calls():
    """What the interface id does NOT cover: the functions of the app that the recompiled code calls through declarations the
    recompiler's scripts write into it (tools/relocate_tables.py: `saStreamLoadBound(...)`, `saCarmodsReadUpgrade(...)`; they
    are not in the runtime's headers). A pack calls them by name: each must exist in src/ with C linkage and the number of
    arguments the pack passes, or a pack from before would load against a function that is gone or changed. Changing one is
    what tools/pack_content.py MIN_REVISION is for."""
    with open(os.path.join(ROOT, "tools", "relocate_tables.py"), encoding="utf-8") as f:
        text = f.read()
    sources = ""
    for d, _, names in os.walk(os.path.join(ROOT, "src")):
        for name in names:
            if name.endswith((".cpp", ".h")):
                with open(os.path.join(d, name), encoding="utf-8", errors="replace") as f:
                    sources += f.read()

    def count(args):
        args = args.strip()
        depth, n = 0, 0 if args in ("", "void") else 1
        for c in args:
            depth += c in "([{"
            depth -= c in ")]}"
            n += c == "," and depth == 0
        return n

    calls = {}
    for line in text.splitlines():
        if '"' not in line:
            continue
        for m in re.finditer(r"\b(sa[A-Z]\w+)\(((?:[^()]|\([^()]*\))*)\)", line):
            calls.setdefault(m.group(1), set()).add(count(m.group(2)))
    check(len(calls) >= 4, "the translation scripts call %d functions of the app (%s)" % (len(calls), ", ".join(sorted(calls))))
    for name, counts in sorted(calls.items()):
        m = re.search(r'extern "C"[^;{(]*\b%s\(([^)]*)\)\s*\{' % name, sources)
        check(bool(m) and count(m.group(1)) in counts,
              "%s: defined in src/ with C linkage, %s parameter(s), called with %s" % (name, count(m.group(1)) if m else "?", sorted(counts)))


def half_done_swaps(exe, work, new_pack, old_lib, new_lib):
    """The app was killed while a new pack was changed over (launcher/model/pack_status.cpp readArchive): every state between two of its
    renames. The next look at the folder (inspect) has a whole pack: the old one until both new files are in place, then the new one."""
    files = {"lib": "libsa_game.so", "info": "pack.json"}
    old = {"lib": old_lib, "info": json.dumps(info_for(old_lib)).encode()}
    new = {"lib": new_lib, "info": json.dumps(info_for(new_lib)).encode()}
    steps = [("lib", "", ".old"), ("info", "", ".old"), ("lib", ".part", ""), ("info", ".part", ""), ("lib", ".old", None), ("info", ".old", None)]
    for done in range(len(steps) + 1):
        for then in ("inspect", "import"):
            folder = os.path.join(work, "half_%d_%s" % (done, then))
            os.makedirs(folder)
            path = lambda what, ending: os.path.join(folder, files[what] + ending)  # noqa: E731
            for what in files:
                for ending, content in (("", old), (".part", new)):
                    with open(path(what, ending), "wb") as f:
                        f.write(content[what])
            for what, a, b in steps[:done]:
                os.remove(path(what, a)) if b is None else os.replace(path(what, a), path(what, b))
            said = "%d of %d steps of the change done, then %s" % (done, len(steps), then)
            if then == "import":  # over the leftovers, and with a pack that is refused: what was there is still whole
                broken = os.path.join(work, "half_broken.sapack")
                with open(new_pack, "rb") as f, open(broken, "wb") as g:
                    g.write(f.read()[:-400])
                check(not run(exe, "import", broken, folder)["ok"], said + " of a pack that is cut short: refused")
            want = new if done >= 4 else old
            check(run(exe, "inspect", folder, "deep")["verified"], said + ": the pack is whole")
            got = {what: open(path(what, ""), "rb").read() for what in files}
            check(got == want, "...and it is the %s one" % ("new" if want is new else "old"))
            check(run(exe, "import", new_pack, folder)["ok"] and sorted(os.listdir(folder)) == sorted(files.values()), "...the next import works and leaves nothing beside it")
            shutil.rmtree(folder)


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
        check(r["state"] == "old" and r["line"] == "Made for another version: make it again", "another interface id on the app side: old")
        check(all(w in r["help"] for w in ("another version of the app", "Make it again on a computer", "(Mobile > Prepare game pack)", ".sapack file here")),
              "...and what to do, with the page and the button: \"%s\"" % r["help"])
        check(run(exe, "inspect", dest, abi="")["state"] == "ready", "an app that does not know its id calls no pack old")
        # The commit never decides (0.1.2: every new app version used to refuse every pack). What is compared is the content id
        # (tools/pack_content.py); a different one only says "a newer pack is available", the pack still plays.
        commit = "0123456789abcdef0123456789abcdef01234567"
        lib4 = library(1024 * 1024, 11)
        CONTENT, OTHER = "00112233aabbccdd", "ffeeddcc99887766"
        packs_c = {name: make_pack(os.path.join(packs, "content_%s.sapack" % name), lib4, info_for(lib4, **extra)) for name, extra in (
            ("same", {"content": CONTENT, "commit": commit}),            # the app's content, from one commit
            ("samecommit2", {"content": CONTENT, "commit": "f" * 40}),   # the app's content, from ANOTHER commit
            ("other", {"content": OTHER, "commit": commit}),             # other content, same interface id
            ("none", {"commit": "e" * 40}),                              # no content id (0.1.0 / 0.1.1) and another commit
            ("nonenocommit", {}))}                                       # no content id, no commit (0.1.0 as built)
        for name in ("same", "samecommit2"):
            r = run(exe, "verify", packs_c[name], content=CONTENT)
            check(r["ok"] and r["state"] == "ready" and r["code"] == "ok" and not r["newer"] and r["line"].startswith("Ready:"),
                  "same content id (%s): ready, whatever the commit" % name)
        r = run(exe, "verify", packs_c["other"], content=CONTENT)
        check(r["ok"] and r["state"] == "ready" and r["code"] == "newer" and r["newer"] and r["line"] == "Works; a newer pack is available",
              "other content id, same interface id: ready, \"%s\"" % r["line"])
        check("works with this version" in r["help"] and "when it suits you" in r["help"] and "nothing asks again" in r["help"],
              "...one calm sentence: \"%s\"" % r["help"])
        for name in ("none", "nonenocommit"):
            r = run(exe, "verify", packs_c[name], content=CONTENT)
            check(r["ok"] and r["state"] == "ready" and r["code"] == "unknown" and r["newer"] and r["line"] == "Works; a newer pack is available",
                  "no content id (made by 0.1.0 / 0.1.1, %s): ready with the same calm line" % name)
        check(run(exe, "verify", packs_c["none"])["code"] == "ok", "an app that does not know its content id calls no pack newer")
        r = run(exe, "import", packs_c["other"], os.path.join(work, "content_dest"), content=CONTENT)
        check(r["ok"] and os.path.isfile(os.path.join(work, "content_dest", "libsa_game.so")), "a newer-available pack is imported like any other")
        r = run(exe, "inspect", os.path.join(work, "content_dest"), content=CONTENT)
        check(r["state"] == "ready" and r["newer"], "...and installed it reads as ready, newer available (the folder is read at every start: no nag, no refusal)")
        # the real refusals stay: another interface id and the rest of `cases` below; the commit is not one of them
        r = run(exe, "verify", make_pack(os.path.join(packs, "abi_commit.sapack"), lib4, info_for(lib4, content=CONTENT, abi="deadbeef")), content=CONTENT)
        check(not r["ok"] and r["state"] == "old" and r["code"] == "abi", "the same content id with another interface id: still old (abi)")
        # the explicit floor: tools/pack_content.py MIN_REVISION (default 0), a pack's content_rev
        rev1 = make_pack(os.path.join(packs, "rev1.sapack"), lib4, info_for(lib4, content=CONTENT, content_rev=1))
        r = run(exe, "verify", good, content=CONTENT, minrev=1)
        check(not r["ok"] and r["state"] == "old" and r["code"] == "revision" and "needs a newer pack" in r["help"],
              "the app asks for revision 1: a pack with none is refused (revision): \"%s\"" % r["help"])
        check(run(exe, "verify", rev1, content=CONTENT, minrev=1)["ok"], "...a pack made with revision 1 is accepted")
        check(run(exe, "verify", good, content=CONTENT)["ok"], "the default floor is 0: nothing is refused for its revision")
        # what an update promises: a pack of 0.1.0 / 0.1.1 (no content, layout, revision or arch in it: built for ARMv8.2, as the phone that made it) with
        # this version's own numbers
        old = info_for(lib4)
        old.update(source="0.1.1", version="0.1.1", commit="")
        r = run(exe, "verify", make_pack(os.path.join(packs, "released.sapack"), lib4, old), content=CONTENT, cpu="armv8.2",
                layout="SA_ID_EXTRA=5900", minrev=pack_content.MIN_REVISION, rev=pack_content.PACK_REVISION)
        check(r["ok"] and r["state"] == "ready" and r["code"] == "unknown", "a pack made by 0.1.1 is accepted by this version, and nobody asks for a new one: \"%s\"" % r["line"])
        # a fix every player should have (PACK_REVISION): the old pack plays and is told plainly what it lacks; no refusal
        r = run(exe, "verify", good, content=CONTENT, rev=1)
        check(r["ok"] and r["state"] == "ready" and r["code"] == "fix" and r["line"] == "Has to be made once more"
              and "freeze at the casino doors" in r["help"] and "you can play with the old one" in r["help"],
              "a pack from before fix 1: still ready, and says \"%s\"" % r["help"])
        check(run(exe, "verify", rev1, content=CONTENT, rev=1)["code"] == "ok", "...a pack made with fix 1: nothing to say")
        r = run(exe, "verify", rev1, content=CONTENT, rev=2)
        check(r["code"] == "fix" and "casino" not in r["help"], "...against fix 2 it names only what it lacks")
        check(not run(exe, "verify", good, abi="ffff", content=CONTENT, rev=1)["ok"], "...and a pack that cannot work stays refused")
        # the table layout: a pack whose tables sit elsewhere would read other memory
        LAY = "SA_CARGEN_BASE=167247872,SA_ID_EXTRA=5900"
        for name, lay, want in (("same", LAY, True), ("other", "SA_CARGEN_BASE=8111984,SA_ID_EXTRA=5900", False),
                                ("subset", "SA_ID_EXTRA=5900", True), ("none", "", True)):
            lp = make_pack(os.path.join(packs, "layout_%s.sapack" % name), lib4, info_for(lib4, **({"layout": lay} if lay else {})))
            r = run(exe, "verify", lp, layout=LAY)
            check(r["ok"] == want and (want or (r["state"] == "old" and r["code"] == "layout")),
                  "layout %s: %s" % (name, "ready" if want else "refused (layout)"))

        # the processor (pack.json "arch" against the phone's baseline, SA_PACK_CPU here): an ARMv8.0 phone (Snapdragon 662 / 680,
        # no LSE atomics) refuses a pack built for ARMv8.2 with a sentence; a newer phone, and a desktop, accept every pack
        lib5 = library(1024 * 1024, 12)
        packs_arch = {a: make_pack(os.path.join(packs, "arch_%s.sapack" % a), lib5, info_for(lib5, arch=a)) for a in ("armv8.0", "armv8.2")}
        r = run(exe, "verify", packs_arch["armv8.0"], cpu="armv8.0")
        check(r["ok"] and r["state"] == "ready", "an armv8.0 pack on an ARMv8.0 phone: ready")
        r = run(exe, "verify", packs_arch["armv8.2"], cpu="armv8.0")
        check(not r["ok"] and r["state"] == "old" and r["code"] == "arch" and r["line"] == "Made for newer phones",
              "an armv8.2 pack on an ARMv8.0 phone: old (arch), \"%s\"" % r["line"])
        check("make it again" in r["help"].lower() and "this version of the app" in r["help"] and "armv8.0" in r["reason"],
              "...in plain words: \"%s\"" % r["help"])
        r = run(exe, "verify", good, cpu="armv8.0")  # no "arch" in pack.json: made before the field, counts as armv8.2
        check(not r["ok"] and r["code"] == "arch", "a pack with no arch (made by 0.1.0) counts as armv8.2: refused on an ARMv8.0 phone")
        r = run(exe, "import", packs_arch["armv8.2"], os.path.join(work, "arch_dest"), cpu="armv8.0")
        check(not r["ok"] and not os.path.exists(os.path.join(work, "arch_dest", "libsa_game.so")), "...and not imported")
        for a in ("armv8.0", "armv8.2"):
            check(run(exe, "verify", packs_arch[a], cpu="armv8.2")["ok"], "a %s pack on an ARMv8.2 phone: ready" % a)
        check(run(exe, "verify", good, cpu="armv8.2")["ok"], "a pack with no arch on an ARMv8.2 phone: ready")
        check(run(exe, "verify", packs_arch["armv8.2"])["ok"] and run(exe, "verify", good)["ok"],
              "a computer that does not know its processor calls no pack old")
        r = run(exe, "inspect", dest, cpu="armv8.0")  # the installed pack (no arch) on an ARMv8.0 phone, e.g. after an app update
        check(r["state"] == "old" and r["code"] == "arch", "an installed pack with no arch on an ARMv8.0 phone: old (arch)")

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
        whole = open(goodz, "rb").read()  # the player's file, cut short or with too much in it: the installed pack stays
        for name, data in (("cut in its library", whole[:len(whole) // 2]), ("cut in its last bytes", whole[:-30])):
            open(junk, "wb").write(data)
            r = run(exe, "import", junk, dest)
            check(not r["ok"] and snapshot(dest) == before, "import refused: %s (%s), the installed pack is untouched" % (name, r["code"]))
        r = run(exe, "import", make_pack(os.path.join(packs, "big.sapack"), lib2 + b"more" * 1000, info_for(lib2), deflate=True), dest)
        check(not r["ok"] and r["code"] == "damaged" and snapshot(dest) == before, "import refused: a library longer than pack.json says, the installed pack is untouched")
        for name in ("../libsa_game.so", "/tmp/x", "lib/x.so", "..\\x"):  # a pack is two plain names
            odd = make_pack(os.path.join(packs, "odd.sapack"), lib2)
            with zipfile.ZipFile(odd, "a") as z:
                z.writestr(name, b"x")
            r = run(exe, "import", odd, dest)
            check(not r["ok"] and r["code"] == "not_pack", "import refused: it also holds %r" % name)
        # the swap fails half way (folders in the way that cannot be moved over): the installed pack comes back
        for blocked, code in (("pack.json.part", "no_space"), ("libsa_game.so.old", "store"), ("pack.json.old", "store")):
            os.makedirs(os.path.join(dest, blocked, "full"))
            r = run(exe, "import", make_pack(os.path.join(packs, "swap.sapack"), lib2), dest)
            check(not r["ok"] and r["code"] == code, "import refused: %s cannot be written (%s)" % (blocked, r["code"]))
            shutil.rmtree(os.path.join(dest, blocked))
            check(snapshot(dest) == before and not os.stat(lib_path).st_mode & stat.S_IWUSR, "...and the pack from before is in place, read-only")
        half_done_swaps(exe, work, make_pack(os.path.join(packs, "swap2.sapack"), lib2), lib1, lib2)
        check(snapshot(dest) == before, "after all refusals the installed pack is byte for byte what it was")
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

        host_calls()
        launcher_flow(work, packs)
    finally:
        if keep:
            print("kept:", work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("pack_status_check:", "FAILED (%d)" % len(failures) if failures else "ok" + (" (PARTIAL, NOT RUN: %s)" % ", ".join(not_run) if not_run else ""))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
