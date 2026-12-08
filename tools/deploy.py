#!/usr/bin/env python3
"""Put a finished desktop build (an LTO folder such as build/final_lto4) into build/play_release.

    python3 tools/deploy.py build/final_lto4                 copy it in
    python3 tools/deploy.py build/final_lto4 --dry-run       say what would happen, change nothing
    python3 tools/deploy.py SRC --dest DIR                   another destination (default: build/play_release)

What it does, in this order:
  1. checks: SRC has `sa` and `build_info.json` (with an inputs_hash), DEST exists, and no process runs a game from DEST;
  2. keeps the files it replaces as `sa_play.prev_<stamp>`, `sa.prev_<stamp>` and `build_info.json.prev_<stamp>`
     (stamp = YYMMDD-HHMM, the same style as the earlier ones);
  3. copies SRC/sa to DEST/sa_play and DEST/sa and SRC/build_info.json to DEST/build_info.json, each through a temporary
     file and an atomic rename, then checks the SHA-256 of the copies. build_info.json is ALWAYS copied: it carries the
     inputs_hash that tools/doctor.py compares with the source, so a deployed binary with an old build_info.json would
     be reported stale (or current by mistake).
  4. LAUNCHER TARGETS: the launcher does not run DEST. It runs the exe named in build/launcher_state.json (build.exe, e.g.
     `build/sa`) and, if it exists, DEST/launcher_state.json. Every such exe that is not already DEST/sa or DEST/sa_play is
     updated too (exe + the build_info.json next to it, with .prev_<stamp> copies). Before and after, the exe path and its
     sha1 are printed, and the run ends with "launcher will run commit X" only if every launcher exe is byte-identical to
     the deployed build (otherwise it prints DEPLOY INCOMPLETE and exits 1). Without this, an old build kept running while
     the deploy looked fine (2026-11-26).
It also says whether SRC's inputs_hash matches the source tree now. Settings, data, mods and logs in DEST are not touched.
--root DIR is the repo root the launcher paths are relative to (default: this repo; for tests).
Exit code 0 = deployed (or a dry run that would work), 1 = refused or failed."""
import argparse
import json
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import filehash  # noqa: E402  hex digest of a file (tools/filehash.py)
ROOT = os.path.dirname(HERE)
BINARIES = ("sa_play", "sa")  # names in DEST; both get the same bytes (the launcher runs `sa`, play scripts `sa_play`)


def sha256(path):
    return filehash.file_hash(path)


def running_from(dest):
    """Command lines of processes whose program is a file inside dest (via ps; empty when ps is unavailable)."""
    try:
        out = subprocess.run(["ps", "-axo", "pid=,command="], capture_output=True, text=True, timeout=20).stdout
    except (OSError, subprocess.SubprocessError):
        return []
    prefixes = {os.path.abspath(dest) + os.sep, os.path.realpath(dest) + os.sep}
    found = []
    for row in out.splitlines():
        pid, _, cmd = row.strip().partition(" ")
        cmd = cmd.strip()
        if pid == str(os.getpid()) or not cmd:
            continue
        words = cmd.split(" ")[:2]  # the program, or the script an interpreter runs
        if any(w.startswith(p) for w in words for p in prefixes):
            found.append("%s %s" % (pid, cmd[:120]))
    return found


def sha1(path):
    return filehash.file_hash(path, "sha1")


def launcher_exes(root, dest):
    """Exe files the launcher runs: build.exe of <root>/build/launcher_state.json and <dest>/launcher_state.json (paths
    relative to root). Returns (list of absolute exe paths without duplicates, list of notes about unreadable state files)."""
    exes, notes = [], []
    for state in (os.path.join(root, "build", "launcher_state.json"), os.path.join(dest, "launcher_state.json")):
        if not os.path.isfile(state):
            continue
        try:
            with open(state, encoding="utf-8") as f:
                exe = (json.load(f).get("build") or {}).get("exe")
        except (OSError, ValueError) as e:
            notes.append("cannot read %s (%s)" % (state, e))
            continue
        if not exe:
            notes.append("%s names no build.exe" % state)
            continue
        path = os.path.abspath(exe if os.path.isabs(exe) else os.path.join(root, exe))
        if path not in exes:
            exes.append(path)
    return exes, notes


