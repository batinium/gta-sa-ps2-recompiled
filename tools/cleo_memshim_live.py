#!/usr/bin/env python3
"""Hidden-run check of the CLEO PC-memory shim (SA_CLEO_MEMSHIM, docs/CLEO.md "PC memory compatibility").

Starts the game hidden on its own control port with a scratch copy of the data folder (no mods of yours: only the test mod
and the optional PC mod folders below). The test mod runs tests/cleo/memshim.txt: PC-style READ_MEMORY / GET_PED_POINTER /
0AE1 / WRITE_MEMORY next to the game's own commands, results in CLEO shared variables. Then each --pcmod folder (a PC mod with
CLEO scripts, copied read-only into the scratch mods) runs for --soak seconds and the script states are reported.

    python3 tools/cleo_memshim_live.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <data dir> [--port 48201]
        [--pcmod "DIR"]... [--soak 90] [--off]

--off runs with SA_CLEO_MEMSHIM=0 (the old refusal: the test script must stop at its first 0A96). Exits non-zero on a failure.
"""
import argparse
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

PORT = 48201
check = gamectl.Checks()
FAILS = check.fails


def cmd(c, timeout=30.0):
    return gamectl.send(c, PORT, timeout)




def f(bits):
    return struct.unpack("<f", struct.pack("<I", bits & 0xFFFFFFFF))[0]


def shared():
    r = cmd("cleo shared")
    return {int(k): int(v) for k, v in re.findall(r"(\d+)=(-?\d+)", r)}


def make_data(src, work, pcmods):
    data = os.path.join(work, "data")
    os.makedirs(data)
    for name in ("cache", "mc0", "mc1", "touch_controls.json"):
        p = os.path.join(src, name)
        if os.path.isdir(p):
            shutil.copytree(p, os.path.join(data, name))
        elif os.path.isfile(p):
            shutil.copy(p, data)
    mods = os.path.join(data, "mods")
    d = os.path.join(mods, "MemShim Test")
    os.makedirs(d)
    open(os.path.join(d, "mod.ini"), "w").write("[mod]\nname=MemShim Test\nauthor=Tester\nversion=1.0\n")
    subprocess.check_call([sys.executable, os.path.join(HERE, "cleo_asm.py"), os.path.join(ROOT, "tests", "cleo", "memshim.txt"),
                           os.path.join(d, "memshim.cs")])
    subprocess.check_call([sys.executable, os.path.join(HERE, "cleo_asm.py"), os.path.join(ROOT, "tests", "cleo", "modelcheck.txt"),
                           os.path.join(d, "modelcheck.cs")])
    for pm in pcmods:
        # PC mods: data and scripts only (native plug-ins are skipped by the loader anyway; not copied)
        shutil.copytree(pm, os.path.join(mods, os.path.basename(pm.rstrip("/"))),
                        ignore=shutil.ignore_patterns("*.asi", "*.dll", "*.exe"))
    return data


