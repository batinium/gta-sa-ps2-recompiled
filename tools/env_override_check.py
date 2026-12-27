#!/usr/bin/env python3
"""env.txt and what an older build's sa.ini loads as, desktop headless (tests/env_override/env_override_check.cpp): builds the check with
this computer's C++ compiler (platform/env_file.cpp + settings/settings.cpp only: no SDL, no game) and runs it once per case in a
scratch folder. If build/sa.ini and build/play_release/sa.ini exist in the checkout (or the main checkout above a worktree), copies
of them are also run through the migration; the originals are never touched and never leave the scratch folder.

    python3 tools/env_override_check.py

Exits non-zero on a failure.
"""
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

ROOT = headless.ROOT
SOURCES = ["tests/env_override/env_override_check.cpp", "src/platform/env_file.cpp", "src/settings/settings.cpp"]


def find_fixture(*parts):
    here = ROOT
    for _ in range(5):  # a linked worktree may sit a few folders below the main checkout
        p = os.path.join(here, *parts)
        if os.path.isfile(p):
            return p
        here = os.path.dirname(here)
    return None


def _atoi(text):
    """std::atoi: leading sign and digits, 0 when there are none."""
    t = text.strip()
    n = 0
    while n < len(t) and (t[n].isdigit() or (n == 0 and t[n] in "+-")):
        n += 1
    try:
        return int(t[:n])
    except ValueError:
        return 0


def expected_load(path):
    """What the two rows of env_override_check.cpp must load as from the sa.ini at `path` (settings::load's rules, written out
    for these rows only): (display.frame_cap, graphics.model_memory, dropped keys) as the check's argv strings."""
    found = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            t = line.strip()
            if not t or t[0] in "#;" or "=" not in t:
                continue
            k, v = t.split("=", 1)
            found[k.strip()] = v.strip()
    has_mark = "defaults.version" in found
    version = _atoi(found["defaults.version"]) if has_mark else 0
    dropped = [k for k in ("game.limits", "game.ram_mb") if k in found]  # retired: whatever they say (std::set order)
    only_disc = all(k in ("defaults.version", "iso") for k in found)
    mm = 80  # default; an explicit 0..80 is the player's choice, but the old default 24 before version 6 is not
    if "graphics.model_memory" in found:
        v = min(_atoi(found["graphics.model_memory"]), 80)
        if version < 6 and v == 24:
            dropped.append("graphics.model_memory")
        elif v >= 0:
            mm = v
    legacy_from = -1 if (not has_mark and only_disc) or version >= 3 else version
    cap = 30 if 0 <= legacy_from < 3 else 0  # legacyDefault 30, changedIn 3
    if "display.frame_cap" in found and 0 <= _atoi(found["display.frame_cap"]) <= 240:
        cap = _atoi(found["display.frame_cap"])
    return str(cap), str(mm), ",".join(dropped)


def main():
    work = tempfile.mkdtemp(prefix="env_override_")
    exe = headless.build_test("env_override_check", SOURCES, "check", out_dir=work, incremental=False)
    runs = 0
    failed = []

    def run(name, *args):
        nonlocal runs
        runs += 1
        if args[0] == "load" and "fixture" not in args[1]:  # the rule copy in expected_load() must agree with every written case
            want = (args[2], args[3], args[4] if len(args) > 4 else "")
            if expected_load(args[1]) != want:
                failed.append(name + " (expected_load)")
                print("FAIL", name, "expected_load() says", expected_load(args[1]), "the case says", want, file=sys.stderr)
        r = subprocess.run([exe, *args], capture_output=True, text=True)
        if r.returncode:
            failed.append(name)
            print("FAIL", name, r.stderr.strip(), file=sys.stderr)
        else:
            print("ok  ", name)

    def ini(name, text):
        p = os.path.join(work, name)
        with open(p, "w") as f:
            f.write(text)
        return p

    d = os.path.join(work, "env")
    os.makedirs(d)
    run("env.txt: applied, real env wins, bad lines ignored, write", "env", d)
    # migration: [file, frame cap, model memory, dropped keys]
    both = "game.limits,game.ram_mb"
    for mb in (32, 64, 128, 256):
        run("game memory %d, no mark: dropped, still an old file" % mb, "load", ini("r%d.ini" % mb, "game.ram_mb=%d\n" % mb), "30", "80", "game.ram_mb")
    run("version 2 file, 64 MB, PS2 pools", "load", ini("b.ini", "defaults.version=2\ngame.ram_mb=64\ngame.limits=0\n"), "30", "80", both)
    run("version 5 file, 128 MB, raised pools", "load", ini("c.ini", "defaults.version=5\ngame.ram_mb=128\ngame.limits=1\n"), "0", "80", both)
    run("this version's file: dropped too", "load", ini("d.ini", "defaults.version=6\ngame.ram_mb=32\n"), "0", "80", "game.ram_mb")
    run("the old +24 dropped", "load", ini("e.ini", "defaults.version=5\ngraphics.model_memory=24\n"), "0", "80", "graphics.model_memory")
    run("+8 is a choice, kept", "load", ini("e2.ini", "defaults.version=5\ngraphics.model_memory=8\n"), "0", "8", "")
    run("+24 chosen in version 6, kept", "load", ini("e3.ini", "defaults.version=6\ngraphics.model_memory=24\n"), "0", "24", "")
    run("empty file: nothing dropped", "load", ini("f.ini", ""), "0", "80", "")
    old = "game.ram_mb=128\ngame.limits=1\ngraphics.model_memory=24\nother=1\n"
    run("commit: sa.ini.bak, lines gone, mark", "commit", ini("g.ini", old))
    run("+24 chosen after the bump sticks", "choose", ini("h.ini", old))
    # and in a second process: the file the menu wrote has the mark, +24 stays
    run("... also at the next start", "load", os.path.join(work, "h.ini"), "30", "24", "")
    # a new binding in an old file: its default key, unless another binding that clashes already has it
    run("new binding: default key", "yield", ini("k1.ini", "defaults.version=4\n"), "50")
    run("new binding: yields to a key already bound", "yield", ini("k2.ini", "controls.k_horn=50\n"), "0")
    run("new binding: on-foot only action may share", "yield", ini("k3.ini", "controls.k_crouch=50\n"), "50")
    run("new binding: the player's own line wins", "yield", ini("k4.ini", "controls.k_horn=50\ncontrols.k_submission=50\n"), "50")
    # The player's files change (the menu writes them), so what they must load as comes from their own text, not from
    # numbers written down on the day this check was made (80 / a pinned 128 then; 160 / version 4 since 2026-11-28).
    for label, parts in (
        ("copy of build/play_release/sa.ini", ("build", "play_release", "sa.ini")),
        ("copy of build/sa.ini", ("build", "sa.ini")),
    ):
        src = find_fixture(*parts)
        if src:
            copy = shutil.copy(src, os.path.join(work, os.path.basename(os.path.dirname(src)) + "_fixture.ini"))
            cap, mm, dropped = expected_load(copy)
            run("%s (cap %s, model memory %s, dropped '%s')" % (label, cap, mm, dropped), "load", copy, cap, mm, dropped)
        else:
            print("skip", label, "(not on this machine)")
    shutil.rmtree(work, ignore_errors=True)
    print("%d runs, %d failed" % (runs, len(failed)))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
