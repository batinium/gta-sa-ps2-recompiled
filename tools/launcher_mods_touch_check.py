#!/usr/bin/env python3
"""The phone's Mods page, driven by a scripted finger, with the results read from the disk.

Runs GTASALauncher hidden (--screenshot, never a window) with --caps mobile --touch and a scratch SA_MODS_DIR holding two
small made-up mods (zips written here: no real mod, no game file). Each run is one finger script on the real UI thread
path (button -> App::startModsCommand -> model/mods_native.cpp on its thread -> the list again). Where to tap comes from a
run without a tap first (--hits: the widgets by label, tools/launcher_hits.py), so the check follows the page's layout;
the data home and HOME are scratch folders too (the player's own are never read):

  * "Install all" installs the inbox: both mods are folders in the mods folder, the inbox is empty
  * the switch of the first row turns it off: modmanager.ini says so
  * a folder over 2 GB: the question first, installed after "Install anyway"
  * a mod's page, then Remove twice (the first press asks): the folder moves to mods-removed beside the mods folder

Usage:  python3 tools/launcher_mods_touch_check.py [path/to/GTASALauncher]
Exit code 0 when everything holds. Everything happens in a temporary folder (SA_KEEP_SCRATCH=1 keeps it after a failure).
"""
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402  Checks: the ok / FAIL lines
import launcher_hits as lh  # noqa: E402

EXE = lh.launcher_exe()
check = gamectl.Checks()
failures = check.fails


def run(work, mods, name, script, wait, **extra):
    """One launcher run on the phone's Mods page; the widgets of its last frame (launcher_hits)."""
    env = lh.scratch_env(os.path.join(work, "env"), SA_MODS_DIR=mods, **extra)
    hits = os.path.join(work, name + ".hits")
    cmd = [EXE, "--caps", "mobile", "--touch", "--screenshot", os.path.join(work, name + ".png"), "--screen", "mods",
           "--viewport", "390x844", "--safe-area", "47,0,34,0", "--wait", str(wait), "--hits", hits]
    if script:
        cmd += ["--touch-script", script]
    r = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=180, cwd=work)
    if r.returncode != 0:
        failures.append(f"{name}: the launcher failed ({r.returncode}): {r.stderr.strip()[:200]}")
        return []
    return lh.read_hits(hits) if os.path.isfile(hits) else []


def tap_on(hits, step, label, t, nth=0):
    """A tap on the nth widget labelled `label` of `hits` (a failure, and no tap, when the page has none)."""
    h = lh.find_hit(hits, label, nth=nth)
    check(h is not None, f"{step}: the page shows {label!r}" + (f" #{nth + 1}" if nth else ""))
    return lh.tap(*lh.center(h), t) if h else ""


def main():
    if not os.path.isfile(EXE):
        print("no launcher at", EXE, "(python3 tools/build.py --launcher)")
        return 2
    work = tempfile.mkdtemp(prefix="sa_mods_touch_")
    mods = os.path.join(work, "mods")
    inbox = os.path.join(mods, "_install")
    os.makedirs(inbox)
    for name in ("Alpha Car", "Beta Car"):
        with zipfile.ZipFile(os.path.join(inbox, name + ".zip"), "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr(name + "/car.dff", name * 200)
            z.writestr(name + "/car.txd", name * 100)
    try:
        # each step: a look at the page as it is (no tap), then the run that taps where the button is now
        script = tap_on(run(work, mods, "install-look", "", 1.5), "install", "Install all", 0.6)
        if script:
            run(work, mods, "install", script, 3)
        check(all(os.path.isfile(os.path.join(mods, m, "car.dff")) for m in ("Alpha Car", "Beta Car")), "install: both mods are in the mods folder")
        check(not any(f.endswith(".zip") for f in os.listdir(inbox)), "install: the inbox is empty")

        script = tap_on(run(work, mods, "toggle-look", "", 1.5), "toggle", "#on", 0.6)  # the first row's switch
        if script:
            run(work, mods, "toggle", script, 2.5)
        ini = os.path.join(mods, "modmanager.ini")
        text = open(ini).read() if os.path.isfile(ini) else ""
        check("Alpha Car=0" in text and "Beta Car" not in text.split("[priority]")[0], "toggle: the first mod is off in modmanager.ini")

        # the second row's page (the list scrolled up first: on a phone it is below the fold), then Remove (asks, then does)
        scroll = lh.drag_script((195, 600), (195, 250), 0.3)
        row = tap_on(run(work, mods, "remove-look1", scroll, 1.5), "remove", "#row", 1.5, nth=1)
        first = tap_on(run(work, mods, "remove-look2", lh.join(scroll, row), 2.2), "remove", "Remove", 2.2) if row else ""
        again = tap_on(run(work, mods, "remove-look3", lh.join(scroll, row, first), 2.8), "remove", "Really remove it?", 2.8) if first else ""
        if again:
            run(work, mods, "remove", lh.join(scroll, row, first, again), 4)
        removed = os.path.join(work, "mods-removed")
        check(not os.path.isdir(os.path.join(mods, "Beta Car")) and os.path.isdir(os.path.join(mods, "Alpha Car")),
              "remove: the second mod left the mods folder, the first stayed")
        check(os.path.isdir(removed) and any("Beta Car" in n for n in os.listdir(removed)), "remove: it is in mods-removed")

        # an unpacked folder over the size limit: a question, nothing installed before the yes (a sparse file: no disk space used)
        big = os.path.join(inbox, "Big Pack")
        os.makedirs(big)
        with open(os.path.join(big, "pack.img"), "wb") as f:
            f.write(b"VER2" + bytes(4))
            f.truncate(5 << 29)
        with open(os.path.join(big, "car.dff"), "wb") as f:
            f.write(b"car" * 100)
        ask = tap_on(run(work, mods, "big-look", "", 1.5), "big", "Install all", 0.6)
        hits = run(work, mods, "big-ask", ask, 5) if ask else []
        check(not os.path.isdir(os.path.join(mods, "Big Pack")), "big: nothing is installed before the yes")
        check(lh.find_hit(hits, "Not now") is not None, "big: the question has a no")
        yes = tap_on(hits, "big", "Install anyway", 5)
        if yes:
            run(work, mods, "big-yes", lh.join(ask, yes), 9)
        check(os.path.isfile(os.path.join(mods, "Big Pack", "pack.img")), "big: installed after the yes")

        # a picked .rar: it waits in the inbox and a dialog says a .zip always works
        rar = os.path.join(work, "Some Mod.rar")
        with open(rar, "wb") as f:
            f.write(b"Rar!" + b"x" * 200)
        # a phone runs no unpacker; this computer build would, and the picture does not wait for it
        pick = {"SA_LAUNCHER_PICK_FILE": rar, "SA_MODS_EXTERNAL": "0"}
        more = tap_on(run(work, mods, "rar-look1", "", 1.5), "rar", "#mods-more", 0.6)
        files = tap_on(run(work, mods, "rar-look2", more, 1.5), "rar", "Install files...", 1.4) if more else ""
        hits = run(work, mods, "rar-dialog", lh.join(more, files), 3.5, **pick) if files else []
        check(os.path.isfile(os.path.join(inbox, "Some Mod.rar")), "rar: it waits in the inbox")
        check(lh.find_hit(hits, "Got it") is not None or lh.find_hit(hits, "Got it##dialog") is not None, "rar: the dialog is up")
    finally:
        if failures and os.environ.get("SA_KEEP_SCRATCH"):
            print("pictures and hit lists kept in", work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("FAILED" if failures else "all ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
