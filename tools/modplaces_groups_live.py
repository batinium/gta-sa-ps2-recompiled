#!/usr/bin/env python3
"""Hidden-run check of the grouped "Mod places" page (docs/TRAINER.md, Mod places): one group per mod, named by the mod's display
name (mod.ini name=), in a fixed order, each group holding that mod's map areas and the spawns its scripts made. Three synthetic
mods are made in a scratch copy of the data (the folder names sort differently from the display names on purpose):
  - folder "zz_streets", name "Alpha Streets": a text IPL (Los Santos x2 + San Fierro clusters)
  - folder "beta_docks",  name "beta Docks":    a text IPL (Las Venturas)
  - folder "mid_script",  name "Gamma Scripts": a CLEO script that creates a ped and a car
The game is started TWICE (fresh process each time); `modplaces groups` (the page's order: group, areas, spawns, no times) must be
identical, the page rows are read with `trainer rows`, and with --shots DIR the pages are saved as screenshots.

    python3 tools/modplaces_groups_live.py --exe build/tele/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> \
        [--port 49150] [--shots DIR] [--flat]    (--flat: SA_MODPLACES_GROUPS=0, checks the old single list instead)
Exits non-zero on a failure.
"""
import argparse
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

PORT = 49150
check = gamectl.Checks()
FAILS = check.fails

LS = [("laeroad01", 2000.0, -1700.0, 14.0), ("laeshop1", 2040.0, -1710.0, 14.5), ("laeroad01", 2400.0, -1100.0, 20.0)]
SF = [("laeroad01", -2000.0, 300.0, 35.0), ("laeshop1", -2030.0, 320.0, 35.5)]
LV = [("laeroad01", 2100.0, 1100.0, 10.5), ("laeshop1", 2110.0, 1105.0, 10.5)]
EXPECT_ORDER = ["Alpha Streets", "beta Docks", "Gamma Scripts"]  # display names, case-insensitive; folder order would be beta_docks, mid_script, zz_streets


def cmd(c, timeout=30.0):
    return gamectl.send(c, PORT, timeout)




def ipl(groups, base):
    lines = ["# synthetic", "inst"]
    i = 0
    for grp in groups:
        for n, x, y, z in grp:
            lines.append("%d, %s, 0, %.4f, %.4f, %.4f, 0, 0, 0, 1, -1" % (base + i, n, x, y, z))
            i += 1
    lines.append("end")
    return "\n".join(lines) + "\n"


def mod(mods, folder, name):
    d = os.path.join(mods, folder)
    os.makedirs(d)
    open(os.path.join(d, "mod.ini"), "w").write("[mod]\nname=%s\nauthor=Tester\nversion=1.0\n" % name)
    return d


def make_data(src, work):
    data = os.path.join(work, "data")
    shutil.copytree(src, data, ignore=shutil.ignore_patterns("mods*", "recordings", "backups"))
    mods = os.path.join(data, "mods")
    d = mod(mods, "zz_streets", "Alpha Streets")
    os.makedirs(os.path.join(d, "maps"))
    open(os.path.join(d, "maps", "a.ipl"), "w").write(ipl([LS, SF], 9000))
    d = mod(mods, "beta_docks", "beta Docks")
    os.makedirs(os.path.join(d, "maps"))
    open(os.path.join(d, "maps", "b.ipl"), "w").write(ipl([LV], 9100))
    d = mod(mods, "mid_script", "Gamma Scripts")
    asm = os.path.join(work, "spawn.txt")
    with open(asm, "w") as f:
        f.write("03A4 'SPAWNTST'\n0001 500\n0247 7\n0247 411\n038B\n"
                "009A 4 7 2420.0f -1700.0f 13.0f @0\n"
                "00A5 411 2430.0f -1690.0f 13.0f @1\n"
                ":loop\n0001 200\n0002 @loop\n")
    subprocess.check_call([sys.executable, os.path.join(HERE, "cleo_asm.py"), asm, os.path.join(d, "spawn_test.cs")])
    return data


def boot(a, work, data, extra_env):
    """One boot of the game in `work` (the same folder and log, appended, for every boot); returns its HiddenGame."""
    g = gamectl.HiddenGame(a.exe, a.iso, data, a.port, env=dict({"PS2X_CAPTURE_SIZE": "1280x960"}, **extra_env), keep=True,
                           copy_data=False, work=work, log_mode="a", stop="terminate_wait", grace=20.0, quit_timeout=10.0,
                           kept_note=None)
    if not g.wait(240.0):
        g.proc.kill()
        sys.exit("game did not answer")
    if not g.wait_player(600):
        g.proc.kill()
        sys.exit("the game never got a player ped")
    time.sleep(8)  # the script runs and creates its things
    return g


def stop(g):
    g.stop()
    time.sleep(2)


def rows_of(r):
    return [x.split("\t") for x in r.replace("\r", "").split("\x1e")]


def dump_rows():
    cmd("trainer rows")
    time.sleep(1)
    return cmd("trainer rows")


def shot(a, name):
    if a.shots:
        time.sleep(1)
        print(cmd("screenshot " + os.path.join(os.path.abspath(a.shots), name + ".png"), 60.0)[:60])