def extra_targets(root, dest):
    """Launcher exes that deploy would not update anyway (not DEST/sa, not DEST/sa_play)."""
    own = {os.path.realpath(os.path.join(dest, n)) for n in BINARIES}
    exes, notes = launcher_exes(root, dest)
    return [e for e in exes if os.path.realpath(e) not in own], exes, notes


def plan(src, dest, stamp, extras=()):
    """The steps as (kind, from, to): ('keep', file, file.prev_stamp) then ('copy', source file, destination file).
    extras = launcher exes outside DEST: each gets its own keep + copy of the exe and of the build_info.json next to it."""
    steps = []
    for name in BINARIES + ("build_info.json",):
        d = os.path.join(dest, name)
        if os.path.exists(d):
            steps.append(("keep", d, "%s.prev_%s" % (d, stamp)))
    steps.append(("copy", os.path.join(src, "sa"), os.path.join(dest, "sa_play")))
    steps.append(("copy", os.path.join(src, "sa"), os.path.join(dest, "sa")))
    steps.append(("copy", os.path.join(src, "build_info.json"), os.path.join(dest, "build_info.json")))
    for exe in extras:
        info = os.path.join(os.path.dirname(exe), "build_info.json")
        for d in (exe, info):
            if os.path.exists(d):
                steps.append(("keep", d, "%s.prev_%s" % (d, stamp)))
        steps.append(("copy", os.path.join(src, "sa"), exe))
        steps.append(("copy", os.path.join(src, "build_info.json"), info))
    return steps


def refusals(src, dest, stamp, extras=()):
    if not os.path.isdir(src):
        return ["source folder missing: %s" % src]
    if not os.path.isdir(dest):
        return ["destination folder missing: %s (nothing is created for you)" % dest]
    problems = []
    if os.path.realpath(src) == os.path.realpath(dest):
        problems.append("source and destination are the same folder")
    if not os.path.isfile(os.path.join(src, "sa")):
        problems.append("no game binary: %s" % os.path.join(src, "sa"))
    info_path = os.path.join(src, "build_info.json")
    try:
        with open(info_path, encoding="utf-8") as f:
            if not json.load(f).get("inputs_hash"):
                problems.append("%s has no inputs_hash (a build from before the hash: rebuild it)" % info_path)
    except (OSError, ValueError):
        problems.append("no readable build_info.json in %s" % src)
    for name in BINARIES + ("build_info.json",):
        if os.path.exists(os.path.join(dest, "%s.prev_%s" % (name, stamp))):
            problems.append("%s.prev_%s already exists (a second deploy in the same minute): wait a minute" % (name, stamp))
    for exe in extras:
        if os.path.isdir(exe):
            problems.append("launcher exe path is a folder, not a file: %s (remove the stray folder)" % exe)
        if not os.path.isdir(os.path.dirname(exe)):
            problems.append("launcher exe folder missing: %s" % os.path.dirname(exe))
        for name in (os.path.basename(exe), "build_info.json"):
            if os.path.exists(os.path.join(os.path.dirname(exe), "%s.prev_%s" % (name, stamp))):
                problems.append("%s.prev_%s already exists next to %s (second deploy in the same minute)" % (name, stamp, exe))
    busy = running_from(dest)
    if extras:
        wanted = {os.path.realpath(e) for e in extras}
        try:
            out = subprocess.run(["ps", "-axo", "pid=,command="], capture_output=True, text=True, timeout=20).stdout
        except (OSError, subprocess.SubprocessError):
            out = ""
        for row in out.splitlines():
            pid, _, cmd = row.strip().partition(" ")
            cmd = cmd.strip()
            if pid != str(os.getpid()) and cmd and any(os.path.realpath(w) in wanted for w in cmd.split(" ")[:1]):
                busy.append("%s %s" % (pid, cmd[:120]))
    if busy:
        problems.append("the game is running from %s, close it first:\n    %s" % (dest, "\n    ".join(busy)))
    return problems


