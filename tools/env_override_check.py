#!/usr/bin/env python3
"""env.txt and the defaults.version 4 migration, desktop headless (tests/env_override/env_override_check.cpp): builds the check with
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
    for these rows only): (game.ram_mb, graphics.model_memory, dropped keys) as the check's argv strings."""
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
    dropped = ""
    ram = 256  # default
    if "game.ram_mb" in found:
        r = _atoi(found["game.ram_mb"])
        if version < 4 and r == 128:  # staleDefault 128, staleIn 4
            dropped = "game.ram_mb"
        elif r in (32, 64, 128, 256, 512):
            ram = r
    only_disc = all(k in ("defaults.version", "iso") for k in found)
    legacy_from = -1 if (not has_mark and only_disc) or version >= 4 else version
    if 0 <= legacy_from < 3 and "game.ram_mb" not in found and not dropped:  # legacyDefault 64, changedIn 3
        ram = 64
    mm = 24  # default; an explicit 0..160 is the player's choice
    if "graphics.model_memory" in found and 0 <= _atoi(found["graphics.model_memory"]) <= 160:
        mm = _atoi(found["graphics.model_memory"])
    return str(ram), str(mm), dropped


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
    # migration: [file, ram, model memory, dropped keys]
    run("stale 128 (no mark, like an old install) dropped", "load", ini("a.ini", "game.ram_mb=128\ngraphics.model_memory=80\n"), "256", "80", "game.ram_mb")
    run("stale 128 in a version 3 file dropped", "load", ini("b.ini", "defaults.version=3\ngame.ram_mb=128\n"), "256", "24", "game.ram_mb")
    run("real 512 kept", "load", ini("c.ini", "defaults.version=3\ngame.ram_mb=512\n"), "512", "24", "")
    run("real 64 kept (version 3)", "load", ini("c2.ini", "defaults.version=3\ngame.ram_mb=64\n"), "64", "24", "")
    run("128 in a version 4 file kept", "load", ini("d.ini", "defaults.version=4\ngame.ram_mb=128\n"), "128", "24", "")
    run("model_memory=80 is a choice, kept", "load", ini("e.ini", "defaults.version=3\ngraphics.model_memory=80\n"), "256", "80", "")
    run("empty file: nothing dropped", "load", ini("f.ini", ""), "256", "24", "")
    run("commit: sa.ini.bak, line gone, mark 4", "commit", ini("g.ini", "game.ram_mb=128\ngraphics.model_memory=80\nother=1\n"))
    run("128 chosen after the bump sticks", "choose", ini("h.ini", "game.ram_mb=128\ngraphics.model_memory=80\n"))
    # and in a second process: the file the menu wrote is version 4, 128 stays
    h = os.path.join(work, "h.ini")
    run("... also at the next start", "load", h, "128", "80", "")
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
            ram, mm, dropped = expected_load(copy)
            run("%s (ram %s, model memory %s, dropped '%s')" % (label, ram, mm, dropped), "load", copy, ram, mm, dropped)
        else:
            print("skip", label, "(not on this machine)")
    shutil.rmtree(work, ignore_errors=True)
    print("%d runs, %d failed" % (runs, len(failed)))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
