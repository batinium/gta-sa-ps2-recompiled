#!/usr/bin/env python3
"""The one command for the final state before a release. It refuses (exit 1) and says why; it never uploads, pushes or tags.

    python3 tools/release_check.py [--launcher PATH] [--apk PATH] [--pack PATH] [--notes RELEASE_NOTES.md]
                                   [--manual build/release_manual.json] [--out build/release_check.json]
    python3 tools/release_check.py --manual-template     the file a person fills in (a program never does)

It runs every check (it does not stop at the first) and REFUSES when:
  * the working tree is not clean (modified or untracked files);
  * the game, or the launcher / APK / pack it is given, was not built from this tree (tools/freshness.py: the stamp next to the
    binary; a binary without a stamp counts as stale);
  * the game, the APK or the Mac launcher's source does not hold the races (examples/mods/multiplayer-race) and the other multiplayer modes
    (modes/): they are part of the game;
  * the generated code is out of date (tools/recompile.py why_recompile);
  * any merge gate failed, timed out or was skipped (tools/run_gates.py --set merge; no skip is accepted here);
  * a live check (LIVE_CHECKS: hidden game runs, each with a timeout) failed, timed out or did not run;
  * VERSION, NEWS and the release notes (--notes: first line "New in X.Y.Z: <the NEWS sentence>", and "APK: X.Y.Z" with an APK)
    disagree.
A launcher / APK / pack that is not given is recorded "NOT RUN (not given)": a release without that part. A check that did not
run is NEVER a pass.

build/release_check.json: commit, date, machine, version, the verdict, every check with passed / failed / NOT RUN and the reason,
and the things only a person can test (HUMAN_ONLY: Windows Vulkan and DirectX, a phone, a Steam Deck, a real achievements
account). Each needs a tester name and a date typed by that person into the manual file; a missing one is "not tested". This
does not make the release refuse: it is shown, and it is the person's duty.
"""
import argparse
import datetime
import glob
import json
import os
import platform
import re
import shlex
import subprocess
import sys
import time
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import freshness  # noqa: E402
import run_gates  # noqa: E402

ROOT = freshness.ROOT
RACES_SOURCE = "examples/mods/multiplayer-race"

# the live checks: hidden game runs. name, command ({py}), timeout in seconds. They get SA_FRESH_STRICT=1 (a stale binary stops them).
LIVE_CHECKS = [
    ("trainer_switch", "{py} tools/trainer_switch_check.py --exe {exe} --iso {iso} --data {data}", 900),
    ("edge", "{py} tools/edge_check.py --exe {exe} --iso {iso} --data {data}", 900),
]
# only when a launcher is given: its whole flow with the real launcher binary
LIVE_WITH_LAUNCHER = [("pack_status_launcher", "{py} tools/pack_status_check.py {launcher}", 300)]

# what only a person can test: key, label
HUMAN_ONLY = [
    ("windows_vulkan", "Windows, Vulkan renderer (and DLSS)"),
    ("windows_directx", "Windows, Direct3D 11"),
    ("phone", "a real phone (Android or iPhone)"),
    ("steam_deck", "Steam Deck"),
    ("achievements_account", "a real achievements account (Steam / Game Center / Play Games)"),
]

PASS, FAIL, NOT_RUN = "passed", "failed", "NOT RUN"


class Report:
    def __init__(self):
        self.checks = []

    def add(self, name, status, reason="", **extra):
        self.checks.append(dict(name=name, status=status, reason=reason, **extra))
        print("  %-8s %-28s %s" % ("ok" if status == PASS else status.upper() if status == FAIL else "NOT RUN", name, reason))

    def refused(self):
        return [c for c in self.checks if c["status"] != PASS and not c.get("optional")]


