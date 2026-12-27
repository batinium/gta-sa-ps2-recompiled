#!/usr/bin/env python3
"""A stop for over-testing: how often and how long a branch may run hidden games in one day. Only in the maintainer's tree (the
private agent rules are there); everybody else's checks run without it.

    python3 tools/test_budget.py          what each branch used today

gamectl.HiddenGame asks allow() before a tool's first game. Refused, with exit code 3:
  * the same check with the same arguments on the same build a seventh time today
  * any check when the branch has used its minutes for today (SA_TEST_MINUTES, default 480; not on main)
SA_TEST_MORE="why this run is needed" lets one command through; the reason is written down and belongs in the report."""
import atexit
import json
import os
import subprocess
import sys
import time

import slots

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPEATS, MINUTES = 6, 480
WITHOUT_VALUE = ("--port", "--data", "--work", "--keep", "--shots", "--out")  # where a run writes says nothing about what it checks
_asked = False


def ledger():
    return os.path.join(slots.DIR, "tests-%s.jsonl" % time.strftime("%Y%m%d"))


def runs_today(path=None):
    """today's lines as {run id: entry}; a run's second line has its minutes"""
    runs = {}
    try:
        with open(path or ledger(), encoding="utf-8") as f:
            for line in f:
                try:
                    e = json.loads(line)
                    runs.setdefault(e["id"], {}).update(e)
                except (ValueError, KeyError):
                    pass
    except OSError:
        pass
    return runs


def note_run(entry):
    try:
        os.makedirs(slots.DIR, exist_ok=True)
        with open(ledger(), "a", encoding="utf-8") as f:
            f.write(json.dumps(entry) + "\n")
    except OSError:
        pass


def branch():
    r = subprocess.run(["git", "-C", ROOT, "branch", "--show-current"], capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def command(argv):
    """the check and what it checks, without the port and the folders it uses"""
    out, skip = [os.path.basename(argv[0])], False
    for a in argv[1:]:
        if a.startswith("--"):
            skip = a in WITHOUT_VALUE
        if not skip:
            out.append(a)
    return " ".join(out)


def minutes(e, now):
    """a run without an end is still going, or was killed: it counts at most half an hour"""
    return e["min"] if "min" in e else min(30.0, (now - e.get("start", now)) / 60)


def refusal(runs, name, cmd, build, now):
    """why this run is one too many, or None"""
    same = [e for e in runs.values() if (e.get("branch"), e.get("cmd"), e.get("build")) == (name, cmd, build)]
    if len(same) >= REPEATS:
        return "this check already ran %d times today on this very build" % len(same)
    limit = float(os.environ.get("SA_TEST_MINUTES") or MINUTES)
    used = sum(minutes(e, now) for e in runs.values() if e.get("branch") == name)
    if name != "main" and used >= limit:
        return "branch %s has used %d of its %d test minutes today" % (name, used, limit)
    return None


def allow(exe, argv=None, port=None):
    """called before a tool's first game; ends the tool when the run is one too many. port: the game goes on after this tool has ended,
    until another call quits the game on that control port and says so (ended)"""
    global _asked
    if _asked or not os.path.isfile(os.path.join(ROOT, "internal", "AGENTS.md")):
        return
    _asked = True
    now = time.time()
    try:
        s = os.stat(exe)
        build = "%d-%d" % (s.st_size, s.st_mtime)
    except OSError:
        build = "?"
    name, cmd, more = branch(), command(argv or sys.argv), os.environ.get("SA_TEST_MORE", "").strip()
    why = refusal(runs_today(), name, cmd, build, now)
    if why and not more:
        print("[test budget] NOT STARTED: %s.\n[test budget] Stop testing: report what you have, and what stays unproven. Only when one more run "
              "can change the result: SA_TEST_MORE=\"why\"" % why, flush=True)
        sys.exit(3)
    run = {"id": "%d-%d" % (now * 1000, os.getpid()), "branch": name, "cmd": cmd, "build": build, "start": now}
    if port:
        run["port"] = port
    note_run(dict(run, more=more) if why else run)
    if not port:
        atexit.register(lambda: note_run({"id": run["id"], "min": round((time.time() - now) / 60, 1)}))


def ended(port):
    """the game that allow(port=) let start has stopped"""
    now, name = time.time(), branch()
    for e in runs_today().values():
        if (e.get("branch"), e.get("port")) == (name, port) and "min" not in e and "start" in e:
            note_run({"id": e["id"], "min": round((now - e["start"]) / 60, 1)})


def report():
    runs, now = runs_today(), time.time()
    if not runs:
        print("no hidden runs today")
    for name in sorted({e.get("branch", "") for e in runs.values()}):
        mine = [e for e in runs.values() if e.get("branch") == name]
        print("%-16s %3d checks  %4d min" % (name or "(no branch)", len(mine), sum(minutes(e, now) for e in mine)))
        for e in mine:
            if e.get("more"):
                print("                 over budget: %s: %s" % (e["cmd"][:80], e["more"]))


if __name__ == "__main__":
    report()
