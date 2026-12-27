#!/usr/bin/env python3
"""PC data files a mod ships (timecyc.dat, ped.dat, melee.dat, object.dat ...) against the PS2 game's formats, checked headless.

Builds tests/datafiles/datafiles_cli.cpp (src/game/sa_mod_datafiles.cpp + sa_mods_merge.cpp) with this computer's C++ compiler -
no SDL, no game - and runs it on
  1. small synthetic files made here (always): every conversion, merge and refusal rule, in a scratch folder;
  2. the real disc files, when a disc image is found (`--iso`, $SA_ISO or build/iso/sa_usa_v103.iso): each handled file merged
     with itself must come back byte for byte, and a PC-layout timecyc.dat made from the disc's own file (58 columns, one sky
     colour changed) must change exactly that row. Nothing from the disc is written outside the scratch folder.

    python3 tools/datafiles_check.py [--iso DISC.iso] [--keep]

Exits non-zero on a failure.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import headless  # noqa: E402

failures = []
passed = 0


def check(cond, what):
    global passed
    if cond:
        passed += 1
    else:
        failures.append(what)
        print("FAIL:", what)


def compiler():
    return headless.compiler() or sys.exit("datafiles_check: no C++ compiler (set CXX)")


def build(out_dir):
    exe = os.path.join(out_dir, "datafiles_cli")
    srcs = [os.path.join(ROOT, s) for s in ("tests/datafiles/datafiles_cli.cpp", "src/game/sa_mod_datafiles.cpp", "src/game/sa_mods_merge.cpp")]
    cmd = [compiler(), "-std=c++20", "-O1", "-Wall", "-Wextra", "-I", os.path.join(ROOT, "src"), *srcs, "-o", exe]
    if subprocess.run(cmd).returncode:
        sys.exit("datafiles_check: build failed")
    return exe


class Runner:
    def __init__(self, exe, work, disc_dir=None):
        self.exe, self.work, self.disc_dir, self.n = exe, work, disc_dir, 0

    def run(self, path, base, mods, veh=None, disc=None, extra=()):
        """mods: [(name, bytes)]. Returns (summary dict, output bytes, [note lines])."""
        self.n += 1
        d = os.path.join(self.work, "r%d" % self.n)
        os.makedirs(d)
        open(os.path.join(d, "base"), "wb").write(base)
        args = [self.exe, path, os.path.join(d, "base"), os.path.join(d, "out")]
        if disc or self.disc_dir:
            args += ["--disc", disc or self.disc_dir]
        if veh:
            open(os.path.join(d, "veh"), "w").write("\n".join(veh))
            args += ["--veh", os.path.join(d, "veh")]
        args += list(extra)
        for i, (name, data) in enumerate(mods):
            f = os.path.join(d, "mod%d" % i)
            open(f, "wb").write(data)
            args.append("%s=%s" % (name, f))
        res = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace")
        lines = res.stdout.splitlines()
        info = {}
        if lines and lines[0].startswith("label="):
            head, _, rest = lines[0].partition(" changed=")
            info["label"] = head[len("label="):]  # the label holds spaces
            for kv in ("changed=" + rest).split():
                k, _, v = kv.partition("=")
                info[k] = int(v)
        out = open(os.path.join(d, "out"), "rb").read() if os.path.exists(os.path.join(d, "out")) else b""
        return info, out, lines[1:]


# ---------- synthetic PS2 files ----------
TC_ROW = "22 22 22\t220 212 130\t255 255 255\t0 23 24\t0 31 32\t255 128 0\t5 0 0\t1.00 1.00 0.30 200 100 0\t400.00 100.00 1.00 30 20 0\t3 3 3\t85 85 65 240\t127 87 87 87\t127 60 121 122\t0 90 0 1.00"
assert len(TC_ROW.split()) == 52


def tc_file(weathers=("EXTRASUNNY_LA", "SUNNY_LA"), tweak=None):
    out = []
    for w, name in enumerate(weathers):
        out.append("//////////// " + name)
        out.append("//Amb\t\t\tAmb_Obj\tDir ...")
        for h in range(8):
            out.append("//hour %d" % h)
            row = TC_ROW.split()
            row[0] = str(10 + w * 8 + h)  # makes every row unique
            if tweak:
                tweak(w, h, row)
            out.append(" ".join(row))
    return ("\n".join(out) + "\n").encode()


def pc_variant(ps2_text, tweak=None, extra=(0, 0, 0, 0, 0, 0)):
    """The PC layout of a timecyc: 6 more values (Amb_bl, Amb_Obj_bl) after the first six."""
    out = []
    for line in ps2_text.decode().splitlines():
        if line.startswith("//") or not line.strip():
            out.append(line)
            continue
        t = line.split()
        t = t[:6] + [str(v) for v in extra] + t[6:]
        out.append(" ".join(t))
    return ("\r\n".join(out) + "\r\n").encode()


def edit_row(text, w, h, col, value, per_weather=8):
    lines = text.decode().splitlines()
    idx = -1
    for i, l in enumerate(lines):
        if l.strip() and not l.startswith("//"):
            idx += 1
            if idx == w * per_weather + h:
                t = l.split()
                t[col] = value
                lines[i] = " ".join(t)
                break
    return ("\n".join(lines) + "\n").encode()


def test_timecyc(r):
    base = tc_file()
    # a PS2-layout copy with one change: merged, only that row differs
    mod = edit_row(base, 0, 4, 3, "10")  # sky top red at midday
    info, out, notes = r.run("DATA/TIMECYC.DAT", base, [("a", mod)])
    check(info.get("changed") == 1 and info.get("misfits") == 0, "timecyc ps2 layout: one row changed (%s)" % info)
    check(out != base and len(out.splitlines()) == len(base.splitlines()), "timecyc ps2 layout: same line count")
    # the PC layout (58 columns): converted, same one change
    pc = pc_variant(edit_row(base, 0, 4, 3, "10"), extra=(9, 9, 9, 8, 8, 8))
    info, out2, notes = r.run("DATA/TIMECYC.DAT", base, [("pc", pc)])
    check(info.get("changed") == 1 and info.get("misfits") == 0, "timecyc pc layout: one row changed (%s)" % info)
    check(out2 == out, "timecyc pc layout: the converted file equals the ps2-layout merge")
    check(any("converted" in n and "58" in n for n in notes), "timecyc pc layout: a conversion note")
    check(all(len(l.split()) == 52 for l in out2.decode().splitlines() if l.strip() and not l.startswith("//")), "timecyc output: 52 columns a row")
    # a row with the last value (DirMult) left out: the disc's row has it
    cut = mod.decode().splitlines()
    k = [i for i, l in enumerate(cut) if l.strip() and not l.startswith("//")]
    cut[k[4]] = " ".join(cut[k[4]].split()[:-1])
    info, outc, notes = r.run("DATA/TIMECYC.DAT", base, [("cut", ("\n".join(cut) + "\n").encode())])
    check(info.get("changed") == 1 and info.get("misfits") == 0 and outc == out, "timecyc: a 51-value row gets the disc's last value (%s)" % info)
    # a PC file's screen filter strength (column 41: full is 255 on PC, 127 on the PS2) is halved
    info, out_a, notes = r.run("DATA/TIMECYC.DAT", base, [("a", edit_row(base, 0, 4, 40, "255"))])
    row = [l for l in out_a.decode().splitlines() if l.strip() and not l.startswith("//")][4].split()
    check(row[40] == "127" and any("halved" in n for n in notes), "timecyc: a filter strength of 255 becomes 127 (%s)" % row[40])
    # rows that would break the PS2 reader
    bad = base.decode().splitlines()
    k = [i for i, l in enumerate(bad) if l.strip() and not l.startswith("//")]
    bad[k[2]] = " ".join(bad[k[2]].split()[:40])  # 40 columns
    bad[k[3]] = bad[k[3]].replace("22 22 22", "22 xx 22", 1)  # not a number
    bad[k[4]] = bad[k[4]].replace("0 23 24", "0 23.6 400", 1)  # a float and a too big value in integer columns
    info, out3, notes = r.run("DATA/TIMECYC.DAT", base, [("bad", ("\n".join(bad) + "\n").encode())])
    check(info.get("misfits") == 2, "timecyc: the 40-column row and the non-number row are refused (%s)" % info)
    check(info.get("changed") == 1, "timecyc: the row with a rounded / limited value is applied (%s)" % info)
    row = out3.decode().splitlines()
    got = [l for l in row if l.strip() and not l.startswith("//")][4].split()
    check(got[9:12] == ["0", "24", "255"], "timecyc: 23.6 rounds to 24, 400 is limited to 255 (%s)" % got[9:12])
    # a mod with fewer rows and no headers is refused as a whole
    short = "\n".join(l for l in base.decode().splitlines() if not l.startswith("//")).split("\n")[:5]
    info, out4, notes = r.run("DATA/TIMECYC.DAT", base, [("short", ("\n".join(short) + "\n").encode())])
    check(info.get("misfits") == 1 and out4 == base, "timecyc: a file with 5 rows and no headers is refused, the disc's stays (%s)" % info)
    # one weather block by name (8 rows), others missing
    one = tc_file(("SUNNY_LA",), tweak=lambda w, h, row: row.__setitem__(3, "77"))
    info, out5, notes = r.run("DATA/TIMECYC.DAT", base, [("one", one)])
    check(info.get("misfits") == 0 and info.get("changed") == 8, "timecyc: one weather by name changes its 8 rows (%s)" % info)
    # two mods change the same row: the later wins, one conflict
    m1 = edit_row(base, 1, 2, 3, "50")
    m2 = edit_row(base, 1, 2, 3, "60")
    info, out6, notes = r.run("DATA/TIMECYC.DAT", base, [("m1", m1), ("m2", m2)])
    rows6 = [l for l in out6.decode().splitlines() if l.strip() and not l.startswith("//")]
    check(info.get("conflicts") == 1 and rows6[1 * 8 + 2].split()[3] == "60", "timecyc: two mods change one row: a conflict, the later mod wins (%s)" % info)
    # each mod's own part: one row changed by "good", two rows of "bad" refused; neither is reported with the other's lines
    info, _, notes = r.run("DATA/TIMECYC.DAT", base, [("good", m1), ("bad", ("\n".join(bad) + "\n").encode())])
    check("share: good 1 0 0" in notes and "share: bad 1 0 2" in notes, "timecyc: each mod has its own line counts (%s)" % [n for n in notes if n.startswith("share")])
    # SA_MODS_GUARDS=0 is Context.guards == false; not reachable from the cli: skipped


def ped_files():
    ped = b"CIVMALE\r\n    Respect CIVMALE\r\n    Respect CIVFEMALE\r\nCOP\r\n    Hate CRIMINAL DEALER\r\n    Respect MEDIC FIREMAN COP\r\nGANG1\r\n    Hate GANG2\r\n    Respect GANG1\r\nGANG2\r\n    Hate GANG1\r\n    Respect GANG2\r\n"
    return ped


def test_ped(r):
    base = ped_files()
    mod = base.replace(b"Hate GANG2\r\n", b"Hate GANG2 COP\r\n")
    info, out, notes = r.run("DATA/PED.DAT", base, [("a", mod)])
    check(info.get("changed") == 1 and b"Hate GANG2 COP" in out and info.get("misfits") == 0, "ped.dat: a changed relation is merged (%s)" % info)
    check(out.count(b"\r\n") == base.count(b"\r\n"), "ped.dat: layout kept (same line count)")
    bad = base.replace(b"Hate GANG2\r\n", b"Hate GANG2 VAGOS11\r\n")
    info, out, notes = r.run("DATA/PED.DAT", base, [("a", bad)])
    check(info.get("misfits") == 1 and out == base, "ped.dat: a relation to an unknown ped type is refused (%s)" % info)
    newgrp = base + b"GANG11\r\n    Hate GANG1\r\n"
    info, out, notes = r.run("DATA/PED.DAT", base, [("a", newgrp)])
    check(info.get("misfits") == 1 and out == base, "ped.dat: a new group is refused (%s)" % info)


def test_pedstats(r):
    base = b"# header\r\nSTAT_PLAYER 0.0 9.0 50 50 50 50 3.0 0.4 40 2\r\nSTAT_COP 20.0 7.5 10 30 100 50 1.0 1.0 40 1\r\n"
    mod = base.replace(b"STAT_COP 20.0 7.5 10 30 100 50 1.0 1.0 40 1", b"STAT_COP 20.0 7.5 10 30 100 50 2.5 1.0 40 1")
    info, out, _ = r.run("DATA/PEDSTATS.DAT", base, [("a", mod)])
    check(info.get("changed") == 1 and b"2.5" in out, "pedstats.dat: attack strength of the cops changed (%s)" % info)
    pc = base.replace(b"STAT_COP 20.0 7.5 10 30 100 50 1.0 1.0 40 1", b"STAT_COP 20.0 7.5 10 30 100 50 1.0 1.0 40 1 7")
    info, out, _ = r.run("DATA/PEDSTATS.DAT", base, [("a", pc)])
    check(info.get("misfits") == 1 and out == base, "pedstats.dat: an extra column is refused (%s)" % info)


STREAM_DISC = (b"memory\t\t13550\r\ndevkit_memory\t13550\r\nvehicles\t12\r\npe_lightchangerate\t0.0008\r\npe_lightingbasecap\t0.35\r\n"
               b"pe_lightingbasemult\t0.4\r\npe_leftx\t8\r\npe_topy\t\t8\r\npe_bRadiosity    1\r\ndef_brightness_pal\t256\r\ndontbuildpaths\r\n")


def test_stream_ini(r):
    # a PC pack's own tuning, without the radiosity and brightness lines
    pc = (b"memory\t\t99999\r\ndevkit_memory\t99999\r\nvehicles\t12564\r\npe_lightchangerate\t10.0005\r\npe_lightingbasecap\t10.35\r\n"
          b"pe_lightingbasemult\t10.5\r\npe_leftx\t16\r\npe_topy\t\t16\r\ndontbuildpaths\r\n")
    info, out, notes = r.run("STREAM.INI", STREAM_DISC, [("pc", pc)])
    check(info.get("misfits") == 8 and info.get("changed") == 0, "stream.ini: all eight PC values refused (%s)" % info)
    check(out in (None, STREAM_DISC), "stream.ini: the disc's memory, lighting and border lines stay, lines the mod leaves out too")
    mild = STREAM_DISC.replace(b"basemult\t0.4", b"basemult\t0.6")
    info, out, _ = r.run("STREAM.INI", STREAM_DISC, [("a", mild)])
    check(info.get("misfits") == 0 and info.get("changed") == 1 and out == mild, "stream.ini: a lighting value in range is applied (%s)" % info)


MELEE = (b"# comment\r\nSTART_LEVELS\r\n\tLEVEL_H\t0.0\t0.7\t0.5\r\nEND_COMBO\r\n\r\nSTART_COMBO\tUNARMED_1\r\n\tANIMGROUP\tmelee_1\r\n\tRANGES\t1.6\r\n"
         b"\tATTACK1\t5.0\t10.0\t0.4\tH\t6\t5\t6\r\n\tABLOCK\t6.0\t11.0\r\nEND_COMBO\r\n")


def test_melee(r):
    mod = MELEE.replace(b"H\t6\t5\t6", b"H\t60\t5\t6")
    info, out, _ = r.run("DATA/MELEE.DAT", MELEE, [("a", mod)])
    check(info.get("changed") == 1 and b"H\t60\t5\t6" in out and out.count(b"END_COMBO") == 2, "melee.dat: damage of the first combo hit changed (%s)" % info)
    bad = MELEE.replace(b"\tABLOCK\t6.0\t11.0\r\n", b"\tABLOCK\t6.0\t11.0\t3.0\r\n\tAEXTRA\t1.0\r\n")
    info, out, _ = r.run("DATA/MELEE.DAT", MELEE, [("a", bad)])
    check(info.get("misfits") == 1 and out == MELEE, "melee.dat: a combo with other lines / columns is refused (%s)" % info)


OBJ = (b"; comment\r\ncardboardbox2,\t20.0,\t20.0\t0.99,\t0.03,\t50.0,\t0.0,\t2.5,\t20,\t2,\t1,\t0,\t2,\t0.0, 0.0, 0.0,\texplosion_crate\r\n"
       b"dyn_wine\t50.0,\t150.0\t0.99,\t0.0,\t50.0,\t350.0,\t5.0,\t200,\t0,\t1,\t0,\t0,\t0.0, 0.0, 0.0,\tnone\t1.0,\t0.0,\t0.0,\t0.1,\t0.07,\t2,\t0\r\n"
       b"*********melee weapons*************\r\nflowera 1250.0, 2500.0\r\n* ;end of file\r\n")


def test_object(r):
    mod = OBJ.replace(b"2.5,\t20,\t2", b"9.5,\t20,\t2")
    info, out, _ = r.run("DATA/OBJECT.DAT", OBJ, [("a", mod)])
    check(info.get("changed") == 1 and b"9.5" in out, "object.dat: a collision multiplier changed (%s)" % info)
    new = b"mynewprop\t10.0,\t10.0\t0.99,\t0.03,\t50.0,\t0.0,\t1.0,\t0,\t0,\t1,\t0,\t0,\t0.0, 0.0, 0.0,\tnone\r\n"
    info, out, _ = r.run("DATA/OBJECT.DAT", OBJ, [("a", OBJ.replace(b"*********", new + b"*********"))])
    i, j = out.find(b"mynewprop"), out.find(b"*********")
    check(info.get("added") == 1 and 0 < i < j, "object.dat: a new object is added before the '*' end marker (%s)" % info)
    bad = b"mybadprop\t10.0,\t10.0\t0.99,\t0.03,\t50.0\r\n"
    info, out, _ = r.run("DATA/OBJECT.DAT", OBJ, [("a", OBJ.replace(b"*********", bad + b"*********"))])
    check(info.get("misfits") == 1 and info.get("added") == 0, "object.dat: a new line with too few columns is refused (%s)" % info)
    bad2 = OBJ.replace(b"dyn_wine\t50.0,", b"dyn_wine\tfifty,")
    info, out, _ = r.run("DATA/OBJECT.DAT", OBJ, [("a", bad2)])
    check(info.get("misfits") == 1 and out == OBJ, "object.dat: a non-number is refused (%s)" % info)


def test_groups(r):
    base = (b"# pedgrp\r\nWMYCON, WMYCONB, HMOGAR\t# POPCYCLE_GROUP_WORKERS\r\nWMYCON, HMOGAR\t# POPCYCLE_GROUP_WORKERS (SF)\r\nBMYRI, BFYRI\t# POPCYCLE_GROUP_BUSINESS\r\n")
    ide = b"peds\r\n7, wmycon, wmycon, CIVMALE, STAT_STREET, man, 1, 2, VOICE\r\n8, hmogar, hmogar, CIVMALE, STAT_STREET, man, 1, 2, VOICE\r\n9, bmyri, bmyri, CIVMALE, STAT_STREET, man, 1, 2, VOICE\r\nend\r\n"
    disc = os.path.join(r.work, "discdata")
    os.makedirs(os.path.join(disc, "DATA"), exist_ok=True)
    open(os.path.join(disc, "DATA", "PEDS.IDE"), "wb").write(ide)
    mod = base.replace(b"BMYRI, BFYRI", b"BMYRI, WMYCON, SKATER99, HMOGAR")
    info, out, notes = r.run("DATA/PEDGRP.DAT", base, [("a", mod)], disc=disc)
    check(info.get("changed") == 1 and b"SKATER99" not in out and b"WMYCON, HMOGAR\t# POPCYCLE_GROUP_BUSINESS" in out, "pedgrp.dat: a group changed, an unknown ped name left out (%s)" % info)
    # lines in another order: matched by their comment
    swapped = b"\r\n".join(reversed([l for l in base.split(b"\r\n") if l.strip() and not l.startswith(b"#")])) + b"\r\n"
    info, out, _ = r.run("DATA/PEDGRP.DAT", base, [("a", swapped)], disc=disc)
    check(info.get("changed") == 0 and info.get("misfits") == 0, "pedgrp.dat: groups are matched by their label, not by position (%s)" % info)
    allbad = base.replace(b"BMYRI, BFYRI", b"NOPE1, NOPE2")
    info, out, _ = r.run("DATA/PEDGRP.DAT", base, [("a", allbad)], disc=disc)
    check(info.get("misfits") == 1 and out == base, "pedgrp.dat: a group with no known ped is refused (%s)" % info)
    cars = b"# cargrp\r\ntaxi, cabbie, bus\t# POPCYCLE_GROUP_WORKERS\r\nbuffalo, stretch\t# POPCYCLE_GROUP_CLUBBERS\r\n"
    info, out, _ = r.run("DATA/CARGRP.DAT", cars, [("a", cars.replace(b"buffalo, stretch", b"buffalo, ferrari458, stretch"))], veh=["taxi", "cabbie", "bus", "buffalo", "stretch"])
    check(info.get("changed") == 0 and info.get("guarded", 0) == 1 and b"ferrari" not in out, "cargrp.dat: an unknown vehicle is left out (%s)" % info)


def test_tables(r):
    surf = b"; header\r\nRubber 6.0\r\nHard 3.6 2.0\r\nRoad 4.5 3.0 6.0\r\n"
    info, out, _ = r.run("DATA/SURFACE.DAT", surf, [("a", surf.replace(b"Hard 3.6 2.0", b"Hard 3.6 9.0"))])
    check(info.get("changed") == 1 and b"9.0" in out, "surface.dat: a cell changed (%s)" % info)
    info, out, _ = r.run("DATA/SURFACE.DAT", surf, [("a", surf.replace(b"Hard 3.6 2.0", b"Hard 3.6 2.0 1.0"))])
    check(info.get("misfits") == 1, "surface.dat: a longer row is refused (%s)" % info)
    inf = b"# s\r\nDEFAULT ROAD 1.0 -0.25 DEFAULT SPARKS 0 0 0 0 1 SPARKS DEFAULT\r\nTARMAC ROAD 1.0 -0.25 DEFAULT SPARKS 0 0 0 0 1 SPARKS TARMAC\r\n"
    info, out, _ = r.run("DATA/SURFINFO.DAT", inf, [("a", inf.replace(b"TARMAC ROAD 1.0", b"TARMAC ROAD 2.0"))])
    check(info.get("changed") == 1, "surfinfo.dat: a grip changed (%s)" % info)
    info, out, _ = r.run("DATA/SURFINFO.DAT", inf, [("a", inf.replace(b"SPARKS TARMAC", b"SPARKS 0 0 TARMAC"))])
    check(info.get("misfits") == 1 and out == inf, "surfinfo.dat: another column count is refused (%s)" % info)
    pop = (b"// intro\r\n////////////////////////////////////////////////////////////////////////////////////////\r\n// BUSINESS\r\n////////////////////////////////////////////////////////////////////////////////////////\r\n// Weekday\r\n//\r\n"
           b"// #Peds #Cars Dealers\r\n    3     6     100      100 100  100   0 0 15 0 0 0 0 0 35 35 15 0 0 0 0 0 0 0  // Midnight\r\n    3     8     100      100 100  100   0 0 15 0 0 0 0 0 35 35 15 0 0 0 0 0 0 0  // 2am\r\n"
           b"// Weekend\r\n    9     6     100      100 100  100   0 0 15 0 0 0 0 0 35 35 15 0 0 0 0 0 0 0  // Midnight\r\n")
    info, out, _ = r.run("DATA/POPCYCLE.DAT", pop, [("a", pop.replace(b"    3     8 ", b"    7     8 "))])
    check(info.get("changed") == 1 and b"7     8 " in out, "popcycle.dat: the weekday 2am row's ped count changed (%s)" % info)
    info, out, _ = r.run("DATA/POPCYCLE.DAT", pop, [("a", pop.replace(b"    9     6 ", b"    9     6 5 5 5 5 5 5 5 5 5 "))])
    check(info.get("misfits") == 1, "popcycle.dat: a row with too many columns is refused (%s)" % info)
    ag = b"# animgrp\r\nman, ped, walkcycle, 2\r\n\twalk_civi\r\n\trun_civi\r\nend\r\n\r\nold, ped, walkcycle, 2\r\n\twalk_old\r\n\trun_old\r\nend\r\n"
    info, out, _ = r.run("DATA/ANIMGRP.DAT", ag, [("a", ag.replace(b"walk_old", b"walk_new"))])
    check(info.get("changed") == 1 and b"walk_new" in out, "animgrp.dat: a walk animation name changed (%s)" % info)
    info, out, _ = r.run("DATA/ANIMGRP.DAT", ag, [("a", ag.replace(b"walkcycle, 2\r\n\twalk_old\r\n\trun_old", b"walkcycle, 3\r\n\twalk_old\r\n\trun_old\r\n\tx"))])
    check(info.get("misfits") == 1 and out == ag, "animgrp.dat: another animation count is refused (%s)" % info)
    shop = b"# s\r\nsection prices\r\n section CarMods\r\n  bnt_b_sc_l BMBLBS respect 0 sexy 0 150\r\n  bnt_b_sc_m BMBLBM respect 0 sexy 0 250\r\n end\r\nend\r\n"
    info, out, _ = r.run("DATA/SHOPPING.DAT", shop, [("a", shop.replace(b"sexy 0 250", b"sexy 0 99"))])
    check(info.get("changed") == 1 and b"sexy 0 99" in out, "shopping.dat: a price changed (%s)" % info)
    plants = b"; header\r\nTARMAC_REALLYFUCKED 0 0 2 1 190 250 165 100 0 25 0.1 0.11 0.1 0.1 1.0 3.0 0.02\r\n"
    info, out, _ = r.run("DATA/PLANTS.DAT", plants, [("a", plants.replace(b"190 250", b"10 250"))])
    check(info.get("changed") == 1, "plants.dat: a colour changed (%s)" % info)
    # compiled / PC-only layouts
    water = b"data values2:\r\n16,4,200,0.0\r\n"
    info, out, notes = r.run("DATA/WATER.DAT", water, [("pc", b"processed\r\n-1584.0 -1826.0 0.0 0.0 0.0 0.05 0.1 1\r\n")])
    check(info.get("misfits") == 1 and out == water and any("processed" in n for n in notes), "water.dat: the PC 'processed' water.dat is refused with a reason (%s)" % info)
    info, out, _ = r.run("DATA/WATER.DAT", water, [("ps2", b"data values2:\r\n16,4,300,0.0\r\n")])
    check(info.get("changed") == 1 and b"300" in out, "water.dat: a file with the PS2 layout replaces it (%s)" % info)
    info, out, _ = r.run("DATA/DECISION/ALLOWED/COP.PED", water, [("pc", b"\x00\x01\x02binary")])
    check(info.get("misfits") == 1 and out == water, "decision maker: binary data is refused (%s)" % info)


def test_carmods(r):
    base = b"# carmods\r\nmods\r\nsultan, bnt_b_sc_l\r\nadmiral, bnt_b_sc_l\r\nend\r\n"
    parts = ["spl_c_f_a_rather_long_part_name_%02d" % i for i in range(62)]
    line = ("sultan, " + ", ".join(parts)).encode()
    mod = b"# m\r\nmods\r\n" + line + b"\r\nend\r\n"
    info, out, notes = r.run("DATA/CARMODS.DAT", base, [("a", mod)], veh=["sultan", "admiral"])
    kept = [l for l in out.decode().splitlines() if l.startswith("sultan,")]
    ok = bool(kept) and len(kept[0]) <= 500 and kept[0].split(", ")[-1] == parts[len(kept[0].split(", ")) - 2]
    check(ok and len(line) > 500, "carmods.dat: a 62-part line is cut to whole parts under 500 chars (%s)" % (kept and len(kept[0])))
    check(any("dropped" in n and "sultan" in n for n in notes), "carmods.dat: the dropped parts are logged (%s)" % notes)
    short = b"# m\r\nmods\r\nsultan, " + b", ".join(p.encode() for p in parts[:8]) + b"\r\nend\r\n"
    info, out, notes = r.run("DATA/CARMODS.DAT", base, [("a", short)], veh=["sultan", "admiral"])
    check(not any("dropped" in n for n in notes), "carmods.dat: a short line is not cut (%s)" % notes)


# [sa] WEAPIDE: PC weapon packs ship `weap` lines in their own IDE files (San Andreas Stories Weapons Pack Weapons.ide, Immersive
# Weapons Pack wpanims.ide). Each line made a new weapon model info; the PS2's store (51) holds the disc's 50, so the 2nd crashed the
# boot. sa_mods.cpp moves them into the DATA/DEFAULT.IDE merge (splitSection); the merge's guards keep the disc's store size.
WEAP_DISC = (b"# default\r\nobjs\r\n1000, thing, thing, 100, 0\r\nend\r\nweap\r\n"
             b"346, colt45, colt45, colt45, 1, 30, 0\r\n347, silenced, silenced, silenced, 1, 30, 0\r\n"
             b"350, sawnoff, sawnoff, colt45, 1, 30, 0\r\n356, m4, m4, rifle, 1, 30, 0\r\nend\r\n")
WEAP_ANIMS = ["colt45", "silenced", "shotgun", "rifle", "python"]


def test_weap(r):
    sas_colt = b"weap\r\n346, colt45, colt45, silenced, 1, 30, 0\r\nend"  # the pack's file as shipped (no newline at the end)
    sas_sawn = b"weap\r\n350, sawnoff, sawnoff, shotgun, 1, 50, 0\r\nend"
    extra = ["--weapfree", "1", "--anims", ",".join(WEAP_ANIMS), "--split-weap"]
    info, out, notes = r.run("DATA/DEFAULT.IDE", WEAP_DISC, [("colt", sas_colt), ("sawn", sas_sawn)], extra=extra)
    txt = out.decode()
    check(any(n.startswith("split: 1 weap") for n in notes), "weap: a Weapons.ide record is split out of the mod's file (%s)" % notes[:3])
    check(info.get("changed") == 2 and info.get("added") == 0, "weap: two disc weapon redefinitions become two changed DEFAULT.IDE lines, none added (%s)" % info)
    check("346, colt45, colt45, silenced, 1, 30, 0" in txt and "350, sawnoff, sawnoff, shotgun, 1, 50, 0" in txt,
          "weap: the mods' animation files are applied to the disc's lines")
    check(txt.count("\n346,") + txt.startswith("346,") == 1, "weap: one line per weapon id (no second model info)")
    # Immersive Weapons Pack: animation groups of a PC add-on (ar15, twobar ...) the PS2 does not have
    iwp = (b"weap\r\n356, m4, m4, ar15, 1, 30, 0\r\n350, sawnoff, sawnoff, twobar, 1, 50, 0\r\n"
           b"352, micro_uzi, micro_uzi, micsmg, 1, 30, 0\r\n372, tec9, tec9, tecani, 1, 30, 0\r\nend\r\n")
    info, out, notes = r.run("DATA/DEFAULT.IDE", WEAP_DISC, [("iwp", iwp)], extra=extra)
    txt = out.decode()
    check("356, m4, m4, rifle, 1, 30, 0" in txt, "weap: an unknown animation file (ar15) keeps the disc's (rifle)")
    check("350, sawnoff, sawnoff, colt45, 1, 50, 0" in txt and "twobar" not in txt, "weap: twobar -> the disc's colt45, the draw distance change stays")
    check(info.get("added") == 0 and "micsmg" not in txt and "tecani" not in txt and info.get("changed") == 1,
          "weap: new ids (here 352, 372) with an animation file the PS2 lacks are refused; only 350 changes (%s)" % info)
    check(sum("refused" in n and ("micsmg" in n or "tecani" in n) for n in notes) == 2, "weap: the refusals are logged (%s)" % [n for n in notes if "guard" in n][:4])
    # the store room: 3 new ids with valid anims, 1 free entry -> 1 added, 2 refused
    new3 = b"weap\r\n400, gun_a, gun_a, colt45, 1, 30, 0\r\n401, gun_b, gun_b, colt45, 1, 30, 0\r\n402, gun_c, gun_c, colt45, 1, 30, 0\r\nend\r\n"
    info, out, notes = r.run("DATA/DEFAULT.IDE", WEAP_DISC, [("new", new3)], extra=extra)
    check(info.get("added") == 1 and sum("store" in n for n in notes) == 2, "weap: new weapon ids beyond the free store entries are refused (%s)" % info)
    # a renamed model of a disc id keeps the disc's model / txd
    ren = b"weap\r\n346, mycolt, mycolt, colt45, 1, 30, 0\r\nend\r\n"
    info, out, notes = r.run("DATA/DEFAULT.IDE", WEAP_DISC, [("ren", ren)], extra=extra)
    check("mycolt" not in out.decode() and info.get("changed") == 0, "weap: a disc id keeps the disc's model name (%s)" % info)
    # other sections of a split file stay out of the weap source; without the guards' context the old behaviour
    mixed = b"objs\r\n1000, thing, thing, 100, 0\r\nend\r\nweap\r\n# c\r\n346, colt45, colt45, silenced, 1, 30, 0\r\nend\r\n"
    info, out, notes = r.run("DATA/DEFAULT.IDE", WEAP_DISC, [("mixed", mixed)], extra=extra)
    check(any(n.startswith("split: 1 weap") for n in notes) and info.get("changed") == 1, "weap: a mixed IDE gives only its weap record (%s %s)" % (info, notes[:1]))
    info, out, notes = r.run("DATA/DEFAULT.IDE", WEAP_DISC, [("iwp", iwp)])
    check("ar15" in out.decode(), "weap: without weaponFree / animBlocks (SA_MODS_WEAPIDE=0 path) lines are applied as shipped")


def test_own_names(r):
    """Names mods add: handling lines of added vehicles (sa_owncars.h), added pedestrians in the walking groups."""
    base = b"; h\r\nLANDSTAL 1700.0 5008.3\r\nBIKE 500.0 200.0\r\n! BIKE 0.35 0.15\r\n^ 0 1 2\r\n;the end\r\n"
    mod = b"mycar 900.0 2000.0\r\nNOBODY 1.0 2.0\r\n! NOBODY 0.1 0.2\r\n! MYCAR 0.3 0.4\r\n"
    names = ["--handlings", "LANDSTAL,BIKE"]
    info, out, notes = r.run("DATA/HANDLING.CFG", base, [("a", mod)], extra=names + ["--handlings", "MYCAR"])
    check(info.get("added") == 2 and b"mycar 900.0" in out and b"! MYCAR 0.3" in out, "handling.cfg: an added vehicle's own lines are taken (%s)" % info)
    check(b"NOBODY" not in out and sum("refused" in n for n in notes) == 2, "handling.cfg: a name nobody has is refused, bike lines too (%s)" % notes)
    info, out, _ = r.run("DATA/HANDLING.CFG", base, [("a", mod)], extra=names)
    check(info.get("added") == 0 and out == base, "handling.cfg: without added vehicles the disc's file stays (%s)" % info)
    cars = (b"cars\r\n" + b"".join(b"%d, c%d, c%d, car, C%d, C%d, null, normal, 10, 0, 0, -1, 0.7, 0.7, -1\r\n" % ((400 + i,) + (i,) * 4) for i in range(3))
            + b"430, b, b, boat, B, B, null, leisureboat, 10, 0, 0\r\nend\r\n")
    new = b"cars\r\n3000, nb, nb, boat, NB, NB, null, leisureboat, 1, 0, 0\r\n3001, nc, nc, car, NC, NC, null, normal, 1, 0, 0\r\nend\r\n"
    info, out, _ = r.run("DATA/VEHICLES.IDE", cars, [("a", new)], extra=["--newcars"])
    check(info.get("added") == 1 and info.get("misfits") == 1 and b"3000, nb" in out and b"3001" not in out, "vehicles.ide: a new boat's 11 columns, not a car's (%s)" % info)
    grp = b"bmyst, wmyst # POPCYCLE_GROUP_WORKERS\r\n"
    pg = b"myped, wmyst, nobody # POPCYCLE_GROUP_WORKERS\r\n"
    info, out, _ = r.run("DATA/PEDGRP.DAT", grp, [("a", pg)], extra=["--newpeds", "myped"])
    check(info.get("changed") == 1 and out.startswith(b"myped, wmyst\t"), "pedgrp.dat: an added pedestrian may walk with a group (%s)" % out)
    info, out, _ = r.run("DATA/PEDGRP.DAT", grp, [("a", pg)])
    check(b"myped" not in out, "pedgrp.dat: an unknown name is still left out")


# [sa] new weapon ids (docs/MODS_IDS.md "New weapons"): the ids the mods' new models got go into default.ide and weapon.dat; a weapon
# name the game does not have and a model id nothing has never reach the game
def test_new_weapons(r):
    given = "gun_a:400:20979,gun_b:19001:19001"
    ide = b"weap\r\n400, gun_a, gun_a, colt45, 1, 30, 0\r\n19001, gun_b, gun_b, rifle, 1, 30, 0\r\n19002, gun_c, gun_c, rifle, 1, 30, 0\r\nend\r\n"
    info, out, notes = r.run("DATA/DEFAULT.IDE", WEAP_DISC, [("w", ide)], extra=["--weapfree", "257", "--anims", ",".join(WEAP_ANIMS), "--split-weap", "--newweap", given])
    txt = out.decode()
    check(info.get("added") == 2 and "20979, gun_a" in txt and "19001, gun_b" in txt, "new weapons: a taken id is changed, a free one kept (%s)" % info)
    check("gun_c" not in txt, "new weapons: one without a model file is refused")
    many = b"weap\r\n" + b"".join(b"%d, gun_a, gun_a, colt45, 1, 30, 0\r\n" % (19000 + i) for i in range(60)) + b"end\r\n"
    info, out, notes = r.run("DATA/DEFAULT.IDE", WEAP_DISC, [("w", many)], extra=["--weapfree", "257", "--split-weap"])
    check(info.get("added") == 60, "new weapons: 60 of them are added with room for 257 (%s)" % info)
    gun = "$ %s INSTANT_HIT 45.0 80.0 %d -1 5 rifle 50 30 0.6 0.0 0.1 %d 0 1.0 1.0 6 10 7 6 10 7 99 7011\r\n"
    disc = b"\xa3 KNIFE MELEE 10.0 1.6 335 -1 1 KNIFE 1 1 null\r\n" + (gun % ("M4", 356, 1) + gun % ("AK47", 355, 1) + "ENDWEAPONDATA\r\n").encode()
    mod = b"\xa3 KNIFE MELEE 10.0 1.6 19001 -1 1 KNIFE 1 1 null\r\n" + (gun % ("M4", 400, 1) + gun % ("AK47", 5000, 1) + gun % ("RAYGUN", 19001, 1)).encode()
    info, out, notes = r.run("DATA/WEAPON.DAT", disc, [("w", mod)], extra=["--newweap", given])
    lines = [l.split() for l in out.decode("latin1").splitlines()]
    ids = {l[1]: l[5] for l in lines if len(l) > 5}
    check(ids.get("M4") == "20979" and ids.get("KNIFE") == "19001", "weapon.dat: the lines name the ids the new weapons got (%s)" % ids)
    check(ids.get("AK47") == "355", "weapon.dat: a model id no weapon has keeps the disc's (%s)" % ids)
    check("RAYGUN" not in ids and any("raygun" in n.lower() for n in notes), "weapon.dat: a weapon name the game does not have is refused")
    odd = (gun % ("RAYGUN", 19001, 1) + gun % ("RAYGUN", 19001, 2)).encode() + b"\xa3 SWORD MELEE 10.0 1.6 400 -1 1 KNIFE 1 1 null\r\n" + (gun % ("LAUNCHER", 19001, 1)).replace(" -1 5 ", " -1 7 ").encode()
    info, out, notes = r.run("DATA/WEAPON.DAT", disc, [("w", odd)], extra=["--newweap", given, "--weaptypes"])
    new = [l.split() for l in out.decode("latin1").splitlines()]
    end = [l[0] for l in new if l].index("ENDWEAPONDATA")
    check([l[14] for l in new[:end] if l[1] == "RAYGUN"] == ["1", "2"], "weapon.dat: a new weapon's levels are kept, before the end line")
    check(any("RAYGUN: a variant of M4" in n for n in notes) and any("SWORD: a variant of KNIFE" in n for n in notes), "weapon.dat: a new weapon is made from the disc's most like it (%s)" % notes)
    check([l[5] for l in new if len(l) > 5 and l[1] == "SWORD"] == ["20979"], "weapon.dat: a new weapon's model is the id it got")
    check(not any(l[1:2] == ["LAUNCHER"] for l in new) and any("slot 7" in n for n in notes), "weapon.dat: a new weapon for a slot without one of its kind is refused")
    check(lines[0][0] == "\xa3" and "," not in out.decode("latin1"), "weapon.dat: a rewritten line keeps its marker and white space")
    info, out, notes = r.run("DATA/WEAPON.DAT", disc, [("w", mod)])
    check("RAYGUN" in out.decode("latin1"), "weapon.dat: as shipped without the new ids (SA_NEWIDS_WEAPONS=0)")


def test_disc(r, disc_dir):
    names = ["TIMECYC", "TIMECYCP", "PED", "PEDGRP", "PEDSTATS", "MELEE", "OBJECT", "SURFACE", "SURFINFO", "SURFAUD", "POPCYCLE", "PLANTS",
             "PROCOBJ", "SHOPPING", "STATDISP", "ANIMGRP", "CARGRP", "WATER", "WATER1"]
    for n in names:
        p = os.path.join(disc_dir, "DATA", n + ".DAT")
        data = open(p, "rb").read()
        info, out, notes = r.run("DATA/%s.DAT" % n, data, [("same", data)], disc=disc_dir)
        check(out == data and info.get("changed") == 0 and info.get("misfits") == 0, "disc %s.DAT merged with itself comes back unchanged (%s %s)" % (n, info, notes[:2]))
    data = open(os.path.join(disc_dir, "STREAM.INI"), "rb").read()
    info, out, notes = r.run("STREAM.INI", data, [("same", data)])
    check(out == data and info.get("changed") == 0 and info.get("misfits") == 0, "disc STREAM.INI merged with itself comes back unchanged (%s %s)" % (info, notes[:2]))
    # timecyc: the PC layout made from the disc's own file
    data = open(os.path.join(disc_dir, "DATA", "TIMECYC.DAT"), "rb").read()
    pc = pc_variant(edit_row(data, 13, 4, 3, "7"), extra=(3, 3, 3, 4, 4, 4))
    info, out, notes = r.run("DATA/TIMECYC.DAT", data, [("pc", pc)], disc=disc_dir)
    check(info.get("changed") == 1 and info.get("misfits") == 0, "disc timecyc: a PC-layout copy (58 columns) with one sky colour changes exactly that row (%s)" % info)
    check(len(out.splitlines()) == len(data.splitlines()), "disc timecyc: same line count")
    check(any("58" in n for n in notes), "disc timecyc: conversion reported")


def find_iso(arg):
    cands = [arg, os.environ.get("SA_ISO")]
    here = ROOT
    for _ in range(5):
        cands.append(os.path.join(here, "build", "iso", "sa_usa_v103.iso"))
        here = os.path.dirname(here)
    return next((c for c in cands if c and os.path.isfile(c)), None)


def extract_disc(iso, dest):
    import sa_disc
    img = sa_disc.IsoImage(iso)
    root = img.find("DATA")
    n = 0
    os.makedirs(dest, exist_ok=True)
    open(os.path.join(dest, "STREAM.INI"), "wb").write(img.read_file(img.find("STREAM.INI")))
    for path, rec in img.walk(root, "DATA/"):
        out = os.path.join(dest, path)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        if path.upper().startswith("DATA/MAPS") or path.upper().startswith("DATA/PATHS") or path.upper().startswith("DATA/SCRIPT"):
            continue
        open(out, "wb").write(img.read_file(rec))
        n += 1
    return n


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iso")
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    work = tempfile.mkdtemp(prefix="datafiles_check_")
    try:
        exe = build(work)
        r = Runner(exe, work)
        for t in (test_timecyc, test_ped, test_pedstats, test_stream_ini, test_melee, test_object, test_groups, test_tables, test_carmods, test_weap, test_new_weapons, test_own_names):
            t(r)
        iso = find_iso(a.iso)
        if iso:
            disc = os.path.join(work, "disc")
            print("[datafiles] disc image %s: %d files read" % (iso, extract_disc(iso, disc)))
            r.disc_dir = disc
            test_disc(r, disc)
        else:
            print("[datafiles] no disc image found (--iso / $SA_ISO): the real-file checks are skipped")
    finally:
        if a.keep:
            print("[datafiles] scratch kept:", work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("[datafiles] %d checks passed, %d failed" % (passed, len(failures)))
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