def git(root, *args):
    r = subprocess.run(["git", "-C", root] + list(args), capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else None


def check_tree_clean(root, rep):
    out = git(root, "status", "--porcelain")
    if out is None:
        rep.add("tree_clean", FAIL, "not a git checkout")
    elif out:
        lines = out.splitlines()
        rep.add("tree_clean", FAIL, "%d changed / untracked file(s), first: %s" % (len(lines), lines[0].strip()))
    else:
        rep.add("tree_clean", PASS, "no change, no untracked file")


def check_binary(root, rep, kind, path, name, optional_when_absent):
    if not path and optional_when_absent:
        rep.add(name, NOT_RUN, "not given: this release has no %s (pass --%s to check it)" % (kind, kind), optional=True)
        return None
    r = freshness.check(kind, path, root)
    rep.add(name, PASS if r["status"] == "current" else FAIL, r["detail"], path=r.get("path"))
    return r


def race_lines(root):
    """One line of each Lua file of the races and the other multiplayer modes that are part of the game: what every package must hold."""
    files = glob.glob(os.path.join(root, *RACES_SOURCE.split("/"), "scripts", "*.lua")) + glob.glob(os.path.join(root, "modes", "lib", "*.lua"))
    files += [os.path.join(root, "src", "core", "net", "rules", n + ".lua") for n in ("race", "fight", "track", "way", "calm") if os.path.isfile(os.path.join(root, "src", "core", "net", "rules", n + ".lua"))]
    files += [p for p in glob.glob(os.path.join(root, "modes", "*", "scripts", "**", "*.lua"), recursive=True) if not p.startswith(os.path.join(root, "modes", "template"))]
    out = {}
    for path in sorted(files):
        with open(path, "rb") as f:
            out[os.path.relpath(path, root).replace(os.sep, "/")] = max(f.read().splitlines(), key=len)
    return out


def check_races(root, rep, what, path):
    """The races are in the program itself (game, app), and their files in the source that the launcher builds the game from."""
    name, lines = "races_in_" + what, race_lines(root)
    if not path:
        return
    missing = set(lines)
    if os.path.isdir(path):  # the Mac launcher: GTASALauncher.app
        source = os.path.join(path, "Contents", "Resources", "source")
        if not os.path.isdir(source):
            return rep.add(name, NOT_RUN, "the launcher holds no source (built without --bundle-source)", optional=True)
        missing -= {n for n in lines if os.path.isfile(os.path.join(source, *n.split("/")))}
    else:
        try:
            if zipfile.is_zipfile(path):
                with zipfile.ZipFile(path) as z:
                    parts = [z.read(n) for n in z.namelist() if n.endswith(".so") or n.endswith("/sa")]
            else:
                with open(path, "rb") as f:
                    parts = [f.read()]
        except (OSError, zipfile.BadZipFile) as e:
            return rep.add(name, FAIL, "cannot read %s (%s)" % (path, e))
        missing -= {n for n, line in lines.items() if any(line in p for p in parts)}
    if not lines:
        rep.add(name, FAIL, "%s is missing" % RACES_SOURCE)
    elif missing:
        rep.add(name, FAIL, "not in it: " + ", ".join(sorted(missing)))
    else:
        rep.add(name, PASS, "all %d files of the races and modes" % len(lines))


def check_pack(root, rep, path):
    if not path:
        rep.add("pack_fresh", NOT_RUN, "not given: no pack is checked (pass --pack)", optional=True)
        return
    try:
        with zipfile.ZipFile(path) as z:
            info = json.loads(z.read("pack.json"))
    except (OSError, ValueError, KeyError, zipfile.BadZipFile) as e:
        rep.add("pack_fresh", FAIL, "%s: cannot read pack.json (%s)" % (path, e))
        return
    head = freshness.head_commit(root)
    if info.get("commit") == head and head:
        rep.add("pack_fresh", PASS, "the pack was built at HEAD %s" % head[:10])
        return
    try:
        import recompile
        gen = (recompile.read_stamp(recompile.generated_root("sa")) or {}).get("inputs", "")
    except Exception:
        gen = ""
    version = ""
    if os.path.isfile(os.path.join(root, "VERSION")):
        with open(os.path.join(root, "VERSION"), encoding="utf-8") as f:
            version = f.read().strip()
    if info.get("generated_inputs") and info.get("generated_inputs") == gen and info.get("version") == version:
        rep.add("pack_fresh", PASS, "the pack was built at %s (HEAD %s) from the same recompiled code and version" % ((info.get("commit") or "?")[:10], head[:10]))
    else:
        rep.add("pack_fresh", FAIL, "the pack was built at %s, not from HEAD %s (and its recompiled code / version differ or are unknown): make it again"
                % ((info.get("commit") or "?")[:10], head[:10]))


def check_generated(root, rep):
    try:
        import recompile
        why = recompile.why_recompile("sa")
    except Exception as e:
        rep.add("generated_code", NOT_RUN, "could not ask recompile.py (%s)" % e)
        return
    rep.add("generated_code", PASS if not why else FAIL, "the generated code is current" if not why else "stale generated code: " + why)


def check_gates(root, rep, gates=None):
    out = []
    rc, results = run_gates.run_all(root, "merge", None, gates=gates, only="", skip="", allow="", out=out.append)
    for r in results:
        ok = r["status"] == "ok"
        rep.add("gate:" + r["name"], PASS if ok else (NOT_RUN if r["status"].lower().startswith("skip") else FAIL),
                (r["reason"] or "")[:150], command=r.get("command"), rc=r.get("rc"), secs=r.get("secs"))
    return rc


def check_live(root, rep, launcher, live=None, *, game=None, iso=None, data=None):
    py = sys.executable or "python3"
    env = dict(os.environ, SA_FRESH_STRICT="1", PS2X_HIDDEN="1", PS2X_AUDIO_SIM="1")
    todo = list(live if live is not None else LIVE_CHECKS)
    if launcher:
        todo += LIVE_WITH_LAUNCHER
    if any("{iso}" in c or "{data}" in c for _, c, _ in todo):
        import toolchain as tc
        if not iso:
            try:
                iso = tc.find_iso()
            except SystemExit:
                iso = None
        data = data or tc.PATHS["data"]
    quote = (lambda s: subprocess.list2cmdline([s])) if os.name == "nt" else shlex.quote
    values = {k: quote(os.path.abspath(v)) if v else "" for k, v in
              (("exe", game), ("iso", iso), ("data", data), ("launcher", launcher))}
    values["py"] = quote(py)
    for name, cmd, timeout in todo:
        missing = [k for k, v in (("exe", game), ("iso", iso), ("data", data)) if "{" + k + "}" in cmd
                   and (not v or not (os.path.isdir(v) if k == "data" else os.path.isfile(v)))]
        if missing:
            rep.add("live:" + name, NOT_RUN, "missing live input: " + ", ".join("--" + ("game" if k == "exe" else k) for k in missing))
            continue
        cmd = cmd.format(**values)
        start = time.time()
        try:
            p = subprocess.Popen(cmd, shell=True, cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env, start_new_session=True)
            try:
                out, err = p.communicate(timeout=timeout)
            except subprocess.TimeoutExpired:
                run_gates.stop_all(p)  # the shell AND what it started: a grandchild that keeps the pipes open would hold this up (Windows)
                p.communicate()
                raise
            rc, tail = p.returncode, ((out + err).strip().splitlines() or [""])[-1][:140]
            secs = int(time.time() - start)
            rep.add("live:" + name, PASS if rc == 0 else FAIL, ("exit 0, " + tail) if rc == 0 else "exit %d: %s" % (rc, tail),
                    command=cmd, rc=rc, secs=secs)
        except subprocess.TimeoutExpired:
            rep.add("live:" + name, FAIL, "TIMEOUT after %ds (no answer is a failure)" % timeout, command=cmd, rc=None, secs=timeout)
        except OSError as e:
            rep.add("live:" + name, NOT_RUN, "did not start: %s" % e, command=cmd)


def check_versions(root, rep, notes):
    def read(n):
        try:
            with open(os.path.join(root, n), encoding="utf-8") as f:
                return f.read()
        except OSError:
            return None
    version = (read("VERSION") or "").strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        rep.add("version_lines", FAIL, "VERSION is %r, not X.Y.Z" % version)
        return version
    news = [ln for ln in (read("NEWS") or "").splitlines() if ln.strip()]
    m = re.match(r"(\d+\.\d+\.\d+): (.{8,130})$", news[0].strip()) if news else None
    if not m or m.group(1) != version:
        rep.add("version_lines", FAIL, "NEWS first line %r is not '%s: <sentence of 8 to 130 characters>'" % (news[0] if news else "", version))
        return version
    sentence = m.group(2)
    if not notes:
        rep.add("version_lines", NOT_RUN, "no release notes given (--notes FILE): VERSION and NEWS agree (%s), the notes are not compared" % version)
        return version
    text = None
    try:
        with open(notes, encoding="utf-8") as f:
            text = f.read()
    except OSError as e:
        rep.add("version_lines", FAIL, "cannot read the release notes: %s" % e)
        return version
    first = next((ln.strip() for ln in text.splitlines() if ln.strip()), "")
    want = "New in %s: %s" % (version, sentence)
    if first != want:
        rep.add("version_lines", FAIL, "the notes' first line is %r, NEWS says %r" % (first[:80], want[:80]))
        return version
    apk_lines = [re.sub(r"[*`\-\s]", "", ln) for ln in text.splitlines() if re.match(r"^[\s\-*`]*APK\s*:", ln, re.I)]
    rep.add("version_lines", PASS, "VERSION, NEWS and the notes agree on %s%s" % (version, "; the notes carry %s" % apk_lines[0] if apk_lines else ""))
    return version


def check_apk_line(root, rep, apk, notes, version):
    if not apk or not notes:
        return
    try:
        with open(notes, encoding="utf-8") as f:
            text = f.read()
    except OSError:
        return
    m = re.search(r"^[\s\-*`]*APK\s*:\s*`?(\d+\.\d+\.\d+)", text, re.I | re.M)
    if not m:
        rep.add("apk_line", FAIL, "an APK is attached but the notes have no line 'APK: X.Y.Z' (docs/RELEASING.md)")
    elif m.group(1) != version:
        rep.add("apk_line", FAIL, "the notes say APK: %s, VERSION is %s" % (m.group(1), version))
    else:
        rep.add("apk_line", PASS, "APK: %s in the notes" % version)


def human_part(path):
    """What a person typed. -> [{name, label, status, tester, date, note}]; a program never writes the file."""
    data = {}
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError):
        data = {}
    today = datetime.date.today().isoformat()
    out = []
    for key, label in HUMAN_ONLY:
        e = data.get(key) or {}
        tester, date = str(e.get("tester", "")).strip(), str(e.get("date", "")).strip()
        ok = len(tester) >= 2 and re.fullmatch(r"\d{4}-\d{2}-\d{2}", date) and date <= today
        out.append({"name": key, "label": label, "status": "tested" if ok else "not tested",
                    "tester": tester if ok else "", "date": date if ok else "", "note": str(e.get("note", "")) if ok else ""})
    return out


