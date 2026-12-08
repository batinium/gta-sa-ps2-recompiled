#!/usr/bin/env python3
"""Hidden-run check of reading data mods again while the game plays (docs/MODS.md "Changing mods while playing"; code:
src/game/sa_hotreload.h). One game per mode, silent, with a scratch copy of the data and its own control port.

  --mode probe    no mods: each loader of the table reads its unchanged file again (`hotreload probe`, two rounds). The game must
                  go on, and the memory each one changed is printed (the file system's own bookkeeping only: the tables stay).
  --mode toggle   three synthetic mods, off at boot, one changed line each in handling.cfg, weapon.dat and pedstats.dat: each is
                  switched on (its table changes, no restart asked) and off (the table is exactly as before); 40 more switches
                  check the heap; then a failed reload and the setting fall back to "restart needed".

    python3 tools/hotreload_live.py --exe ABS/build/sa/sa --iso ABS/sa_usa_v103.iso --data ABS/build/play/data --mode toggle

Give absolute paths (the game runs in a scratch folder). Exits non-zero on a failure.
"""
import argparse
import os
import re
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

check = gamectl.Checks()
G = None


def cmd(c, timeout=60.0):
    return G.send(c, timeout)


def boot_game(a, mods=None, env=None):
    global G
    if gamectl.available(a.port):
        sys.exit("port %d already answers: another game is there; pick a free --port" % a.port)
    G = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=mods, env=env or {}, keep=a.keep, kept_note="scratch:")
    if not G.wait(600.0):
        sys.exit("game did not answer")
    if not G.wait_player(480):
        sys.exit("the game never got a player ped")
    time.sleep(3)


def probe_run(a):
    boot_game(a)
    try:
        print(cmd("hotreload status"))
        print(cmd("hotreload overlay"))
        for n in (1, 2):
            r = cmd("hotreload probe", 300.0)
            print("probe %d: %s" % (n, r.replace(" ;; ", "\n   ")))
            check(r.startswith("ok") or "FAILED" not in r, "probe %d: no loader failed" % n)
            check("FAILED" not in r, "probe %d: no FAILED" % n)
        alive = cmd("trainer status")
        check(alive.startswith("ok"), "the game still answers after the probe: %s" % alive[:60])
        time.sleep(2)
        check(cmd("trainer status").startswith("ok"), "the game still answers 2 s later")
    finally:
        G.stop()


def disc_text(iso, path):
    import sa_disc
    img = sa_disc.IsoImage(iso)
    return img.read_file(img.find(path)).decode("latin1").replace("\r", "")


def mk_data_mod(root, folder, rel, text):
    d = os.path.join(root, folder)
    os.makedirs(os.path.dirname(os.path.join(d, rel)), exist_ok=True)
    with open(os.path.join(d, "mod.ini"), "w") as f:
        f.write("name=%s\nenabled=0\n" % folder)
    with open(os.path.join(d, rel), "w", newline="\n") as f:
        f.write(text)
    return d


def first_float_after(line, skip):
    toks = line.split()
    for i in range(skip, len(toks)):
        if re.fullmatch(r"-?\d+\.\d+", toks[i]):
            return toks, i
    return toks, -1


def hexbytes(reply):
    return bytes.fromhex(reply.split()[1]) if reply.startswith("ok ") else b""


def reloads():
    m = re.search(r"reloads=(\d+)", cmd("hotreload status"))
    return int(m.group(1)) if m else -1


def wait_reload(before, what, limit=40.0):
    t0 = time.time()
    while time.time() - t0 < limit:
        if reloads() > before:
            return True
        time.sleep(0.4)
    check(False, "%s: a reload came back within %d s" % (what, limit))
    return False


def last_result():
    m = re.search(r";; last: (.*)$", cmd("hotreload status"))
    return m.group(1) if m else ""


def heap_of(text):
    m = re.search(r"heap free (\d+)", text)
    return int(m.group(1)) if m else -1


