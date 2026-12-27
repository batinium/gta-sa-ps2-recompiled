#!/usr/bin/env python3
"""Shared test/build slots: several agents and people share one machine, so heavy jobs wait for a free slot.

    python3 tools/slots.py KIND [-n N] -- command ...   run the command when a slot of KIND is free (KIND: game | build | any name)
    from slots import acquire; acquire("build")          in a Python tool: wait for a slot, held until the process ends

A slot is a flock on /tmp/sa_slots/KIND.<i> (released by the OS when the process dies, even when killed). Counts: game 2
(env SA_GAME_SLOTS), build 2 (SA_BUILD_SLOTS). The game itself takes a "game" slot when it runs hidden (PS2X_HIDDEN=1,
src/core/session/test_slot.cpp; PS2X_NO_SLOT=1 skips it), so every hidden test harness is covered without changes.
Who waits longest is next: a waiter keeps a ticket in <slot folder>_queue fresh and lets older ones go first. A ticket nobody
refreshed for TICKET_SECONDS is of a job that died and counts no more. (The game itself and older copies of this file take no ticket.)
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
TICKET_SECONDS = 30
_held = []


def count(kind):
    env = os.environ.get("SA_%s_SLOTS" % kind.upper())
    if env and env.isdigit() and int(env) > 0:
        return int(env)
    return DEFAULT.get(kind, 1)


def tickets(kind):
    """the names of the waiters' tickets that are alive, the oldest first; long dead ones are cleared away"""
    found = []
    for name in os.listdir(DIR + "_queue"):
        if name.rsplit(".", 2)[0] != kind:
            continue
        path = os.path.join(DIR + "_queue", name)
        try:
            age = time.time() - os.path.getmtime(path)
            if age < TICKET_SECONDS:
                found.append(name)
            elif age > 20 * TICKET_SECONDS:
                os.remove(path)
        except OSError:  # its owner got a slot just now
            pass
    return sorted(found)


def acquire(kind, n=None, quiet=False):
    """The held slot; None: this job waits for nobody. That is a player's build (SA_NO_SLOT, set by the start scripts and the launcher), and
    a computer where another account made the slot folder."""
    if kind == "build" and os.environ.get("SA_NO_SLOT"):
        return None
    ticket = "%s.%020d.%d" % (kind, time.time_ns(), os.getpid())
    try:
        os.makedirs(DIR, exist_ok=True)
        os.makedirs(DIR + "_queue", exist_ok=True)
        open(os.path.join(DIR + "_queue", ticket), "w").close()
    except PermissionError:
        return None
    try:
        return wait_for_slot(kind, n or count(kind), quiet, ticket)
    finally:
        try:
            os.remove(os.path.join(DIR + "_queue", ticket))
        except OSError:
            pass


def wait_for_slot(kind, n, quiet, ticket):
    start = time.time()
    last = fresh = 0.0
    while True:
        if abs(time.time() - fresh) > TICKET_SECONDS / 6:
            with open(os.path.join(DIR + "_queue", ticket), "w") as f:
                f.write(" ".join(sys.argv)[:200])
            fresh = time.time()
        before = sum(1 for t in tickets(kind) if t < ticket)
        for i in range(n if before < n else 0):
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
            print("[slots] another %s job is running on this computer; waiting for it (%d at a time, %d waiting before this one)." % (kind, n, before), file=sys.stderr)
            last = time.time()
        time.sleep(0.5)


def status():
    if not os.path.isdir(DIR):
        print("no slots yet")
        return
    waiting = sorted(os.listdir(DIR + "_queue")) if os.path.isdir(DIR + "_queue") else []
    for kind in sorted({w.rsplit(".", 2)[0] for w in waiting}):
        for t in tickets(kind):
            print("%-10s waits, process %s" % (kind, t.rsplit(".", 1)[1]))
    for name in sorted(os.listdir(DIR)):
        path = os.path.join(DIR, name)
        with open(path, "a+") as f:
            try:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                state = "free"
            except OSError:
                try:
                    f.seek(0)
                    state = "HELD " + f.read().strip()[:160]
                except PermissionError:  # Windows does not let others read the locked byte
                    state = "HELD"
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
    slot = acquire(kind, n)
    if slot and os.name != "nt":
        os.set_inheritable(slot.fileno(), True)  # Python closes its files at execvp, and the lock would go with them
    if os.name == "nt":  # execvp there starts the command and ends this process, and the slot with it
        import subprocess
        sys.exit(subprocess.call(a[k + 1:]))
    os.execvp(a[k + 1], a[k + 1:])
