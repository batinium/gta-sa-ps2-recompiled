#!/usr/bin/env python3
"""Shared test/build slots: several agents and people share one machine, so heavy jobs wait for a free slot.

    python3 tools/slots.py KIND [-n N] -- command ...   run the command when a slot of KIND is free (KIND: game | build | any name)
    from slots import acquire; acquire("build")          in a Python tool: wait for a slot, held until the process ends

A slot is a flock on /tmp/sa_slots/KIND.<i> (released by the OS when the process dies, even when killed). Counts: game 2
(env SA_GAME_SLOTS), build 2 (SA_BUILD_SLOTS). The game itself takes a "game" slot when it runs hidden (PS2X_HIDDEN=1,
src/game/sa_testslot.cpp; PS2X_NO_SLOT=1 skips it), so every hidden test harness is covered without changes.
`python3 tools/slots.py --status` lists who holds what."""
import os
import sys
import time

try:
    import fcntl
except ImportError:  # Windows (local test workaround): emulate flock with msvcrt.locking
    import msvcrt
    import tempfile

    class fcntl:  # noqa: N801
        LOCK_EX = 1
        LOCK_NB = 2

        @staticmethod
        def flock(f, _flags):
            f.seek(0)
            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)

DIR = os.environ.get("SA_SLOT_DIR", os.path.join(tempfile.gettempdir(), "sa_slots") if os.name == "nt" else "/tmp/sa_slots")
DEFAULT = {"game": 4, "build": 2}
_held = []


def count(kind):
    env = os.environ.get("SA_%s_SLOTS" % kind.upper())
    if env and env.isdigit() and int(env) > 0:
        return int(env)
    return DEFAULT.get(kind, 1)


def acquire(kind, n=None, quiet=False):
    n = n or count(kind)
    os.makedirs(DIR, exist_ok=True)
    start = time.time()
    last = 0.0
    while True:
        for i in range(n):
            path = os.path.join(DIR, "%s.%d" % (kind, i))
            f = open(path, "a+")
            try:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except OSError:
                f.close()
                continue
            f.seek(0)
            f.truncate()
            f.write("%d %s\n" % (os.getpid(), " ".join(sys.argv)[:200]))
            f.flush()
            _held.append(f)
            if not quiet and time.time() - start > 2:
                print("[slots] got %s slot %d after %.0f s" % (kind, i, time.time() - start), file=sys.stderr)
            return f
        if not quiet and time.time() - last > 30:
            print("[slots] another %s job is running on this computer; waiting for it (%d running). SA_NO_SLOT=1 starts anyway." % (kind, n), file=sys.stderr)
            last = time.time()
        time.sleep(0.5)


def status():
    if not os.path.isdir(DIR):
        print("no slots yet")
        return
    for name in sorted(os.listdir(DIR)):
        path = os.path.join(DIR, name)
        with open(path, "a+") as f:
            try:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                state = "free"
            except OSError:
                f.seek(0)
                state = "HELD " + f.read().strip()[:160]
        print("%-10s %s" % (name, state))


if __name__ == "__main__":
    a = sys.argv[1:]
    if a and a[0] == "--status":
        status()
        sys.exit(0)
    if len(a) < 3 or "--" not in a:
        print(__doc__)
        sys.exit(2)
    k = a.index("--")
    kind = a[0]
    n = int(a[2]) if len(a) > 2 and a[1] == "-n" else None
    acquire(kind, n)
    os.execvp(a[k + 1], a[k + 1:])