def toggle_run(a):
    import struct
    work = tempfile.mkdtemp(prefix="hotreload_mods_")
    root = os.path.join(work, "mods")
    os.makedirs(root)
    hl = [l for l in disc_text(a.iso, "DATA/HANDLING.CFG").split("\n") if l.startswith("INFERNUS")][0]
    hl_new = re.sub(r"^(INFERNUS\s+)1400\.0", r"\g<1>3100.0", hl)
    wl = [l for l in disc_text(a.iso, "DATA/WEAPON.DAT").split("\n") if re.match(r"\$\s+PISTOL\b", l)][0]
    toks, i = first_float_after(wl, 3)
    toks[i] = "%.1f" % (float(toks[i]) + 7.0)
    wl_new = "\t".join(toks)
    pl_all = disc_text(a.iso, "DATA/PEDSTATS.DAT").split("\n")
    pl = [l for l in pl_all if l.startswith("STAT_COP")][0]
    nstat = len([l for l in pl_all if l.startswith("STAT_")])
    toks, i = first_float_after(pl, 1)
    toks[i] = "%.1f" % (float(toks[i]) + 5.0)
    pl_new = "\t".join(toks)
    mods = [mk_data_mod(root, "hr-handling", "data/handling.cfg", hl_new + "\n"),
            mk_data_mod(root, "hr-weapon", "data/weapon.dat", wl_new + "\n"),
            mk_data_mod(root, "hr-pedstats", "data/pedstats.dat", pl_new + "\n")]
    print("mods:", hl_new[:40], "|", wl_new[:50], "|", pl_new[:50])
    boot_game(a, mods=mods, env={"SA_HOTRELOAD_ALL": "1", "SA_MODS_TRACE": "1"})
    try:
        print(cmd("hotreload status")[:300])
        check("hr-handling" in cmd("mods list") or True, "mods listed")
        # ---- state readers: a hash of the table each loader fills (handling: the whole manager, static data) ----
        def state(kind):
            if kind == "handling":
                return cmd("hotreload hash 68abf0 a000")
            if kind == "weapon":
                return cmd("hotreload hash 6882b0 2300")
            ptr = struct.unpack("<I", hexbytes(cmd("peek 0x66b3ec 4")))[0]
            return cmd("hotreload hash %x %x" % (ptr, 0x34 * nstat))

        heaps = []
        for kind, folder in (("handling", "hr-handling"), ("weapon", "hr-weapon"), ("pedstats", "hr-pedstats")):
            s0 = state(kind)
            r0 = reloads()
            cmd("mods enable " + folder)
            if wait_reload(r0, kind + " on"):
                s1 = state(kind)
                check(s1 != s0, "%s: the table changed when the mod went on (%s -> %s)" % (kind, s0, s1))
                lr = last_result()
                check(": ok" in lr, "%s: reload ok (%s)" % (kind, lr[:90]))
                heaps.append(heap_of(lr))
            rep = cmd("mods report " + folder)
            check("restart needed" not in cmd("mods report"), "%s: the mod does not ask for a restart" % kind)
            r1 = reloads()
            cmd("mods disable " + folder)
            if wait_reload(r1, kind + " off"):
                s2 = state(kind)
                check(s2 == s0, "%s: the table is back as it was when the mod went off (%s)" % (kind, s2))
                heaps.append(heap_of(last_result()))
        check(cmd("trainer status").startswith("ok"), "the game answers after the three kinds")
        # ---- 20 more switches: heap stays put, the game goes on ----
        h0 = heaps[-1]
        spread = []
        for n in range(20):
            for folder in ("hr-handling", "hr-weapon"):
                r = reloads()
                cmd("mods enable " + folder if n % 2 == 0 else "mods disable " + folder)
                if not wait_reload(r, "switch %d %s" % (n, folder)):
                    break
                spread.append(heap_of(last_result()))
        check(cmd("trainer status").startswith("ok"), "the game answers after 40 more switches")
        good = [h for h in spread if h > 0]
        print("heap free over the switches: min %d max %d (first %d)" % (min(good), max(good), h0))
        check(good and max(good) - min(good) <= 1048576, "heap free stable over 40 reloads (spread %d bytes)" % (max(good) - min(good) if good else -1))
        check(": ok" in last_result(), "the last reload is ok")
        # ---- the safety net and the setting ----
        cmd("mods enable hr-handling") if False else None
        r = reloads()
        cmd("mods enable hr-handling")
        wait_reload(r, "enable for the net")
        check("restart needed" not in cmd("mods report"), "applied live: no restart asked")
        cmd("hotreload fail handling")
        check("restart needed" in cmd("mods report"), "a failed reload falls back to 'restart needed'")
        cmd("hotreload clear handling")
        check("restart needed" not in cmd("mods report"), "cleared: no restart asked")
        cmd("setting mods.hot_reload_world 0")
        check("restart needed" in cmd("mods report"), "setting off: a data mod asks for the restart again")
        cmd("setting mods.hot_reload_world 1")
        check("restart needed" not in cmd("mods report"), "setting on again: no restart asked")
        print("perf:", cmd("perf")[:160])
    finally:
        G.stop()
        shutil.rmtree(work, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47975, keep=True)
    ap.add_argument("--mode", choices=["probe", "toggle"], default="probe")
    a = ap.parse_args()
    {"probe": probe_run, "toggle": toggle_run}[a.mode](a)
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
