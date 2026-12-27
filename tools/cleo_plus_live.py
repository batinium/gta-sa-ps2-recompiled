#!/usr/bin/env python3
"""Hidden-run check of the CLEO+ commands (docs/CLEO.md "CLEO+ and plug-in commands").

Starts the game hidden (PS2X_HIDDEN, PS2X_AUDIO_SIM) in a scratch data folder with only the shader cache copied: no saves, so
it is a new game, and none of your mods. The test mod runs tests/cleo/plus.txt (ini files, switch tables, lists, distance
tests ... results in CLEO shared variables). Each --script FILE (a compiled script of a PC mod, copied read-only into its own
test mod) runs for --soak seconds; the script states, the log and a screenshot are written to --out.

    python3 tools/cleo_plus_live.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <data dir> [--port 48211]
        [--script FILE]... [--soak 40] [--out DIR] [--settle 20]

Exits non-zero on a failure of the synthetic test.
"""
# dup-ok: the import header every standalone tool needs before it can import a shared one
import argparse
import glob
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

PORT = 48211
check = gamectl.Checks()
FAILS = check.fails


def cmd(c, timeout=30.0):
    return gamectl.send(c, PORT, timeout)


def plus_data(src, work, scripts):
    """the scratch data folder: shader cache only (a new game, no saves, none of your mods); each script in a mod folder of
    its own, with the .cm custom missions that sit next to it"""
    data = os.path.join(work, "data")
    os.makedirs(data)
    shutil.copytree(os.path.join(src, "cache"), os.path.join(data, "cache"))  # nothing else: a new game, no saves, no mods
    mods = os.path.join(data, "mods")
    d = os.path.join(mods, "Plus Test")
    os.makedirs(d)
    open(os.path.join(d, "mod.ini"), "w").write("[mod]\nname=Plus Test\nauthor=Tester\nversion=1.0\n")
    subprocess.check_call([sys.executable, os.path.join(HERE, "cleo_asm.py"), os.path.join(ROOT, "tests", "cleo", "plus.txt"),
                           os.path.join(d, "plus.cs")])
    for i, sc in enumerate(scripts):
        sd = os.path.join(mods, "Script %d %s" % (i + 1, os.path.splitext(os.path.basename(sc))[0][:20]))
        os.makedirs(sd)
        open(os.path.join(sd, "mod.ini"), "w").write("[mod]\nname=%s\nauthor=Tester\nversion=1.0\n" % os.path.basename(sd))
        # a script of a pack's CLEO folder keeps its place below that folder (its custom mission is looked up from there)
        rel = sc.split(os.sep + "CLEO" + os.sep, 1)[1] if os.sep + "CLEO" + os.sep in sc else os.path.basename(sc)
        dest = os.path.join(sd, rel)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        shutil.copy(sc, dest)
        for cm in glob.glob(os.path.join(os.path.dirname(sc), "*.cm")):
            shutil.copy(cm, os.path.dirname(dest))
    return data


