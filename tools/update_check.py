#!/usr/bin/env python3
"""The update checker's desktop check (tests/update/update_check.cpp): builds src/util/update_check.cpp with this
computer's C++ compiler and runs it on canned GitHub release JSON - no network, no game.

    python3 tools/update_check.py

Covers semantic version parsing / ordering, the answers a release query can give (new, current, 404, 403 / 429,
offline, malformed, drafts, pre-releases), the once-a-day schedule and the banner rules, the Latest main answer, and the
self-update's logic (tests/update/update_apply.cpp: SHA-256, the hash a release lists, download URL rules, tarball entry
checks, the protected-path list, the source swap and its rollback on temp folders, the git-or-tarball choice). Then the
hand-off helper (tools/update_handoff.py) rolls back a swap the C++ made.
Also: the banner rules (stays until updated, offline from the saved state, the phone's newer-APK rule, the pack line), the
"New in" rules, and that NEWS (the sentence that ships with the build) is for VERSION. Exits non-zero on a failure.
"""
import json
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

ROOT = headless.ROOT
TESTS = {
    "update_check": ["tests/update/update_check.cpp", "src/util/update_check.cpp", "src/platform/touch/touch_json.cpp"],
    "update_apply": ["tests/update/update_apply.cpp", "src/util/update_apply.cpp", "src/util/update_check.cpp", "src/platform/touch/touch_json.cpp"],
}
failures = []


def fail(text):
    print("FAIL " + text)
    failures.append(text)


def build_and_run(cxx, name, out, extra_args=()):
    exe = os.path.join(out, name + (".exe" if os.name == "nt" else ""))
    cmd = [cxx, "-std=c++17", "-O1", "-Wall", "-I", os.path.join(ROOT, "src"), *[os.path.join(ROOT, s) for s in TESTS[name]], "-o", exe]
    if subprocess.run(cmd).returncode:
        sys.exit(name + ": build failed")
    return exe