def main():
    global PORT
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 49150)
    ap.add_argument("--shots")
    ap.add_argument("--flat", action="store_true")
    a = ap.parse_args()
    PORT = a.port
    if gamectl.available(a.port):
        sys.exit("port %d already answers: another game is there; pick a free --port" % a.port)
    if a.shots:
        os.makedirs(a.shots, exist_ok=True)
    work = tempfile.mkdtemp(prefix="modplaces_groups_")
    data = make_data(a.data, work)
    env = {"SA_MODPLACES_GROUPS": "0"} if a.flat else {}
    lists = []
    try:
        for boot_no in (1, 2):
            g = boot(a, work, data, env)
            try:
                cmd("trainer god 1")
                r = cmd("modplaces groups")
                print(r.replace(" ;; ", "\n  "))
                lists.append(r)
                if boot_no == 2:
                    break
                p = [x.strip() for x in r.split(";;")]
                gnames = [re.sub(r"^group \d+ ", "", x).split("|")[0].strip() for x in p if x.startswith("group ")]
                if a.flat:
                    cmd("trainer open teleport")
                    time.sleep(1)
                    cmd("trainer goto Mod places")
                    time.sleep(1)
                    rows = dump_rows()
                    check("Spawned by scripts" in rows and "Alpha Streets" in rows and "Gamma Scripts" not in rows.split("Spawned by scripts")[0],
                          "flat page: the mod headers, then one spawn list")
                    check("Alpha Streets" in rows and "Open" not in rows and rows.find("Alpha Streets") < rows.find("beta Docks"), "flat page lists the mods' headers (folder order)")
                    shot(a, "teleport_modplaces_flat")
                    cmd("trainer close")
                    continue
                check(gnames == EXPECT_ORDER, "groups are in display-name order: %s" % gnames)
                check(not [x for x in p if x.startswith("group ") and "Gamma" in x and "areas=0" not in x], "the script-only mod has no areas")
                check(len([x for x in p if x.startswith("spawn mid_script/")]) == 2, "the script's ped and car are in the Gamma Scripts group")
                check(len([x for x in p if x.startswith("area ")]) == 4, "four areas in all (LS x2, SF, LV)")
                # the Teleport page: Mod places -> one row per group
                cmd("trainer open teleport")
                time.sleep(1)
                shot(a, "1_teleport_page")
                cmd("trainer goto Mod places")
                time.sleep(1)
                rows = dump_rows()
                print(rows.replace("\x1e", "\n").replace("\t", " | ")[:900])
                labels = [x[1].strip() if len(x) > 1 else "" for x in rows_of(rows)]
                idx = [labels.index(n) for n in EXPECT_ORDER if n in labels]
                check(len(idx) == 3 and idx == sorted(idx), "the page has one row per mod, in order: %s" % labels[:8])
                check("Spawned by scripts" not in rows and "Teleport here" not in rows, "the top level has no spawn list and no area rows")
                shot(a, "2_mod_places_groups")
                # gamepad: the first group opens with south (confirm) and east (back) returns
                cmd("trainer pad south")
                time.sleep(1)
                check("Los Santos" in dump_rows(), "pad: confirm opens the selected group")
                cmd("trainer pad east")
                time.sleep(1)
                check("beta Docks" in dump_rows(), "pad: back returns to the group list")
                # a nested level
                cmd("trainer open teleport")
                time.sleep(1)
                cmd("trainer goto Mod places/Alpha Streets")
                time.sleep(1)
                rows = dump_rows()
                print(rows.replace("\x1e", "\n").replace("\t", " | ")[:900])
                check("Los Santos" in rows and "San Fierro" in rows and "Las Venturas" not in rows, "Alpha Streets opens its own areas only")
                check("Spawned by scripts" in rows, "the group has the spawn section")
                shot(a, "3_group_alpha_streets")
                cmd("trainer open teleport")
                time.sleep(1)
                cmd("trainer goto Mod places/Gamma Scripts")
                time.sleep(1)
                rows = dump_rows()
                print(rows.replace("\x1e", "\n").replace("\t", " | ")[:900])
                check("ped" in rows and "vehicle" in rows, "Gamma Scripts lists its ped and vehicle spawn")
                check("Los Santos" not in rows, "...and none of the other mods' areas")
                shot(a, "4_group_gamma_scripts")
                cmd("trainer open teleport")
                time.sleep(1)
                cmd("trainer goto Mod places/Alpha Streets/  Los Santos")
                time.sleep(1)
                rows = dump_rows()
                check("Teleport here" in rows and "Set map waypoint" in rows, "an area in a group still opens Teleport here / Set map waypoint")
                shot(a, "5_area_in_group")
                cmd("trainer close")
            finally:
                stop(g)
        if not a.flat:
            check(lists[0] == lists[1], "`modplaces groups` is identical across two boots (%d chars)" % len(lists[0]))
    finally:
        if not a.keep:
            shutil.rmtree(work, ignore_errors=True)
        else:
            print("kept", work)
    print("\n%d failure(s)" % len(FAILS))
    for f in FAILS:
        print("  FAIL " + f)
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    main()
