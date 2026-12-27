#!/usr/bin/env python3
"""The launcher's "Report a problem" panel, checked headless: no window, no phone, no game, no real user data.

A made-up data home (tests/report_panel/home: logs, a crash report, screenshots, recordings, a mods folder, a memory card, a
user called "fakeuser") is copied to a scratch folder and the launcher is pointed at it with SA_HOME. It checks:

  * `GTASALauncher --report-test PLAN.json` makes the report the panel makes, both ways: tools/report.py (a computer) and
    the C++ one (`--native-report`: what a phone makes, it has no Python), and the two zips agree on what matters:
      - MANIFEST.txt lists every file; the newest 3 run logs and newest 5 task logs, the crash report, the ticked screenshots,
        the chosen recording, the notes (notes.txt), the device, the settings and the mods' names are in it
      - the user name, the home folder, the disc's path, the e-mail address, device ids, tokens and passwords are in none
        of the texts; sa.ini has no iso= line
      - the groups left out are not in it; the memory card is in it only when asked; "share the recording separately" keeps
        the recording out of the zip
  * the short summary has the version, OS, device, GPU and driver and the last error, and no names
  * the issue page URL is the project's (https://github.com/...) and nothing else
  * the panel draws (hidden screenshots) in English and German at 900x600, 1100x700 and, with --caps mobile --touch, 390x844
    and 844x390, in its states (fresh, made, notes, ticked); the states and the languages look different
  * with --baseline PATH (a launcher built from the commit before, placed under the repository (build/base/GTASALauncher.app) so it finds the same tools, 1000 px wide: wider windows print the git commit in the title
    bar): the desktop pages that are not about reports draw the same bytes

Usage:  python3 tools/launcher_report_check.py [path/to/GTASALauncher] [--keep DIR] [--baseline PATH]
Exit code 0 when everything holds. Nothing is installed, nothing is uploaded, no window opens (--report-test / --screenshot).
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests", "report_panel"))
import make_fixture  # noqa: E402

failures = []
USER = "fakeuser"
SECRETS = [USER, "EMULATOR5554SERIAL", "hunter2", "abcdef123456", "mailbox.test", "/Users/", "gta-sa.iso",
           "FAKE0TOKEN7c1d0e", "fake-pass-9f3k-not-real", "FakePlayer"]  # + the made-up RetroAchievements token, password and user (tests/report_panel/make_fixture.py plants them)


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


def find_launcher(arg):
    if arg and os.path.isfile(arg):
        return arg
    for p in (os.path.join(ROOT, "GTASALauncher.app", "Contents", "MacOS", "GTASALauncher"),
              os.path.join(ROOT, "GTASALauncher"), os.path.join(ROOT, "GTASALauncher.exe")):
        if os.path.isfile(p):
            return p
    return None


class Scratch:
    def __init__(self):
        self.dir = tempfile.mkdtemp(prefix="sa_report_")
        self.fakehome = os.path.join(self.dir, "fakehome")
        os.makedirs(self.fakehome)

    def home(self, name):
        """A fresh copy of the fixture data home."""
        path = os.path.join(self.dir, name)
        make_fixture.build(path)
        for log in os.listdir(os.path.join(path, "logs")):  # where the mods folder is: the line report.py's mod list is found by
            if log.endswith(".log"):
                full = os.path.join(path, "logs", log)
                with open(full, encoding="utf-8") as f:
                    text = f.read()
                with open(full, "w", encoding="utf-8") as f:
                    f.write(text.replace("@MODS@", os.path.join(path, "data", "mods")))
        make_fixture.apply_times(path)  # (the rewrite above touched the logs)
        return path

    def env(self, home, **extra):
        env = dict(os.environ, HOME=self.fakehome, USER=USER, LOGNAME=USER, SA_HOME=home, TZ="UTC", SA_LANG="en",
                   PYTHONDONTWRITEBYTECODE="1", SA_UPDATE_CHECK="0")
        env.pop("SA_BUILD_DIR", None)
        env.pop("SA_DATA_DIR", None)
        env.update(extra)
        return env


def run_report(exe, sc, home, plan, native, tag):
    plan_file = os.path.join(sc.dir, "plan-%s.json" % tag)
    with open(plan_file, "w") as f:
        json.dump(plan, f)
    cmd = [exe, "--report-test", plan_file] + (["--native-report"] if native else [])
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=600, env=sc.env(home))
    out = {"stdout": r.stdout, "stderr": r.stderr, "rc": r.returncode}
    for line in r.stdout.splitlines():
        if line.startswith("report-result: "):
            out["result"] = json.loads(line.split(": ", 1)[1])
            out["path"] = out["result"]["path"]
        elif line.startswith("report-path: "):
            out["path"] = line.split(": ", 1)[1].strip()
        elif line.startswith("summary: "):
            out["summary"] = line.split(": ", 1)[1]
        elif line.startswith("issue-url: "):
            out["issue"] = line.split(": ", 1)[1]
    return out


def zip_files(path):
    with zipfile.ZipFile(path) as z:
        return {n: z.read(n) for n in z.namelist()}


def texts_of(files):
    return {n: d.decode("utf-8", "replace") for n, d in files.items() if not n.endswith((".png", ".mp4", ".b"))}


def common_checks(label, files, shots, rec):
    names = set(files)
    manifest = files.get("MANIFEST.txt", b"").decode("utf-8", "replace")
    check("MANIFEST.txt" in names, "%s: MANIFEST.txt is in the zip" % label)
    missing = [n for n in names if n != "MANIFEST.txt" and n not in manifest]
    check(not missing, "%s: MANIFEST.txt lists every file %s" % (label, missing[:3]))
    logs = sorted(n for n in names if n.startswith("logs/game-"))
    check(logs == ["logs/game-20261123-100000.log", "logs/game-20261124-131544.log", "logs/game-20261124-135002.log"],
          "%s: the newest 3 run logs are in, the 4th is not (%s)" % (label, logs))
    tasks = [n for n in names if n.startswith("logs/launcher/")]
    check(len(tasks) == 5 and not any("120000" in n for n in tasks), "%s: the newest 5 of 6 task logs are in (%d)" % (label, len(tasks)))
    check(any(n.endswith("crash.txt") for n in names) and any(n.endswith("state.txt") for n in names), "%s: the newest crash report is in" % label)
    check("sa.ini" in names and "launcher.ini" in names, "%s: the settings are in" % label)
    check(not any(l.lower().startswith("iso") for l in texts_of(files)["sa.ini"].splitlines()), "%s: sa.ini has no iso= line" % label)
    check(any(n.endswith("device.json") for n in names), "%s: device info is in" % label)
    check("notes.txt" in names and "car had no wheels" in texts_of(files)["notes.txt"], "%s: the notes are in as notes.txt" % label)
    for s in shots:
        check("screenshots/" + s in names, "%s: screenshot %s is in" % (label, s))
    check(not any(n.startswith("screenshots/") and n[12:] not in shots for n in names), "%s: only the ticked screenshots are in" % label)
    if rec:
        check("recordings/" + rec in names, "%s: the chosen recording is in" % label)
    check(not any(n.startswith("your-memory-card/") for n in names), "%s: no saves unless asked" % label)
    leaks = [(n, s) for n, t in texts_of(files).items() for s in SECRETS if s in t and n != "notes.txt"]
    check(not leaks, "%s: no user name, home, e-mail, disc path, device id, token or password in any text %s" % (label, leaks[:3]))
    notes = texts_of(files).get("notes.txt", "")
    check(USER not in notes and "mailbox.test" not in notes and "<email>" in notes, "%s: the notes are scrubbed too (a name typed there)" % label)
    check("<user>" in "".join(texts_of(files).values()), "%s: the user name became <user>" % label)


def png_hash(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def main():
    args = sys.argv[1:]
    keep = baseline = None
    for flag in ("--keep", "--baseline"):
        if flag in args:
            i = args.index(flag)
            val = args[i + 1]
            del args[i:i + 2]
            if flag == "--keep":
                keep = val
            else:
                baseline = val
    exe = find_launcher(args[0] if args else None)
    if not exe:
        print("no launcher (python3 tools/build.py --launcher)")
        return 2
    sc = Scratch()
    notes = "After the mission at /Users/%s/gta the car had no wheels. Mail jane.doe@mailbox.test" % USER
    plan = {"screenshots": ["sa_20261124-134901.png", "sa_20261124-133000.png"], "recording": "sa_20261124-134000.mp4", "notes": notes}

    # ---- both ways of making the report ----
    results = {}
    for native in (False, True):
        label = "C++ report (a phone)" if native else "tools/report.py (a computer)"
        home = sc.home("home-native" if native else "home-python")
        r = run_report(exe, sc, home, plan, native, "native" if native else "python")
        results[native] = r
        check(r["rc"] == 0 and r.get("path") and os.path.isfile(r["path"]), "%s: the report is made (rc %s) %s" % (label, r["rc"], r["stderr"].strip()[:200]))
        if not r.get("path") or not os.path.isfile(r["path"]):
            continue
        files = zip_files(r["path"])
        common_checks(label, files, ["sa_20261124-134901.png", "sa_20261124-133000.png"], "sa_20261124-134000.mp4")
        modtexts = "".join(t for n, t in texts_of(files).items() if n.startswith("mods"))
        check("Franklin" in modtexts or "franklin.dff" in modtexts, "%s: the mods are listed by name" % label)
        check(all(b"not a model" not in d for d in files.values()), "%s: no mod file contents" % label)
        check(r["path"].startswith(home), "%s: written under the data home's reports folder" % label)

    # ---- groups left out ----
    off = {"game_logs": False, "task_logs": False, "crash": False, "device": False, "settings": False, "mods": False}
    for native in (False, True):
        label = "C++" if native else "python"
        home = sc.home("home-off-" + label)
        r = run_report(exe, sc, home, off, native, "off-" + label)
        files = zip_files(r["path"]) if r.get("path") and os.path.isfile(r["path"]) else {}
        extra = [n for n in files if n not in ("MANIFEST.txt", "source.json")]
        check(bool(files) and not extra, "%s: with everything unticked only the manifest is in (%s)" % (label, extra[:4]))

    # ---- saves, and the recording by itself ----
    for native in (False, True):
        label = "C++" if native else "python"
        home = sc.home("home-saves-" + label)
        r = run_report(exe, sc, home, dict(off, saves=True), native, "saves-" + label)
        files = zip_files(r["path"]) if r.get("path") else {}
        check(any(n == "your-memory-card/GTASAsf1.b" for n in files), "%s: the memory card is in when asked" % label)
        home = sc.home("home-apart-" + label)
        r = run_report(exe, sc, home, dict(off, recording="sa_20261124-134000.mp4", recording_separate=True), native, "apart-" + label)
        files = zip_files(r["path"]) if r.get("path") else {}
        check(bool(files) and not any(n.startswith("recordings/") for n in files), "%s: 'share it separately' keeps the recording out of the zip" % label)
        if native:
            check(bool(r.get("result", {}).get("separate")), "%s: and names it as a file to share next to the zip" % label)

    # ---- the summary and the issue page ----
    s = results[True].get("summary", "")
    # A player can update the launcher before rebuilding the installed game. The fixture
    # intentionally carries an old build. A report must identify that build correctly.
    with open(os.path.join(sc.dir, "home-native", "build_info.json"), encoding="utf-8") as f:
        version = "Build: " + json.load(f)["source"]["version"]
    check(all(w in s for w in ("GTA SA Recompiled", version, "Android 15", "Fakecorp FC-1 Pro", "Fake GPU 7", "fake-driver v42.0.1", "last error:", "crash-20261124-140000_signal")),
          "the summary has version, OS, device, GPU, driver and the last error")
    check(USER not in s and "/Users" not in s and len(s) < 400, "the summary has no names and is short")
    check(results[True].get("issue") == "https://github.com/batinium/gta-sa-ps2-recompiled/issues/new",
          "before the rename the standalone game opens its existing issue page")
    home = sc.home("home-url")
    bad = run_report(exe, sc, home, {"only_summary": True}, True, "url")
    env = sc.env(home, SA_UPDATE_REPO="example/fork")
    r = subprocess.run([exe, "--report-test", os.path.join(sc.dir, "plan-url.json")], capture_output=True, text=True, env=env, timeout=60)
    url = [l.split(": ", 1)[1] for l in r.stdout.splitlines() if l.startswith("issue-url: ")]
    check(bool(url) and url[0].startswith("https://github.com/") and url[0] == results[True].get("issue"), "update repo overrides cannot change the report destination")
    del bad

    # ---- the panel draws ----
    pics = keep or os.path.join(sc.dir, "pics")
    os.makedirs(pics, exist_ok=True)
    hashes = {}
    runs = []
    for lang in ("en", "de"):
        for size in ("900x600", "1100x700"):
            for state in ("report", "report-notes"):
                runs.append((lang, size, state, []))
        for size in ("900x2400",):  # the whole page: the states differ below the first screen
            for state in ("report", "report-made", "report-notes", "report-ticked"):
                runs.append((lang, size, state, []))
        for size in ("390x844", "844x390"):
            runs.append((lang, size, "report", ["--caps", "mobile", "--touch", "--size", size, "--safe-area", "47,0,34,0" if size.startswith("390") else "0,47,21,47"]))
        for size in ("390x3800",):
            for state in ("report", "report-made", "report-notes", "report-ticked"):
                runs.append((lang, size, state, ["--caps", "mobile", "--touch", "--size", size, "--safe-area", "47,0,34,0" if size.startswith("390") else "0,47,21,47"]))
    for lang, size, state, extra in runs:
        out = os.path.join(pics, "report-%s-%s-%s.png" % (state, lang, size))
        home = sc.home("home-shot-%s-%s-%s" % (state, lang, size))
        cmd = [exe, "--screenshot", out, "--screen", "sheet:" + state, "--wait", "1.5"] + (extra if extra else ["--size", size])
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=120, env=sc.env(home, SA_LANG=lang))
        ok = r.returncode == 0 and os.path.isfile(out) and os.path.getsize(out) > 4000
        if not ok:
            check(False, "%s %s %s draws (%s) %s" % (state, lang, size, r.returncode, r.stderr.strip()[:100]))
            continue
        hashes[(state, lang, size)] = png_hash(out)
    check(len(hashes) == len(runs), "%d of %d pictures drawn (en/de; 900x600, 1100x700, 390x844, 844x390)" % (len(hashes), len(runs)))
    for lang in ("en", "de"):
        for size in ("900x2400", "390x3800"):
            states = {hashes.get((st, lang, size)) for st in ("report", "report-made", "report-notes", "report-ticked")}
            check(len(states) == 4 and None not in states, "%s %s: every state looks different" % (lang, size))
        check(hashes.get(("report", lang, "900x600")) != hashes.get(("report-notes", lang, "900x600")), "%s 900x600: typed words show" % lang)
    check(all(hashes.get(("report", "en", z)) != hashes.get(("report", "de", z)) for z in ("900x600", "390x844", "900x2400")), "English and German differ")

    # ---- desktop pages that are not about reports draw the same bytes as before ----
    if baseline and os.path.isfile(baseline):
        # (Home and the task screen move with the checks' timing, in the old launcher as well: a few tries each, the pictures
        # of the two launchers must meet at least once; the pages that sit still must match at the first try)
        for screen in ("home", "sheet:settings", "sheet:saves", "sheet:language", "setup:disc", "sheet:mobile", "setup:folder", "dialog:quit"):
            seen = ([], [])
            for attempt in range(6):
                for k, which in enumerate((exe, baseline)):
                    out = os.path.join(sc.dir, "cmp-%s-%d-%d.png" % (screen.replace(":", "_"), k, attempt))
                    home = sc.home("home-cmp")
                    subprocess.run([which, "--screenshot", out, "--screen", screen, "--wait", "1.5", "--size", "1000x700"], capture_output=True,
                                   text=True, timeout=120, env=sc.env(home))
                    seen[k].append(png_hash(out) if os.path.isfile(out) else None)
                if (set(seen[0]) & set(seen[1])) - {None}:
                    break
            check(bool((set(seen[0]) & set(seen[1])) - {None}), "%s (desktop, 1000x700) is byte for byte what it was" % screen)

    if not keep:
        shutil.rmtree(sc.dir, ignore_errors=True)
    print("\n%d check(s) failed" % len(failures) if failures else "\nall checks passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
