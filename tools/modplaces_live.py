#!/usr/bin/env python3
"""Hidden-run check of the trainer's "Mod places" page (docs/TRAINER.md): the areas the enabled map mods place things in, the
log of what scripts create, and the Teleport / waypoint actions. Starts the game hidden on its own control port with a scratch
copy of the data (never your running game, no window). Two synthetic mods are made in the copy:
  - "Test Map": a text IPL with invented positions for model names the disc has (three clusters in Los Santos / San Fierro /
    Las Venturas, one far out in the sea, one indoors, two names the disc does not have);
  - "Test Spawns": a CLEO script that creates a ped and a car at fixed positions.

    python3 tools/modplaces_live.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> [--port 47957]

Exits non-zero on a failure.
"""
import argparse
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

PORT = 47957
check = gamectl.Checks()
FAILS = check.fails

# name, then x y z of each placement (the model names are on the disc: LA east objects)
LS = [("laeroad01", 2000.0, -1700.0, 14.0), ("laeshop1", 2040.0, -1710.0, 14.5), ("laeskateparkLA", 2010.0, -1760.0, 13.8),
      ("laeroad01", 2080.0, -1690.0, 15.0), ("laeshop1", 2020.0, -1650.0, 14.2), ("laeroad01", 2400.0, -1100.0, 20.0)]
SF = [("laeroad01", -2000.0, 300.0, 35.0), ("laeshop1", -2030.0, 320.0, 35.5), ("laeskateparkLA", -1990.0, 280.0, 34.9)]
LV = [("laeroad01", 2100.0, 1100.0, 10.5), ("laeshop1", 2110.0, 1105.0, 10.5)]
SEA = [("laeroad01", -3500.0, -3500.0, 5.0)]
FAKE = ["notamodelonthedisc", "alsonotamodel"]


def inst_line(i, name, x, y, z, interior=0):
    return "%d, %s, %d, %.4f, %.4f, %.4f, 0, 0, 0, 1, -1" % (9000 + i, name, interior, x, y, z)


def make_ipl():
    lines = ["# synthetic map mod for tools/modplaces_live.py", "inst"]
    i = 0
    for grp in (LS, SF, LV, SEA):
        for n, x, y, z in grp:
            lines.append(inst_line(i, n, x, y, z))
            i += 1
    for n in FAKE:
        lines.append(inst_line(i, n, 100.0, 100.0, 10.0))
        i += 1
    lines.append(inst_line(i, "laeshop1", 300.0, 300.0, 1000.0, interior=3))
    lines.append("end")
    return "\n".join(lines) + "\n"


def cmd(c, timeout=30.0):
    return gamectl.send(c, PORT, timeout)




def pos():
    r = cmd("trainer status")
    m = re.search(r"pos=([-0-9.]+),([-0-9.]+),([-0-9.]+)", r)
    return tuple(float(v) for v in m.groups()) if m else None


def parts(r):
    return [p.strip() for p in r.split(";;")]


def make_data(src, work):
    data = os.path.join(work, "data")
    shutil.copytree(src, data, ignore=shutil.ignore_patterns("mods*", "recordings", "backups"))
    mods = os.path.join(data, "mods")
    d = os.path.join(mods, "Test Map")
    os.makedirs(os.path.join(d, "maps"))
    open(os.path.join(d, "mod.ini"), "w").write("[mod]\nname=Test Map\nauthor=Tester\nversion=1.0\n")
    open(os.path.join(d, "maps", "testplaces.ipl"), "w").write(make_ipl())
    d = os.path.join(mods, "Test Spawns")
    os.makedirs(d)
    open(os.path.join(d, "mod.ini"), "w").write("[mod]\nname=Test Spawns\nauthor=Tester\nversion=1.0\n")
    asm = os.path.join(work, "spawn.txt")
    with open(asm, "w") as f:
        f.write("03A4 'SPAWNTST'\n0001 500\n0247 7\n0247 411\n038B\n"
                "009A 4 7 2420.0f -1700.0f 13.0f @0\n"
                "00A5 411 2430.0f -1690.0f 13.0f @1\n"
                ":loop\n0001 200\n0002 @loop\n")
    subprocess.check_call([sys.executable, os.path.join(HERE, "cleo_asm.py"), asm, os.path.join(d, "spawn_test.cs")])
    return data


