#!/usr/bin/env python3
"""Hidden control-channel check of the rig commands that run on the game thread (src/debug/rig.cpp, bugs3).

    python3 tools/rig_gamethread_check.py --exe <quick build>/sa --iso <iso> --data <dir with cache/ mc0/ mc1/> [--port 49060]

Before bugs3 nothing in SA ran rig::onGameFrame (the VCS fork's frame hook), so `watch`, `poke`, `pokef`, `dump` and `trace`
queued a job that never ran and never answered, `pause` did nothing and `frames` stayed 0. The queue now runs from the
trainer's frame callback. Starts the game hidden (own control port, a copy of the data dir: never a window, never your saves),
waits for the player, then checks:
  frames   counts game frames (goes up over 2 s)
  watch    answers ok for a valid spec (CTimer's ms counter, which the game writes every frame) and the log shows the watch
           armed and hit; a malformed spec answers the usage error from the game thread
  poke     poke / peek and pokef / peekf round trip while paused, on CTimer's words (their old bytes put back before
           the game goes on)
  bounds   peekf of the last 2 bytes of RAM reads 0 (it copied past the block), findu32 from 0xFFFFFFFC answers (it wrapped)
  dump     answers with the byte count and writes that many bytes
  trace    starts, writes one line per frame, stops
  pause    on: frames stop; off: frames go on
Exits non-zero on a failure. Every reply has a time limit: a command that never answers is a failure, not a hang.
"""
import argparse
import os
import re
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

ROOT = os.path.dirname(HERE)


def addr_of(name):
    """A game address from src/game/sa_addr.h (never a copied number)."""
    with open(os.path.join(ROOT, "src", "game", "sa_addr.h"), encoding="utf-8") as fh:
        m = re.search(r"\b%s\s*=\s*(0x[0-9A-Fa-f]+)u?;" % re.escape(name), fh.read())
    if not m:
        sys.exit("rig_gamethread_check: %s not found in sa_addr.h" % name)
    return int(m.group(1), 16)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 49060)
    a = ap.parse_args()
    check = gamectl.Checks("  ")
    timer_ms = addr_of("kTimerMs")
    scratch = tempfile.mkdtemp(prefix="rig_gamethread_")

    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, keep=a.keep, timeout=40.0) as g:
        if not g.wait(600.0):
            sys.exit("game did not answer")
        if not g.wait_player():
            sys.exit("no player ped")

        def c(cmd, timeout=40.0):
            try:
                r = g.send(cmd, timeout)
            except OSError as e:  # socket.timeout included: a command that never answers
                r = "NO ANSWER (%s)" % e.__class__.__name__
            print("    %s -> %s" % (cmd, r[:160]), flush=True)
            return r

        def frames():
            r = c("frames")
            return int(r.split()[1]) if r.startswith("ok ") else -1

        f1 = frames()
        time.sleep(2.0)
        f2 = frames()
        check(f1 >= 0 and f2 > f1, "frames counts game frames (%d -> %d)" % (f1, f2))

        check(c("watch %x,%x" % (timer_ms, timer_ms + 4)) == "ok", "watch answers ok (CTimer ms 0x%x)" % timer_ms)
        check(c("watch nonsense").startswith("error usage"), "watch with a malformed spec answers the usage error")

        # poke / pokef while paused (jobs still run in the pause loop), on CTimer's words (kTimerMs and the 8 bytes after it),
        # put back to their old bytes before the game goes on: the game never sees the test values
        check(c("pause on") == "ok", "pause on answers")
        time.sleep(0.5)  # the game thread reaches the hold at its next frame
        orig = c("peek 0x%x 12" % timer_ms)
        check(orig.startswith("ok ") and len(orig) == 27, "peek reads CTimer's 12 bytes")
        check(c("poke 0x%x 11223344" % timer_ms) == "ok", "poke answers (paused)")
        check(c("peek 0x%x 4" % timer_ms) == "ok 11223344", "peek reads the poked bytes")
        check(c("pokef 0x%x 1.5 -2.25" % (timer_ms + 4)) == "ok", "pokef answers (paused)")
        check(c("peekf 0x%x 2" % (timer_ms + 4)) == "ok 1.5 -2.25", "peekf reads the poked floats")
        if orig.startswith("ok "):
            c("poke 0x%x %s" % (timer_ms, orig[3:]))
            check(c("peek 0x%x 12" % timer_ms) == orig, "the old bytes are back")
        check(c("pause off") == "ok", "pause off answers")

        check(c("peekf 0xFFFFFFFE 1") == "ok 0", "peekf of the folded last 2 bytes of RAM reads 0 (was a copy past the block)")
        check(c("findu32 0x11223344 0xFFFFFFFC 0xFFFFFFFF") == "ok", "findu32 from 0xFFFFFFFC answers, nothing found (was a wrapped scan)")

        dump = os.path.join(scratch, "dump.bin")
        check(c("dump %s 0x100000 0x1000" % dump) == "ok 4096" and os.path.getsize(dump) == 4096, "dump answers and writes 4096 bytes")

        trace = os.path.join(scratch, "trace.txt")
        check(c("trace %s 0x%x 1" % (trace, timer_ms)) == "ok", "trace starts")
        time.sleep(1.5)
        check(c("trace off") == "ok", "trace stops")
        lines = open(trace).read().splitlines() if os.path.exists(trace) else []
        check(len(lines) >= 5, "trace wrote a line per frame (%d lines)" % len(lines))

        check(c("pause on") == "ok", "pause on answers")
        time.sleep(0.5)
        p1 = frames()
        time.sleep(1.5)
        p2 = frames()
        check(p1 >= 0 and p2 == p1, "paused: frames stay (%d -> %d)" % (p1, p2))
        check(c("pause off") == "ok", "pause off answers")
        time.sleep(1.5)
        p3 = frames()
        check(p3 > p2, "unpaused: frames go on (%d -> %d)" % (p2, p3))

        log = open(g.log_path, errors="replace").read() if os.path.exists(g.log_path) else ""
        check(("[watch] armed 0x%08x" % timer_ms) in log, "the log shows the watch armed")
        hits = len(re.findall(r"\[watch\] \S+ addr=0x%08x" % timer_ms, log))
        check(hits > 0, "the log shows the game's writes to the watched word (%d hits)" % hits)

    for f in os.listdir(scratch):
        os.remove(os.path.join(scratch, f))
    os.rmdir(scratch)
    print("%d failed" % len(check.fails))
    sys.exit(1 if check.fails else 0)


if __name__ == "__main__":
    main()