MANUAL_TEMPLATE = {k: {"tester": "", "date": "YYYY-MM-DD", "note": ""} for k, _ in HUMAN_ONLY}


def run(root, a, gates=None, live=None, generated=None):
    rep = Report()
    print("release_check: %s at %s" % (root, (freshness.head_commit(root) or "?")[:10]))
    check_tree_clean(root, rep)
    game = check_binary(root, rep, "game", a.game, "game_fresh", False)
    check_binary(root, rep, "launcher", a.launcher, "launcher_fresh", True)
    check_binary(root, rep, "apk", a.apk, "apk_fresh", True)
    check_pack(root, rep, a.pack)
    check_races(root, rep, "game", game and game.get("path"))
    check_races(root, rep, "apk", a.apk)
    check_races(root, rep, "launcher", a.launcher if a.launcher and os.path.isdir(a.launcher) else None)
    (generated or check_generated)(root, rep)
    check_gates(root, rep, gates)
    version = check_versions(root, rep, a.notes)
    check_apk_line(root, rep, a.apk, a.notes, version)
    if game and game["status"] == "current":
        check_live(root, rep, a.launcher, live, game=game.get("path"), iso=getattr(a, "iso", None), data=getattr(a, "data", None))
    else:
        for name, _c, _t in (live if live is not None else LIVE_CHECKS):
            rep.add("live:" + name, NOT_RUN, "the game is missing or not built from this tree: nothing to run")
    human = human_part(a.manual)
    bad = rep.refused()
    out = {"commit": freshness.head_commit(root), "date": datetime.datetime.now().isoformat(timespec="seconds"),
           "machine": {"node": platform.node(), "system": platform.platform(), "python": platform.python_version()},
           "version": version, "verdict": "REFUSED" if bad else "READY (machine checks)",
           "checks": rep.checks, "human_only": human,
           "note": "A person types the tester's name and date into the manual file; a program never does. NOT RUN is never a pass."}
    os.makedirs(os.path.dirname(a.out) or ".", exist_ok=True)
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1)
    print()
    for h in human:
        print("  %-12s %-52s %s" % (h["status"].upper() if h["status"] != "tested" else "tested", h["label"],
                                    ("%s on %s" % (h["tester"], h["date"])) if h["status"] == "tested" else "(a person types name + date into %s)" % a.manual))
    if bad:
        print("\nrelease_check: REFUSED: %d check(s) not passed: %s\nNo release step may start. Report: %s"
              % (len(bad), ", ".join(c["name"] for c in bad), a.out))
        return 1
    n = sum(1 for h in human if h["status"] != "tested")
    print("\nrelease_check: machine checks passed at %s. %d of %d things only a person can test are NOT TESTED. Report: %s"
          % ((out["commit"] or "?")[:10], n, len(human), a.out))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--root", default=ROOT)
    ap.add_argument("--game", help="the game binary (default: build/sa)")
    ap.add_argument("--iso", help="disc image for live checks (default: the build's configured disc)")
    ap.add_argument("--data", help="game data folder for live checks (default: the configured data folder)")
    ap.add_argument("--launcher")
    ap.add_argument("--apk")
    ap.add_argument("--pack")
    ap.add_argument("--notes", help="the release notes file")
    ap.add_argument("--manual", help="what the people typed (default build/release_manual.json)")
    ap.add_argument("--out", help="default build/release_check.json")
    ap.add_argument("--manual-template", action="store_true")
    a = ap.parse_args(argv)
    if a.manual_template:
        print(json.dumps(MANUAL_TEMPLATE, indent=1))
        return 0
    build = os.path.join(a.root, "build")
    if a.root == ROOT:
        import toolchain as tc
        build = tc.BUILD
    a.manual = a.manual or os.path.join(build, "release_manual.json")
    a.out = a.out or os.path.join(build, "release_check.json")
    return run(os.path.abspath(a.root), a)


if __name__ == "__main__":
    sys.exit(main())