def main():
    global PORT
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 48211)
    ap.add_argument("--script", action="append", default=[])
    ap.add_argument("--soak", type=float, default=40.0)
    ap.add_argument("--settle", type=float, default=20.0, help="seconds after the player exists before the scripts are judged")
    ap.add_argument("--out", default="")
    ap.add_argument("--do", action="append", default=[], help="after the settle time, in order: a control command (trainer tp X Y Z, "
                    "trainer time 22 0 freeze ...), shot:NAME (a screenshot into --out) or wait:SECONDS")
    a = ap.parse_args()
    PORT = a.port
    if gamectl.available(a.port):
        sys.exit("port %d already answers: another game is there; pick a free --port" % a.port)
    work = tempfile.mkdtemp(prefix="cleoplus_")
    data = plus_data(a.data, work, [os.path.abspath(s) for s in a.script])
    env = {}
    g = gamectl.HiddenGame(a.exe, a.iso, data, a.port, env=env, keep=a.keep, copy_data=False, work=work, stop="wait",
                           grace=30.0, quit_timeout=10.0, kept_note=None)
    print("work dir:", work, flush=True)
    out = a.out or os.path.join(work, "out")
    os.makedirs(out, exist_ok=True)
    try:
        if not g.wait(600.0):
            sys.exit("game did not answer")
        if not g.wait_player(420):
            sys.exit("the game never got a player ped")
        cmd("trainer god 1")
        t0 = time.time()
        while g.in_cutscene() is not False and time.time() - t0 < 150:  # a new game starts with the intro cutscene
            g.send("press Shift 150", 100.0)
            time.sleep(2.0)
        sv = {}
        t1 = time.time()
        while time.time() - t1 < 90:
            sv = gamectl.cleo_shared(cmd("cleo shared"))
            if sv.get(30) in (4242, -1):
                break
            time.sleep(2.0)
        lst = cmd("cleo list")
        print(lst.replace(" ;; ", "\n  "))
        print("shared:", sv)
        check(sv.get(30) == 4242, "every step of plus.cs ran (shared 30 = %s)" % sv.get(30))
        check(sv.get(0) == 77, "ini: int written and read back (%s)" % sv.get(0))
        check((sv.get(1, 0) & 0xFFFFFFFF) == 0x40200000, "ini: float 2.5 read back (%s)" % sv.get(1))
        check(sv.get(15) == 1, "ini: a missing key is false (%s)" % sv.get(15))
        check(sv.get(3) == 22, "switch: value 20 -> 22 (%s)" % sv.get(3))
        check(sv.get(4) == 33, "switch: no case -> default 33 (%s)" % sv.get(4))
        check(sv.get(5) == 120, "switch: 12 cases, value in SWITCH_CONTINUED (%s)" % sv.get(5))
        check(sv.get(6) == 3 and sv.get(7) == 6, "list: size 3, index 1 = 6 (%s, %s)" % (sv.get(6), sv.get(7)))
        check(sv.get(8) == 1 and sv.get(9, 0) == 0, "locate: at own place 1, 500 m away 0 (%s, %s)" % (sv.get(8), sv.get(9, 0)))
        check(sv.get(10) is not None and sv.get(10) == sv.get(11) and 0 <= sv.get(10) <= 23, "hour = the game's own hour (%s / %s)" % (sv.get(10), sv.get(11)))
        check(sv.get(12) == 1 and sv.get(13, 0) == 0, "random percent 100 / 0 (%s, %s)" % (sv.get(12), sv.get(13, 0)))
        check(sv.get(14) == 1, "camera is within 1 m of its own place (%s)" % sv.get(14))
        check(sv.get(16) == 42 and sv.get(17) == 7, "text files: 0AD8 / 0AD9 written, 0AD7 / 0ADA read back (%s, %s)" % (sv.get(16), sv.get(17)))
        check(sv.get(18) == 1 and sv.get(19, 0) == 0, "text files: 0AD6 at the end, 0AD5 back to the start (%s, %s)" % (sv.get(18), sv.get(19, 0)))
        check(sv.get(20) == -1, "0B1E: 0xFF from one byte is -1 (%s)" % sv.get(20))
        check(sv.get(21) == 5, "0E6F: the thread from a label got its argument (%s)" % sv.get(21))
        mine = [x for x in lst.split(" ;; ") if "plus.cs" in x]
        check(bool(mine) and "stopped" not in mine[0], "plus.cs ended without a stop (%s)" % (mine[0][:200] if mine else "not listed"))
        if a.script:
            print("settle %.0f s, then soak %.0f s with %d script(s)" % (a.settle, a.soak, len(a.script)), flush=True)
            time.sleep(a.settle)
            for step in a.do:
                if step.startswith("shot:"):
                    print("shot", step[5:], cmd("screenshot " + os.path.join(out, step[5:] + ".png"), 120))
                elif step.startswith("wait:"):
                    time.sleep(float(step[5:]))
                else:
                    print(step, "->", cmd(step))
            cmd("screenshot " + os.path.join(out, "script_before.png"), 120)
            t2 = time.time()
            while time.time() - t2 < a.soak:
                time.sleep(5.0)
            cmd("screenshot " + os.path.join(out, "script_after.png"), 120)
            lst = cmd("cleo list")
            lg = cmd("cleo log 300")
            open(os.path.join(out, "cleo_list.txt"), "w").write(lst.replace(" ;; ", "\n"))
            open(os.path.join(out, "cleo_log.txt"), "w").write(lg.replace(" ;; ", "\n"))
            print(lst.replace(" ;; ", "\n  "))
            print("cleo log:\n  " + lg.replace(" ;; ", "\n  "))
    finally:
        g.close()
    print("%d failure(s)" % len(FAILS))
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    main()