def main():
    global PORT
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47957)
    a = ap.parse_args()
    PORT = a.port
    if gamectl.available(a.port):
        sys.exit("port %d already answers: another game is there (never drive someone else's game); pick a free --port" % a.port)
    work = tempfile.mkdtemp(prefix="modplaces_")
    data = make_data(a.data, work)
    g = gamectl.HiddenGame(a.exe, a.iso, data, a.port, env={"PS2X_CAPTURE_SIZE": "1280x960"}, keep=a.keep, copy_data=False,
                           work=work, stop="terminate_wait", grace=20.0, quit_timeout=None, kept_note="kept")
    try:
        if not g.wait(180.0):
            sys.exit("game did not answer")
        if not g.wait_player(420):
            sys.exit("the game never got a player ped")
        time.sleep(3)
        cmd("trainer god 1")

        # ---- areas ----
        r1 = cmd("modplaces list")
        print(r1.replace(" ;; ", "\n  "))
        p = parts(r1)
        check(p[0].startswith("ok"), "modplaces list answers: %s" % p[0])
        mod = [x for x in p if x.startswith("mod=Test Map")]
        check(len(mod) == 1, "the synthetic map mod is listed")
        if mod:
            m = mod[0]
            check("placed=%d" % (len(LS) + len(SF) + len(LV) + len(SEA)) in m, "outdoor placements counted (%s)" % m)
            check("leftout=%d" % len(FAKE) in m, "left-out lines counted (%s)" % m)
            check("interior=1" in m, "interior placement counted")
        areas = [x for x in p if re.match(r"^\d+ Test Map \|", x)]
        check(len(areas) == 5, "five areas (LS x2, SF, LV, sea): %d" % len(areas))
        names = [x.split("|")[1].strip() for x in areas]
        check(names[:1] == ["Los Santos"] or "Los Santos" in names, "an area is named Los Santos: %s" % names)
        check("San Fierro" in names and "Las Venturas" in names, "San Fierro and Las Venturas named")
        check(any(re.match(r"^-?\d+, -?\d+$", n) for n in names), "an area out of the table is named by its coordinates")
        counts = sorted(int(re.search(r"n=(\d+)", x).group(1)) for x in areas)
        check(counts == sorted([5, 1, 3, 2, 1]), "area placement counts %s" % counts)
        check("Test Spawns" not in " ".join(p[1:2]), "the script mod places no map areas")
        # deterministic: the same input twice, and after a rescan of the mods folder
        r2 = cmd("modplaces list")
        check(r2 == r1, "same list twice")
        cmd("mods reload", 120.0)
        time.sleep(2)
        r3 = cmd("modplaces list")
        check(r3 == r1, "same list after `mods reload`")

        # ---- teleport + waypoint ----
        idx = [x.split()[0] for x in areas if "| Las Venturas |" in x][0]
        lv = [x for x in areas if x.startswith(idx + " ")][0]
        tx, ty, tz = [float(v) for v in re.search(r"\| (-?[\d.]+) (-?[\d.]+) (-?[\d.]+) \|", lv).groups()]
        before = pos()
        r = cmd("modplaces goto " + idx, 60.0)
        check(r.startswith("ok"), "goto %s answers: %s" % (idx, r[:80]))
        time.sleep(6)
        after = pos()
        check(after is not None and math.hypot(after[0] - tx, after[1] - ty) < 15.0, "the player moved to the Las Venturas area (%s -> %s, wanted %.0f %.0f)" % (before, after, tx, ty))
        check(after is not None and after[2] < tz + 5 and after[2] > tz - 40, "settled near the ground (z %s, asked %.1f)" % (after and after[2], tz))
        r = cmd("modplaces mark 1", 30.0)
        check(r.startswith("ok"), "mark 1 answers: %s" % r[:80])
        time.sleep(1.5)
        first = areas[0].split("|")[2]
        wx, wy, _ = [float(v) for v in first.split()]
        pl = cmd("trainer player")
        m = re.search(r"marker=([-0-9.]+),([-0-9.]+),([-0-9.]+)", pl)
        check(bool(m) and abs(float(m.group(1)) - wx) < 1.0 and abs(float(m.group(2)) - wy) < 1.0, "the map marker is at area 1 (%s, wanted %.1f %.1f)" % (m.group(0) if m else pl[:80], wx, wy))
        r = cmd("modplaces goto 99")
        check(r.startswith("error"), "a bad number is an error")

        # ---- script spawns ----
        s = cmd("modplaces spawns")
        print(s.replace(" ;; ", "\n  "))
        sp = parts(s)
        ped = [x for x in sp if "| ped " in x]
        car = [x for x in sp if "| vehicle " in x]
        check(len(ped) == 1 and "2420.0 -1700.0 13.0" in ped[0], "the script's ped is logged at its position: %s" % ped)
        check(len(car) == 1 and "2430.0 -1690.0 13.0" in car[0], "the script's car is logged at its position: %s" % car)
        check(bool(ped) and "spawn_test.cs" in ped[0] and "Test Spawns" in ped[0], "the entry names the mod and script")
        check(len(ped) == 1, "a script creating once is logged once")
        r = cmd("modplaces gospawn 1", 60.0)
        check(r.startswith("ok"), "gospawn answers")

        # ---- the page ----
        cmd("trainer open teleport")
        time.sleep(1)
        cmd("trainer goto Mod places")  # navigates by the row's label: the Teleport page has the row
        time.sleep(1)
        cmd("trainer rows")  # the first call switches the row dump on
        time.sleep(1)
        rows = cmd("trainer rows")
        print(rows.replace("\x1e", "\n").replace("\t", " | ")[:1500])
        check("Test Map" in rows and "Test Spawns" in rows, "the Mod places page has one group row per mod")
        cmd("trainer open teleport")
        time.sleep(1)
        cmd("trainer goto Mod places/Test Map")  # [sa] grouped page: the mod's group opens its areas
        time.sleep(1)
        cmd("trainer rows")
        time.sleep(1)
        rows = cmd("trainer rows")
        check("Los Santos" in rows, "the mod's group lists its areas")
        check("Spawned by scripts" in rows, "the group has the 'Spawned by scripts' section")
        check("left out" in rows, "the group shows the left-out count")
        cmd("trainer open teleport")
        time.sleep(1)
        cmd("trainer goto Mod places/Test Map/  Las Venturas")
        time.sleep(1)
        cmd("trainer rows")
        time.sleep(1)
        rows = cmd("trainer rows")
        print(rows.replace("\x1e", "\n").replace("\t", " | ")[:800])
        check("Teleport here" in rows and "Set map waypoint" in rows, "an area opens with Teleport here / Set map waypoint")
        cmd("trainer close")
    finally:
        g.close()
    print("\n%d failure(s)" % len(FAILS))
    for f in FAILS:
        print("  FAIL " + f)
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    main()
