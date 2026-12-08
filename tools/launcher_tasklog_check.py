#!/usr/bin/env python3
"""The launcher's task logs (launcher/model/tasklog.h), checked headless: no window, no phone, no game.

Every tool the launcher runs as a task (builds, the Android setup, packs, installs...) is written to
<data home>/logs/launcher/task-<kind>-<time>.log as it runs. This runs a fake tool that fails (tests/tasklog/fake_tool.py)
through `GTASALauncher --task-test` and checks:

  * the file is there while the task still runs, with the first lines already in it (flushed per line, so a kill keeps them)
  * both streams are in it, with a header (time, task, the command line with the home folder as ~, the env keys)
  * the end: the exit code, the duration, a one-line result, and the launcher's own lines (the error code)
  * only the newest 20 files are kept
  * "Copy log" (what the button puts on the clipboard: the last 200 lines) has no user name, device id, token or password
  * tools/report.py puts the newest 5 task logs in the zip under logs/launcher/, scrubbed, lists them in MANIFEST.txt, names
    the deployed game binary, and still works when the folder is not there
  * the failure screen draws (a hidden screenshot, English and German), with its new buttons

Usage:  python3 tools/launcher_tasklog_check.py [path/to/GTASALauncher] [--keep DIR]   (--keep: leave the pictures in DIR)
Exit code 0 when everything holds. Nothing is installed, no window opens (the launcher only runs --task-test / --screenshot).
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FAKE = os.path.join(ROOT, "tests", "tasklog", "fake_tool.py")
failures = []
sys.path.insert(0, os.path.join(ROOT, "tools"))
import launcher_hits  # noqa: E402  pop_option: --keep DIR


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def find_launcher(args):
    exe = args[0] if args else os.path.join(ROOT, "GTASALauncher.app", "Contents", "MacOS", "GTASALauncher")
    if not os.path.isfile(exe):
        exe = os.path.join(ROOT, "GTASALauncher.exe" if os.name == "nt" else "GTASALauncher")
    return exe if os.path.isfile(exe) else None


def main():
    args = sys.argv[1:]
    keep = launcher_hits.pop_option(args, "--keep")
    exe = find_launcher(args)
    if not exe:
        print("no launcher (python3 tools/build.py --launcher)")
        return 2
    work = tempfile.mkdtemp(prefix="sa_tasklog_")
    fakehome = os.path.join(work, "fakehome")
    data = os.path.join(work, "data")
    os.makedirs(fakehome)
    os.makedirs(data)
    tool = os.path.join(fakehome, "fake_tool.py")  # under the home folder: its path must show as ~ in the log
    shutil.copy(FAKE, tool)
    user = "tasktestuser"
    env = dict(os.environ, HOME=fakehome, USER=user, SA_HOME=data, SA_FAKE_USER=user, PYTHONDONTWRITEBYTECODE="1")
    env.pop("SA_BUILD_DIR", None)

    # ---- a failing task, watched while it runs ----
    gate = os.path.join(work, "gate")
    # (1) a first run only to learn the logs folder; then 25 old files are put there (the rotation has to cut them to 20)
    probe = subprocess.run([exe, "--task-test", tool], capture_output=True, text=True, timeout=120, env=dict(env, SA_FAKE_ERROR="x"))
    first = [l.split(": ", 1)[1] for l in probe.stdout.splitlines() if l.startswith("task-log: ")]
    check(len(first) == 1 and os.path.isfile(first[0]), "a task makes its log file (%s)" % (os.path.basename(first[0]) if first else "none"))
    if not first:
        print(probe.stdout, probe.stderr)
        return 1
    folder = os.path.dirname(first[0])
    check(os.path.basename(os.path.dirname(folder)) == "logs" and os.path.basename(folder) == "launcher", "it is in <data home>/logs/launcher")
    old = []
    for i in range(25):
        p = os.path.join(folder, "task-old-2020010%d-1200%02d.log" % (i % 9 + 1, i))
        with open(p, "w") as f:
            f.write("old log %d\n" % i)
        t = time.time() - 86400 * 30 + i * 60  # a month ago, oldest first
        os.utime(p, (t, t))
        old.append(p)

    env2 = dict(env, SA_FAKE_GATE=gate, SA_FAKE_ERROR="disk_full")
    p = subprocess.Popen([exe, "--task-test", tool], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env2)
    path = None
    line = p.stdout.readline()
    if line.startswith("task-log: "):
        path = line.split(": ", 1)[1].strip()
    check(path is not None and os.path.isfile(path), "the file exists as soon as the task starts")
    seen, end = False, time.time() + 30
    while path and time.time() < end and not seen:
        seen = "FIRST-LINE" in read(path) and "STDERR-LINE" in read(path)
        time.sleep(0.05)
    check(seen and p.poll() is None, "the first lines of both streams are in the file while the tool still runs (flushed per line)")
    mid = read(path) if path else ""
    check("Result:" not in mid and "Exit code" not in mid, "no end line while it runs")
    open(gate, "w").close()
    out, _ = p.communicate(timeout=60)
    check(p.returncode == 1, "the failing task makes the launcher's test exit 1 (got %s)" % p.returncode)
    text = read(path) if path else ""

    # ---- what is in it ----
    check("Command:" in text and "~/fake_tool.py" in text and fakehome not in text.split("FIRST-LINE")[0],
          "the header's command line has the home folder as ~")
    check("Env set:" in text and "SA_PROGRESS" in text, "the header names the env keys that were set (not their values)")
    check("Started:" in text and "Task:" in text and "Launcher:" in text, "the header has the time, the task and the versions")
    check("LAST-LINE after the gate" in text and "STDERR-LINE" in text, "stdout and stderr are both in it, in order")
    check(text.index("FIRST-LINE") < text.index("STDERR-LINE") < text.index("LAST-LINE"), "the lines are in the order they came")
    check("Exit code: 3" in text, "the exit code is in it")
    check("Duration:" in text and "Result: failed (disk_full)" in text, "the duration and a one-line result are in it")
    check("[launcher] error code: disk_full" in text, "the launcher's own line (the tool's error code) is in it")
    check(text.rstrip().splitlines()[-1].startswith("Result:"), "the result is the last line")

    # a stopped licence question is logged as the launcher's decision
    r = subprocess.run([exe, "--task-test", tool], capture_output=True, text=True, timeout=120, env=dict(env, SA_FAKE_ERROR="licences_pending"))
    lp = [l.split(": ", 1)[1] for l in r.stdout.splitlines() if l.startswith("task-log: ")]
    check(bool(lp) and "licences are not accepted yet" in read(lp[0]), "licences_pending is logged as the launcher's own event")

    # ---- rotation ----
    names = sorted(os.listdir(folder))
    check(len(names) == 20, "only the newest 20 logs are kept (%d)" % len(names))
    check(not os.path.exists(old[0]) and os.path.exists(old[-1]), "the oldest are removed, the newer old ones stay")
    check(os.path.basename(path) in names, "the new log is kept")

    # ---- Copy log ----
    copied = out.split("copy-log-begin\n", 1)[1].split("copy-log-end", 1)[0] if "copy-log-begin" in out else ""
    check("LAST-LINE" in copied and "disk_full" in copied, "Copy log has the end of the log")
    leaks = [w for w in (user, "EMULATOR5554SERIAL", "00008110-001A2B3C4D5E6F78", "hunter2", "abcdef123456", fakehome) if w in copied]
    check(copied != "" and not leaks, "Copy log hides the user name, device ids, token and password %s" % leaks)
    check("<device>" in copied and "<redacted>" in copied and "<user>" in copied, "Copy log says what it hid")

    # ---- the report ----
    report = os.path.join(ROOT, "tools", "report.py")
    zpath = os.path.join(work, "report.zip")
    r = subprocess.run([sys.executable, report, zpath], capture_output=True, text=True, timeout=600, env=env, cwd=ROOT)
    check(r.returncode == 0 and os.path.isfile(zpath), "report.py makes the zip (%s)" % (r.stderr.strip()[-200:] if r.returncode else "ok"))
    if os.path.isfile(zpath):
        z = zipfile.ZipFile(zpath)
        logs = [n for n in z.namelist() if n.startswith("logs/launcher/")]
        manifest = z.read("MANIFEST.txt").decode()
        check(len(logs) == 5, "the zip has the newest 5 task logs (%d)" % len(logs))
        check(all(n in manifest for n in logs) and "task logs" in manifest, "MANIFEST.txt lists them")
        check("game binary:" in manifest, "MANIFEST.txt names the deployed game binary")
        body = "\n".join(z.read(n).decode("utf-8", "replace") for n in logs)
        leaks = [w for w in (user, "EMULATOR5554SERIAL", "00008110-001A2B3C4D5E6F78", "hunter2", "abcdef123456", fakehome) if w in body]
        check("<device>" in body and "<redacted>" in body and not leaks, "the logs in the zip are scrubbed %s" % leaks)
        mine = [n for n in logs if os.path.basename(path) in n]
        check(bool(mine), "the newest log of the failed run is in it")
    # no folder: the report still works
    shutil.rmtree(folder)
    zpath2 = os.path.join(work, "report2.zip")
    r = subprocess.run([sys.executable, report, zpath2], capture_output=True, text=True, timeout=600, env=env, cwd=ROOT)
    check(r.returncode == 0 and os.path.isfile(zpath2) and not [n for n in zipfile.ZipFile(zpath2).namelist() if n.startswith("logs/launcher/")],
          "report.py works when the folder of task logs is not there")

    # ---- the failure screen draws ----
    pics = keep or work
    os.makedirs(pics, exist_ok=True)
    shots = {}
    for lang in ("en", "de"):
        for label, extra, size in (("desktop", [], "900x600"), ("phone", ["--caps", "mobile", "--touch"], "390x800")):
            out_png = os.path.join(pics, "taskfail-%s-%s.png" % (label, lang))
            r = subprocess.run([exe, "--screenshot", out_png, "--screen", "task", "--demo", "errorlog", "--size", size, "--wait", "1.5"] + extra,
                               capture_output=True, text=True, timeout=120, env=dict(env, SA_LANG=lang))
            # (a screenshot of a failed task exits 1: that is what a failed task is)
            ok = r.returncode in (0, 1) and os.path.isfile(out_png) and os.path.getsize(out_png) > 5000
            check(ok, "the failure screen draws: %s %s %s" % (label, lang, size))
            if ok:
                shots[(label, lang)] = out_png
    check(len(shots) == 4 and len({open(v, "rb").read() for v in shots.values()}) == 4, "the four pictures differ (language, size)")

    shutil.rmtree(work, ignore_errors=True) if not keep else None
    print("\n%s" % ("FAILED: %d" % len(failures) if failures else "all ok"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
