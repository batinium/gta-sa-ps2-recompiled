#!/usr/bin/env python3
"""The meeting point (docs/MULTIPLAYER.md "Join with the code alone", server/meeting) on this computer alone: the server's own checks, then
tests/net/meet_test.cpp with the real server code: what is sealed, whole joins through stand-ins for every kind of router, a wrong code, a
server that is down, slow or hostile, a host that comes back, the limits. No disc, no game, nothing leaves the computer. The cases run side by side, each in a process of its own with a
meeting point of its own (a port the system gives); the waits in them are the same as one after another. Half a minute on a quiet Mac.

    python3 tools/net_meet_check.py [--jobs N] [--case NAME]

Needs Node for the server. Exits non-zero on a failure. With two real games: tools/net_meet_live_check.py.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from concurrent import futures

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SERVER = os.path.join(headless.ROOT, "server", "meeting")
SOURCES = ["tests/net/meet_test.cpp", "src/net/meet.cpp", "src/net/session.cpp", "src/net/udp.cpp", "src/util/https.cpp", "src/util/spawn.cpp"]


class MeetingPoint:
    """server/meeting/node.mjs as a child process; `url` is its address."""

    def __init__(self, port=0):
        env = dict(os.environ, PORT=str(port), HOST="127.0.0.1", PER_ADDRESS="1000")
        self.process = subprocess.Popen([shutil.which("node"), os.path.join(SERVER, "node.mjs")], env=env, stdout=subprocess.PIPE, text=True)
        line = self.process.stdout.readline()
        if "http://" not in line:
            self.stop()
            sys.exit("the meeting point did not start")
        self.url = line.split()[-1].rstrip("/")

    def stop(self):
        self.process.terminate()
        self.process.wait(10)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.stop()


def serverTest():
    p = subprocess.run([shutil.which("node"), os.path.join(SERVER, "test.mjs")], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8")
    return p.returncode, p.stdout


def oneCase(exe, name):
    begun = time.time()
    with MeetingPoint() as point:
        p = subprocess.run([exe, point.url, name], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
    return p.returncode, "%s\n(%.0f s)" % (p.stdout.rstrip(), time.time() - begun)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--jobs", type=int, default=max(2, min(8, (os.cpu_count() or 4) // 2)), help="how many cases at a time")
    ap.add_argument("--case", action="append", help="only this one (its name: the test program with the word list)")
    a = ap.parse_args()
    if not shutil.which("node"):
        print("SKIP: no Node on this computer (nodejs.org)")
        return 77
    sanitize = () if os.name == "nt" else ("-fsanitize=address,undefined", "-fno-sanitize-recover=undefined")
    failed, checks, begun = [], 0, time.time()
    with futures.ThreadPoolExecutor(max(1, a.jobs)) as pool:
        waiting = {} if a.case else {pool.submit(serverTest): "the server's own tests"}
        exe = headless.build_test("net_meet_check", SOURCES, deps=["src/net/*.h", "src/util/*.h"], flags=headless.FLAGS + ("-Wextra",) + sanitize,
                                  libs=("-lws2_32", "-liphlpapi", "-lwinmm") if os.name == "nt" else ("-lpthread",), side_by_side=True)
        print("the test program is there after %.0f s" % (time.time() - begun), flush=True)
        names = subprocess.run([exe, "list"], stdout=subprocess.PIPE, text=True, check=True).stdout.split()
        unknown = set(a.case or ()) - set(names)
        if unknown or not names:
            sys.exit("no such case: %s; there are %s" % (" ".join(sorted(unknown)), " ".join(names)))
        waiting.update({pool.submit(oneCase, exe, name): name for name in names if not a.case or name in a.case})
        for done in futures.as_completed(waiting):
            code, text = done.result()
            print("-- %s (after %.0f s)\n%s" % (waiting[done], time.time() - begun, text.rstrip()), flush=True)
            checks += sum(int(n) for n in re.findall(r"^(\d+) checks, \d+ failed$", text, re.M))
            if code:
                failed.append("%s (exit code %d)" % (waiting[done], code))
    print("%d cases with %d checks beside the server's own, %d failed%s" % (len(waiting) - (not a.case), checks, len(failed), "".join("\n  FAIL " + f for f in sorted(failed))))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