def main():
    global PORT
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 48201)
    ap.add_argument("--pcmod", action="append", default=[])
    ap.add_argument("--soak", type=float, default=90.0)
    ap.add_argument("--off", action="store_true")
    ap.add_argument("--peek", action="append", default=[], help="hex guest address to print before the soak (SA_TRAINER_DEBUG)")
    ap.add_argument("--poke", action="append", default=[], help="ADDR=VAL (hex) written before the soak, e.g. to leave the intro "
                    "mission's ONMISSION flag (0x6B2654) so PC mods that wait for free roam start (test setup only)")
    a = ap.parse_args()
    PORT = a.port
    if gamectl.available(a.port):
        sys.exit("port %d already answers: another game is there; pick a free --port" % a.port)
    work = tempfile.mkdtemp(prefix="memshim_")
    data = make_data(a.data, work, a.pcmod)
    env = {"SA_CLEO_MEMSHIM": "0" if a.off else "1"}
    if a.peek or a.poke:
        env["SA_TRAINER_DEBUG"] = "1"
    g = gamectl.HiddenGame(a.exe, a.iso, data, a.port, env=env, keep=a.keep, copy_data=False, work=work, stop="wait",
                           grace=30.0, quit_timeout=10.0, kept_note=None)
    print("work dir:", work, flush=True)
    try:
        if not g.wait(600.0):
            sys.exit("game did not answer")
        if not g.wait_player(420):
            sys.exit("the game never got a player ped")
        cmd("trainer god 1")

        # ---- the test script ----
        sv = {}
        t1 = time.time()
        while time.time() - t1 < 90:
            sv = shared()
            if sv.get(30) in (4242, -1) or (a.off and "memshim.cs" in cmd("cleo list") and "stopped" in cmd("cleo list")):
                break
            time.sleep(2.0)
        time.sleep(2.0)
        lst = cmd("cleo list")
        print(lst.replace(" ;; ", "\n  "))
        print("shared:", sv)
        mine = [x for x in lst.split(" ;; ") if "memshim.cs" in x]
        if a.off:
            check(bool(mine) and "stopped" in mine[0] and "0A96" in mine[0] and "refused" in mine[0],
                  "SA_CLEO_MEMSHIM=0: the script stops at GET_PED_POINTER as before (%s)" % (mine[0][:200] if mine else "not listed"))
        else:
            check(sv.get(30) == 4242, "every step ran (shared 30 = %s)" % sv.get(30))
            check(sv.get(0, 0) != 0 and sv.get(0) == sv.get(1), "0A96 pointer == 0xB6F5F0 read (%s / %s)" % (hex(sv.get(0, 0) & 0xFFFFFFFF), hex(sv.get(1, 0) & 0xFFFFFFFF)))
            hp = f(sv.get(2, 0))
            check(abs(hp - sv.get(3, -999)) < 1.0, "health via +0x540 %.2f == GET_CHAR_HEALTH %s" % (hp, sv.get(3)))
            pos = [f(sv.get(i, 0)) for i in (4, 5, 6)]
            ref = [f(sv.get(i, 0)) for i in (7, 8, 9)]
            check(all(abs(p - q) < 0.01 for p, q in zip(pos, ref)) and any(abs(p) > 1 for p in ref),
                  "position via matrix %s == GET_CHAR_COORDINATES %s" % (["%.2f" % v for v in pos], ["%.2f" % v for v in ref]))
            check(sv.get(10, 0) != 0 and 10 < sv.get(11, 0) < 1000, "ped pool %s, size %s" % (hex(sv.get(10, 0) & 0xFFFFFFFF), sv.get(11)))
            check(sv.get(12) == sv.get(13) and sv.get(13), "GET_PED_REF(pointer) %s == player handle %s" % (sv.get(12), sv.get(13)))
            check(sv.get(21, 0) != 0, "vehicle pool %s" % hex(sv.get(21, 0) & 0xFFFFFFFF))
            check(sv.get(14) == 2 and sv.get(15) == 2 and sv.get(16) == 2, "weather forced/new/old after FORCE_WEATHER_NOW 2: %s %s %s" % (sv.get(14), sv.get(15), sv.get(16)))
            if sv.get(17, -1) not in (-1, 0):
                check(sv.get(18) == 1, "a game ped's created-by via +0x484 = %s (1 expected)" % sv.get(18))
            else:
                print("note: no random ped found within 150 m: created-by of a game ped not checked")
            check(sv.get(19) == 2, "a script-created ped's created-by via +0x484 = %s (2 expected)" % sv.get(19))
            check(sv.get(20) == 50, "GET_CHAR_ARMOUR after the shim write = %s (50 expected)" % sv.get(20))
            check(bool(mine) and "stopped" in mine[0] and "0xC378D4" in mine[0],
                  "the unknown PC address stops the script with a reason (%s)" % (mine[0][:220] if mine else "not listed"))
            # [sa] the model operand check (src/game/sa_cleo_arity.cpp finds the model-table load in the game's code)
            sv = shared()
            lst = cmd("cleo list")
            mc = [x for x in lst.split(" ;; ") if "modelcheck.cs" in x]
            check(sv.get(50) == 1 and sv.get(51) is None and bool(mc) and "stopped" in mc[0] and "does not exist" in mc[0],
                  "command 0488 (operand list derived from the game code) with a model id beyond the table (60000) is refused (50=%s 51=%s: %s)"
                  % (sv.get(50), sv.get(51), mc[0][:200] if mc else "not listed"))
        ms = cmd("cleo memshim")
        print(ms.replace(" ;; ", "\n  "))

        # ---- PC mods ----
        for pk in a.peek:
            print("peek %s: %s" % (pk, cmd("trainer peek %s 1" % pk)))
        for pk in a.poke:
            ad, vv = pk.split("=")
            print("poke %s: %s" % (pk, cmd("trainer poke %s %s" % (ad, vv))))
        if a.pcmod:
            print("soak %.0f s with the PC mods" % a.soak, flush=True)
            t2 = time.time()
            while time.time() - t2 < a.soak:
                time.sleep(10.0)
                try:
                    cmd("press Shift 100", 30.0)
                except (OSError, TimeoutError):
                    pass
            lst = cmd("cleo list")
            print(lst.replace(" ;; ", "\n  "))
            ms = cmd("cleo memshim")
            print(ms.replace(" ;; ", "\n  "))
            lg = cmd("cleo log 300")
            print("cleo log:\n  " + lg.replace(" ;; ", "\n  "))
    finally:
        g.close()
    print("%d failure(s)" % len(FAILS))
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    main()