def copy_atomic(src, dst):
    tmp = "%s.tmp%d" % (dst, os.getpid())
    try:
        shutil.copy2(src, tmp)
        os.replace(tmp, dst)
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("src", help="the finished build folder, e.g. build/final_lto4")
    ap.add_argument("--dest", default=os.path.join(ROOT, "build", "play_release"), help="default: build/play_release")
    ap.add_argument("--root", default=ROOT, help="repo root the launcher_state.json paths are relative to (default: this repo)")
    ap.add_argument("--dry-run", action="store_true", help="print the steps, change nothing")
    ap.add_argument("--stamp", help="stamp for the .prev_ copies (default: now, YYMMDD-HHMM)")
    a = ap.parse_args()
    src, dest = os.path.abspath(a.src), os.path.abspath(a.dest)
    stamp = a.stamp or time.strftime("%y%m%d-%H%M")

    root = os.path.abspath(a.root)
    extras, launcher_all, notes = extra_targets(root, dest)
    problems = refusals(src, dest, stamp, extras)
    if problems:
        print("deploy: refused")
        for p in problems:
            print("  - " + p)
        return 1

    with open(os.path.join(src, "build_info.json"), encoding="utf-8") as f:
        info = json.load(f)
    print("deploy%s: %s -> %s" % (" (dry run)" if a.dry_run else "", src, dest))
    print("  build: %s, commit %s, inputs_hash %s" % (info.get("opt", "?"), (info.get("source") or {}).get("commit", "?")[:8],
                                                  info["inputs_hash"][:12]))
    try:
        sys.path.insert(0, HERE)
        import toolchain as tc
        same = tc.game_inputs_hash() == info["inputs_hash"]
        print("  source tree now: " + ("same inputs_hash, the build is current" if same else
                                       "different inputs_hash, the build is older than the source (doctor will say so)"))
    except Exception as e:  # information only
        print("  source tree check skipped (%s)" % e)

    deployed_sha1 = sha1(os.path.join(src, "sa"))
    print("  deployed build sha1: %s" % deployed_sha1)
    for n in notes:
        print("  note: " + n)
    if not launcher_all:
        print("  launcher: no launcher_state.json names an exe, only %s is updated" % dest)
    for exe in launcher_all:
        print("  launcher runs: %s  sha1 before: %s%s" % (exe, sha1(exe) if os.path.isfile(exe) else "(missing)",
                                                          "" if exe in extras else "  (inside dest, updated anyway)"))
    updated = []
    for kind, f, t in plan(src, dest, stamp, extras):
        if kind == "keep":
            print("  keep   %s -> %s" % (f, os.path.basename(t)))
            if not a.dry_run:
                shutil.copy2(f, t)
        else:
            print("  copy   %s -> %s" % (os.path.relpath(f, ROOT) if f.startswith(ROOT) else f, t))
            updated.append(t)
            if not a.dry_run:
                copy_atomic(f, t)
                if sha256(f) != sha256(t):
                    print("deploy: FAILED, the copy of %s differs from the source" % os.path.basename(t))
                    return 1
    if a.dry_run:
        print("dry run: nothing changed; would update %d file(s), the launcher would run commit %s" % (
            len(updated), (info.get("source") or {}).get("commit", "?")[:8]))
        return 0
    if sys.platform == "darwin":
        r = subprocess.run(["codesign", "-v", os.path.join(dest, "sa_play")], capture_output=True, text=True)
        if r.returncode:
            print("  note: codesign -v says: %s (sign it: codesign -s - -f %s)" % (r.stderr.strip(), os.path.join(dest, "sa_play")))
    bad = [e for e in launcher_all if not os.path.isfile(e) or sha1(e) != deployed_sha1]
    for exe in launcher_all:
        print("  launcher runs: %s  sha1 after: %s" % (exe, sha1(exe) if os.path.isfile(exe) else "(missing)"))
    print("  files updated:")
    for t in updated:
        print("    " + t)
    if bad:
        print("deploy: DEPLOY INCOMPLETE, the launcher would run a different build: %s" % ", ".join(bad))
        return 1
    if launcher_all:
        print("launcher will run commit %s (%s)" % ((info.get("source") or {}).get("commit", "?")[:8], ", ".join(
            os.path.relpath(e, root) for e in launcher_all)))
    print("deployed. Check: SA_BUILD_DIR=%s python3 tools/doctor.py" % os.path.relpath(dest, ROOT))
    return 0


if __name__ == "__main__":
    sys.exit(main())