def handoff_checks(apply_exe):
    """tools/update_handoff.py: rolls back a swap the C++ made, and does so when the launcher build fails."""
    helper = os.path.join(ROOT, "tools", "update_handoff.py")
    py = sys.executable
    with tempfile.TemporaryDirectory(prefix="sa_handoff_") as base:
        def fixture(name):
            d = os.path.join(base, name)
            if subprocess.run([apply_exe, "--fixture", d]).returncode:
                sys.exit("update_handoff: the fixture was not made")
            return d, os.path.join(d, "install")

        def text(path):
            with open(path, encoding="utf-8") as f:
                return f.read()

        # rollback only
        d, install = fixture("a")
        if text(os.path.join(install, "VERSION")) != "0.2.0\n":
            fail("fixture is not swapped")
        if subprocess.run([py, helper, "--rollback-only", "--root", install]).returncode:
            fail("rollback-only failed")
        if text(os.path.join(install, "VERSION")) != "0.1.0\n" or text(os.path.join(install, "src", "a.cpp")) != "old a":
            fail("rollback did not restore the old source")
        if os.path.exists(os.path.join(install, "src", "new.cpp")) or os.path.exists(install + ".prev"):
            fail("rollback left the new tree or prev behind")
        if text(os.path.join(install, "build", "sa.ini")) != "iso=/disc/gta.iso" or text(os.path.join(install, "mods", "m1", "readme.txt")) != "a mod":
            fail("rollback touched the player's data")
        if subprocess.run([py, helper, "--rollback-only", "--root", install], stdout=subprocess.DEVNULL).returncode == 0:
            fail("a second rollback should say there is nothing to roll back")

        # build fails: rolled back, a note says so
        d, install = fixture("b")
        note = os.path.join(d, "note.json")
        code = subprocess.run([py, helper, "--root", install, "--note", note, "--no-launch", "--build-cmd", "%s -c \"raise SystemExit(3)\"" % py],
                              stdout=subprocess.DEVNULL).returncode
        n = json.loads(text(note)) if os.path.exists(note) else {}
        if code != 1 or n.get("ok") is not False or n.get("stage") != "build" or text(os.path.join(install, "VERSION")) != "0.1.0\n":
            fail("a failed build was not rolled back: %r" % n)

        # A failed rollback must not announce that the old version is back.
        d, install = fixture("unsafe")
        note = os.path.join(d, "note.json")
        path = os.path.join(install + ".prev", ".sa-update-journal.json")
        journal = json.loads(text(path))
        journal["installed"] = ["../outside"]
        with open(path, "w", encoding="utf-8") as f:
            json.dump(journal, f)
        code = subprocess.run([py, helper, "--root", install, "--note", note, "--no-launch", "--build-cmd", "%s -c \"raise SystemExit(3)\"" % py],
                              stdout=subprocess.DEVNULL).returncode
        if code != 1 or json.loads(text(note)).get("stage") != "recovery" or not os.path.isfile(path) or text(os.path.join(install + ".prev", "VERSION")) != "0.1.0\n":
            fail("failed recovery did not keep the previous source and report the problem")

        # build works: the new source stays, prev is kept, the note says ok
        d, install = fixture("c")
        note = os.path.join(d, "note.json")
        code = subprocess.run([py, helper, "--root", install, "--note", note, "--no-launch", "--pid", "999999", "--build-cmd", "%s -c \"pass\"" % py],
                              stdout=subprocess.DEVNULL).returncode
        n = json.loads(text(note)) if os.path.exists(note) else {}
        if code != 0 or n.get("ok") is not True or text(os.path.join(install, "VERSION")) != "0.2.0\n" or not os.path.isdir(install + ".prev"):
            fail("a good build did not keep the new source and prev: %r" % n)

        # started with a pipe to a launcher that is gone (what every launcher up to 0.1.2 does): it still builds
        d, install = fixture("e")
        note = os.path.join(d, "note.json")
        waiter = subprocess.Popen([py, "-c", "import time; time.sleep(1)"])
        reader, writer = os.pipe()
        p = subprocess.Popen([py, helper, "--root", install, "--note", note, "--no-launch", "--pid", str(waiter.pid), "--build-cmd",
                              "%s -c \"print('built', open(r'%s').read())\"" % (py, note)], stdout=writer, stderr=writer)
        os.close(writer)
        os.close(reader)
        waiter.wait()
        code = p.wait()
        n = json.loads(text(note)) if os.path.exists(note) else {}
        log = os.path.join(d, "update_handoff.log")
        if code != 0 or n.get("ok") is not True or not os.path.exists(log) or "built" not in text(log):
            fail("the helper did not outlive the launcher's pipe: exit %s, %r" % (code, n))
        elif '"stage": "wait"' not in text(log):
            fail("while the launcher is built, no note says what to do if that never ends")

        # the launcher never ends: nothing is built, nothing is lost
        d, install = fixture("d")
        note = os.path.join(d, "note.json")
        waiter = subprocess.Popen([py, "-c", "import time; time.sleep(30)"])
        try:
            code = subprocess.run([py, helper, "--root", install, "--note", note, "--no-launch", "--pid", str(waiter.pid), "--wait", "0.6", "--build-cmd",
                                   "%s -c \"raise SystemExit(0)\"" % py], stdout=subprocess.DEVNULL).returncode
        finally:
            waiter.kill()
            waiter.wait()
        n = json.loads(text(note)) if os.path.exists(note) else {}
        if code != 1 or n.get("stage") != "wait" or text(os.path.join(install, "VERSION")) != "0.2.0\n":
            fail("a launcher that did not end was not handled: %r" % n)


def news_check():
    """NEWS (next to VERSION) is "X.Y.Z: one sentence": X.Y.Z must be VERSION's, or a release would say nothing (or the old
    sentence) in "New in" (docs/RELEASING.md)."""
    def first_line(name):
        with open(os.path.join(ROOT, name), encoding="utf-8") as f:
            return f.readline().strip()
    version, news = first_line("VERSION"), first_line("NEWS")
    head, _, sentence = news.partition(":")
    if head.strip() != version:
        fail("NEWS is for %r, VERSION is %r: write the sentence for this release" % (head.strip(), version))
    elif ";" in sentence or '"' in sentence or "\\" in sentence:
        fail("NEWS: no ; \" or backslash in the sentence (it is compiled into the Android app)")
    elif not 8 <= len(sentence.strip()) <= 130:
        fail("NEWS: one sentence of 8 to 130 characters after the version")
    else:
        print("news: NEWS matches VERSION %s" % version)


def main():
    news_check()
    cxx = headless.compiler()
    if not cxx:
        sys.exit("update_check: no C++ compiler (set CXX)")
    out = os.path.join(ROOT, "build", "update_check")
    os.makedirs(out, exist_ok=True)
    exes = {name: build_and_run(cxx, name, out) for name in TESTS}
    rc = 0
    for name, exe in exes.items():
        if subprocess.call([exe]):
            rc = 1
    handoff_checks(exes["update_apply"])
    if failures:
        print("update_handoff: %d failure(s)" % len(failures))
        rc = 1
    else:
        print("update_handoff: all passed")
    sys.exit(rc)


if __name__ == "__main__":
    main()
