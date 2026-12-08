#!/usr/bin/env python3
"""Rapid teleport sweep: the hidden-run repro of the teleport freezes (internal TELEPORT_REPORT, docs/PS2RECOMP_PATCHES.md
SA_EVICT_RESUME). Teleports to random trainer places (and a few odd spots: hillside, water, the map's corners) with random
gaps, a car spawned and driven after some of them, until --count teleports, a freeze or a crash.

    python3 tools/tp_sweep.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <a data dir> --ini <a sa.ini> \\
        --port 49200 --count 400 --seed 4 [--env SA_EVICT_RESUME=0] [--out DIR]

The data dir and sa.ini are copied (gamectl.HiddenGame), never written. Every 10 teleports: `perf`, `trainer tpstat` and the
`drawdist` eviction counters (evict_calls / evict_cut / evict_dropped). On `[diag] game thread stopped`, `[crash]` or
`[sa-list] CYCLE` in the log the sweep stops, waits for the freeze report, and peeks the main thread's stack (the callers) and,
for a CYCLE, who references the list head / its first nodes (`findu32`). Output: sweep.txt (and the game's log, crashes/) in
--out (kept) or a temp folder (deleted). Exit 0 = no freeze / crash, 1 = one, 2 = the game never got to a player."""
import argparse
import glob
import os
import random
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

ODD = ["1300 -760 95", "-1700 1400 8", "0 0 200", "2900 -2900 5", "-2900 2900 5", "1500 -900 60", "-1600 -1500 40"]
CARS = [411, 477, 445, 560, 522, 429, 506, 400]
STOP = ("game thread stopped", "[crash]", "[sa-list] CYCLE")


def diagnose(g, log):
    """After a freeze: the main thread's stack words that look like return addresses, and for a CYCLE who points at it."""
    def q(cmd):
        try:
            r = g.send(cmd, 30.0)
        except OSError as e:
            r = "EXC %s" % e
        log("DIAG %s -> %s" % (cmd, r[:3000]))
        return r
    q("streamwhy")  # what is loaded and why it stays; walks the loaded list (CYCLE / BROKEN), answered while the game is stuck
    with open(g.log_path, errors="replace") as fh:
        txt = fh.read()
    m = re.search(r"CYCLE #1: list head 0x([0-9a-f]+).*?walk: (.*)", txt)
    if m:
        for a in [m.group(1)] + re.findall(r"obj ([0-9a-f]{8})", m.group(2))[:2]:
            q("findu32 0x%s" % a)
            q("peek 0x%s 128" % a)
    for c in glob.glob(os.path.join(g.work, "crashes", "*", "crash.txt")):
        with open(c, errors="replace") as fh:
            ms = re.search(r"thread\s+1 .*?sp=0x([0-9a-f]+)", fh.read())
        if not ms:
            continue
        sp = int(ms.group(1), 16)
        r = q("peek 0x%x 1024" % sp)
        if r.startswith("ok "):
            raw = bytes.fromhex(r.split()[1])
            ret = ["%x:%x" % (sp + i, int.from_bytes(raw[i:i + 4], "little")) for i in range(0, len(raw), 4)
                   if 0x100000 <= int.from_bytes(raw[i:i + 4], "little") < 0x600000 and raw[i] % 4 == 0]
            log("DIAG stack return-address-like words: " + " ".join(ret))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 49200, keep=False)
    ap.add_argument("--ini", required=True, help="the sa.ini to run with (copied; e.g. the player's, with its densities)")
    ap.add_argument("--count", type=int, default=400)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--gap", default="0.2,3.0", help="seconds between steps: min,max")
    ap.add_argument("--car", type=float, default=0.3, help="chance of a spawned, driven car after a teleport")
    ap.add_argument("--odd", type=float, default=0.15, help="chance of an odd spot instead of a trainer place")
    ap.add_argument("--env", nargs="*", default=[], help="K=V for the game")
    ap.add_argument("--why", type=int, default=50, help="every N teleports (a multiple of 10) log `streamwhy` (0: only after a freeze)")
    ap.add_argument("--out", help="keep the run here (sweep.txt, game.log, crashes/)")
    a = ap.parse_args()
    env = dict(kv.split("=", 1) for kv in a.env)
    lo, hi = (float(v) for v in a.gap.split(","))
    rnd = random.Random(a.seed)
    if a.out:
        os.makedirs(a.out, exist_ok=True)
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, keep=bool(a.out), work=a.out, ini=a.ini, ini_env=True,
                           prefix="tp_sweep_", timeout=30.0)
    out = open(os.path.join(g.work, "sweep.txt"), "w")
    t0 = time.time()

    def log(s):
        line = "%7.1f %s" % (time.time() - t0, s)
        print(line, flush=True)
        out.write(line + "\n")
        out.flush()

    result = 0
    try:
        if not g.wait(900) or not g.wait_player(600):
            log("the game never got to a player")
            return 2
        n = len(re.findall(r"\[\d+ ", g.send("trainer place list")))
        log("boot ok, %d places" % n)
        g.send("trainer god 1")
        for i in range(a.count):
            cmd = "trainer tp " + rnd.choice(ODD) if rnd.random() < a.odd else "trainer place #%d" % rnd.randrange(n)
            try:
                r = g.send(cmd, 20.0)
            except OSError as e:
                r = "EXC %s" % e
            log("%d %s -> %s" % (i, cmd, r[:80]))
            if rnd.random() < a.car:
                time.sleep(rnd.uniform(lo, hi))
                try:
                    r = g.send("trainer veh %d drive" % rnd.choice(CARS), 20.0)
                except OSError as e:
                    r = "EXC %s" % e
                log("   veh -> %s" % r[:60])
            time.sleep(rnd.uniform(lo, hi))
            if g.proc.poll() is not None:
                log("the game exited (%s)" % g.proc.returncode)
                result = 1
                break
            if i % 10 == 9:
                try:
                    ev = " ".join(re.findall(r"evict_\w+=\d+|resume=\d|colremove=\S+|mem=\S+|heap=\S+|lru=\d+", g.send("drawdist", 15.0)))
                    ev += " " + " ".join(re.findall(r"los_\w+=\d+|heaplock=-?\d+", g.send("density", 15.0)))  # line-of-sight cuts, heap lock
                    log("   %s | %s | %s" % (g.send("perf", 15.0)[:60], g.send("trainer tpstat", 15.0), ev))
                    if a.why and i % a.why == a.why - 1:
                        log("   WHY " + g.send("streamwhy", 15.0))
                        if env.get("SA_MEMPROBE") == "1":  # the heap by tag / allocating caller (sa_drawdist probeReport)
                            log("   PROBE " + g.send("memprobe", 30.0))
                except OSError as e:
                    log("   counters EXC %s" % e)
            with open(g.log_path, errors="replace") as fh:
                txt = fh.read()
            if any(s in txt for s in STOP):
                log("FREEZE / CRASH / CYCLE in the log")
                time.sleep(10)  # the freeze report (frames, state) takes a few seconds
                diagnose(g, log)
                result = 1
                break
        with open(g.log_path, errors="replace") as fh:
            for line in fh:
                if re.search(r"game thread stopped|\[crash\]|sa-list|no ground found|cut short|heap exhausted|heap lock", line):
                    log("LOG " + line.rstrip()[:300])
        log("result: %s" % ("freeze / crash" if result else "clean"))
    finally:
        out.close()
        g.close()
    return result


if __name__ == "__main__":
    sys.exit(main())
