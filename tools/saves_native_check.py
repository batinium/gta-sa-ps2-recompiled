#!/usr/bin/env python3
"""The launcher's native saves code (launcher/model/saves_native.cpp): import, export, backup, restore and list on scratch
folders. Standard library and a C++ compiler (with zlib) only; nothing outside the scratch folder is written, no game data
is used (the saves are made up: 202,752 bytes starting with BLOCK and the game's version word).
Also a made-up CodeBreaker .cbs (tools/ps2cbs_parse.py) and, when the development repository has them, real .max / .cbs files.

    python3 tools/saves_native_check.py [--keep]

Builds tests/saves_native/saves_native_cli.cpp, then checks: a raw save, a PC-named save (GTASAsf8.b -> slot 8), the same
save twice (not added twice), a PC save (refused: other version word), a save folder with its icon, gallery and order file, a zip of one, a made-up PS2 memory card
image (with spare bytes), saves that are refused (wrong size, wrong header, a zip with ../), a full card (8 slots), the backup
every import makes, export -> import round trip, restore, and that tools/backup.py lists and restores a backup the launcher
made. Two more titles of one launcher, as GTA Stories has them (made-up saves of their sizes): each city's own folder, one save
taken out and brought back, the other city's save refused in every form, damaged and incomplete ones. Exits non-zero on a difference.
"""
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import ps2card_parse  # noqa: E402
import ps2cbs_parse  # noqa: E402
import ps2max_parse  # noqa: E402
from sa_paths import ROOT  # noqa: E402

SOURCES = ["tests/saves_native/saves_native_cli.cpp", "launcher/model/saves_native.cpp", "launcher/model/saves_formats.cpp", "launcher/model/mods_native.cpp",
           "launcher/model/json.cpp", "src/debug/bundle.cpp", "src/debug/scrub.cpp", *headless.MOD_INSTALLER]
FOLDER = "BASLUS-20946GTA50000"
SIZE = 202752
VERSION = 0x641DDC4C  # the word the game checks (PC 1.0 saves: 0x35DA8175)
failures = []
checks = 0


def check(cond, what):
    global checks
    checks += 1
    if not cond:
        failures.append(what)
        print("FAIL:", what)


def build_cli(out_dir):
    zflags, zlibs = headless.zlib_args("saves_native_check")
    return headless.build_test("saves_native_check", SOURCES, "saves_native_cli", out_dir=out_dir, includes=("launcher",),
                               deps=("launcher/core/save_cards.h", "launcher/model/saves_native.h", "launcher/model/saves_formats.h","launcher/model/mods_native.h", "src/util/*.h"),
                               flags=("-std=c++20", "-O1", "-Wall", "-Wextra", "-Wno-deprecated-declarations", "-DSA_MODS_ZLIB", *zflags), libs=zlibs,
                               label="saves-native")


def make_save(title, salt=0):
    body = bytearray(SIZE)
    body[0:5] = b"BLOCK"
    body[5:9] = struct.pack("<I", VERSION)
    body[9:9 + len(title)] = title.encode()
    for i in range(200, SIZE, 997):
        body[i] = (i + salt) & 0xFF
    return bytes(body)


def cli(exe, data, *args, card=None, psv=True):
    env = dict(os.environ, SA_HOME_DEFAULT=os.path.join(data, ".test-home"), SAVES_CLI_PSV="1" if psv else "0", **({"SAVES_CLI_CARD": card} if card else {}))
    p = subprocess.run([exe, data, *args], capture_output=True, text=True, env=env)
    try:
        return p.returncode, json.loads(p.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError):
        return p.returncode, {"error": "no answer", "message": p.stdout + p.stderr}


def card_files(data):
    base = os.path.join(data, "mc0", FOLDER)
    return sorted(os.listdir(base)) if os.path.isdir(base) else []


def order(data):
    path = os.path.join(data, "mc0", FOLDER, ".ps2x-order")
    return open(path).read().split("\n")[:-1] if os.path.exists(path) else None


# ---- a made-up PS2 memory card: 16384 pages of 512 bytes + 16 spare, clusters of 2 pages ----
def make_card(files, ecc=True, extra_folder=True, folder=FOLDER):
    page, ppc, clusters = 512, 2, 8192
    cs = page * ppc
    img = bytearray(b"\xff" * (clusters * ppc * page))
    alloc_off, ifc, fatc = 41, 8, 9
    sb = b"Sony PS2 Memory Card Format 1.2.0.0\0"
    img[0:len(sb)] = sb
    struct.pack_into("<HHH", img, 0x28, page, ppc, 16)  # page size, pages per cluster, pages per erase block
    struct.pack_into("<IIII", img, 0x30, clusters, alloc_off, 0, 0)  # clusters, allocatable area, its end, root dir cluster (relative)
    struct.pack_into("<32I", img, 0x50, ifc, *([0xFFFFFFFF] * 31))
    # indirect FAT cluster: the FAT clusters (abs 9, 10)
    img[ifc * cs:(ifc + 1) * cs] = b"\xff" * cs
    struct.pack_into("<II", img, ifc * cs, 9, 10)
    fat = [0x7FFFFFFF] * 512
    nxt = [0]

    def alloc(n):  # a chain of n clusters, relative numbers
        first = nxt[0]
        for i in range(n):
            nxt[0] += 1
            fat[first + i] = 0xFFFFFFFF if i == n - 1 else 0x80000000 | (first + i + 1)
        return first

    def put(first, data):
        c = first
        for off in range(0, max(len(data), 1), cs):
            chunk = data[off:off + cs].ljust(cs, b"\0")
            a = (alloc_off + c) * cs
            img[a:a + cs] = chunk
            c = fat[c] & 0x7FFFFFFF

    def entry(mode, length, cluster, name):
        e = bytearray(512)
        struct.pack_into("<HHI", e, 0, mode, 0, length)
        struct.pack_into("<I", e, 0x10, cluster)
        e[0x40:0x40 + len(name)] = name.encode()
        return bytes(e)

    def dir_data(entries):
        return b"".join(entries)

    # root: ".", "..", the save folder (and another game's folder that import must ignore)
    folders = [(folder, files)]
    if extra_folder:
        folders.append(("BESLES-99999OTHER", [("other.dat", b"x" * 100)]))
    root_clusters = alloc(2)
    folder_info = []
    for name, fl in folders:
        nentries = 2 + len(fl)
        c = alloc((nentries * 512 + cs - 1) // cs)
        folder_info.append((name, fl, c, nentries))
    # files
    for name, fl, c, n in folder_info:
        ents = [entry(0x8427, n, c, "."), entry(0x8427, 3, 0, "..")]
        for fname, data in fl:
            fc = alloc((len(data) + cs - 1) // cs)
            put(fc, data)
            ents.append(entry(0x8497, len(data), fc, fname))
        put(c, dir_data(ents))
    root = [entry(0x8427, 2 + len(folders), 0, "."), entry(0x8427, 2, 0, "..")]
    for name, fl, c, n in folder_info:
        root.append(entry(0x8427, n, c, name))
    put(root_clusters, dir_data(root))
    fatb = struct.pack("<512I", *fat)
    img[9 * cs:10 * cs] = fatb[:cs]
    img[10 * cs:11 * cs] = fatb[cs:]
    if not ecc:
        return bytes(img)
    out = bytearray()
    for p in range(clusters * ppc):
        out += img[p * page:(p + 1) * page] + b"\0" * 16
    return bytes(out)


# ---- GTA Stories: two titles in one launcher, a memory card folder each (games/stories/launcher/game.h) ----
CITIES = {  # folder, export name, save size, title, the first save's name on the card and on the host
    "lcs": ("BASLUS-21423GTA30001", "GTALCS", 102400, "Liberty City Stories", "1: In the beginning...", "1%3A In the beginning%2E%2E%2E"),
    "vcs": ("BASLUS-21590GTA40001", "GTAVCS", 98304, "Vice City Stories", "1 Soldier", "1 Soldier"),
}
STORIES_MARK = {"lcs": "LCS-QUICKSAVE 1", "vcs": "VCS-QUICKSAVE 1"}  # games/stories/common/save_block.h


def stories_card(city):
    parts = [",".join((f[:12], f, n, "#", str(size), "SIMP", CITIES[c][3], STORIES_MARK[c])) for c in (city, "vcs" if city == "lcs" else "lcs") for f, n, size in (CITIES[c][:3],)]
    return ";".join(parts)


def stories_save(city, salt=0):
    body = bytearray(b"SIMP") + bytearray((i * 7 + salt) & 0xFF for i in range(CITIES[city][2] - 8))
    return bytes(body) + struct.pack("<I", sum(body) & 0xFFFFFFFF)


def run_both(exe, work):
    """Both cities in one file: out and back, what is there is copied first, the old phone app's file, and files that change nothing."""
    ids = ("lcs", "vcs")
    card = stories_card("lcs")

    def tree(data):
        out = {}
        for base, _, names in os.walk(os.path.join(data, "mc0")):
            for n in names:
                with open(os.path.join(base, n), "rb") as f:
                    out[os.path.relpath(os.path.join(base, n), data).replace(os.sep, "/")] = f.read()
        return out

    def new(name, salt):
        made = []
        for city in ids:
            data = os.path.join(work, "both_%s_%s" % (name, city))
            os.makedirs(os.path.join(data, "mc0", CITIES[city][0]))
            os.makedirs(os.path.join(data, "mc0", "quicksaves"))
            for rel, content in ((CITIES[city][0] + "/icon.sys", b"PS2D"), (CITIES[city][0] + "/" + CITIES[city][5], stories_save(city, salt)),
                                 (CITIES[city][0] + "/.ps2x-order", b"icon.sys\n"), ("quicksaves/q%d.sav" % salt, b"quick %d" % salt)):
                with open(os.path.join(data, "mc0", rel), "wb") as f:
                    f.write(content)
            made.append(data)
        return made

    def both(cmd, a, b, path):
        return cli(exe, a, cmd, ids[0], ids[1], b, path, card=card)

    old, now = new("old", 1), new("now", 2)
    was = [tree(d) for d in old]
    dest = os.path.join(work, "both_out")
    os.makedirs(dest)
    rc, out = both("export-both", *old, dest)
    path = out.get("path", "")
    check(rc == 0 and out.get("saves") == 2 and os.path.basename(path).startswith("GTAStories-saves-both-"), "both: one file: %r" % out)
    rc, out = both("restore-both", *now, path)
    check(rc == 0 and [tree(d) for d in now] == was and out.get("saves") == 2, "both: every file comes back, quick saves too: %r" % out)
    for i, d in enumerate(now):  # what was there is in a backup of that city, which restores it
        rc, listed = cli(exe, d, "list", card=stories_card(ids[i]))
        check(rc == 0 and [b["name"] for b in listed["backups"]] == [out["backup"]], "both: %s was copied first: %r" % (ids[i], listed))
        rc, again = cli(exe, d, "restore", out["backup"], card=stories_card(ids[i]))
        check(rc == 0 and tree(d) == tree(new("ref%d" % i, 2)[i]), "both: and that copy brings it back: %r" % again)
    # the old app's file: the same folders, made elsewhere; only the city that is in it changes
    alone = os.path.join(work, "GTA Stories backup 2026-11-01 1200.zip")
    with zipfile.ZipFile(alone, "w", zipfile.ZIP_DEFLATED) as z:
        for rel, content in was[1].items():
            z.writestr("vcs/" + rel, content)
        z.writestr("README.txt", "Backup of the memory cards")
    now = new("alone", 4)
    lcs = tree(now[0])
    rc, out = both("restore-both", *now, alone)
    check(rc == 0 and tree(now[0]) == lcs and not os.path.exists(os.path.join(now[0], "backups")), "both: a file with one city leaves the other alone: %r" % out)
    check(all(tree(now[1]).get(rel) == content for rel, content in was[1].items()), "both: the old app's file is restored")
    # one folder for both (VCS_DATA_DIR): in the file once, one backup, everything back
    shared = new("shared", 6)[1]
    now = tree(shared)
    rc, out = both("export-both", shared, shared, os.path.join(work, "both_shared.zip"))
    check(rc == 0, "both: two titles in one folder go out: %r" % out)
    with open(os.path.join(shared, "mc0", "quicksaves", "q6.sav"), "wb") as f:
        f.write(b"later")
    rc, out = both("restore-both", shared, shared, out.get("path", ""))
    check(rc == 0 and tree(shared) == now, "both: and come back: %r" % out)
    # an empty device
    fresh = [os.path.join(work, "both_fresh_" + c) for c in ids]
    rc, out = both("export-both", *fresh, dest)
    check(rc != 0 and out.get("error") == "no_card", "both: nothing to back up is said: %r" % out)
    rc, out = both("restore-both", *fresh, path)
    check(rc == 0 and [tree(d) for d in fresh] == was and out.get("backup") == "", "both: onto a device without saves: %r" % out)
    # refused, and nothing changed
    junk = os.path.join(work, "both_junk.zip")
    with zipfile.ZipFile(junk, "w") as z:
        z.writestr("holiday/photo.jpg", b"x" * 100)
    way_out = os.path.join(work, "both_way_out.zip")
    with zipfile.ZipFile(way_out, "w") as z:
        z.writestr("vcs/mc0/../../../evil/x", b"x")
    cut = os.path.join(work, "both_cut.zip")
    with open(path, "rb") as f, open(cut, "wb") as g:
        g.write(f.read()[:-2000])
    hurt = os.path.join(work, "both_hurt.zip")
    with open(path, "rb") as f, open(hurt, "wb") as g:
        blob = bytearray(f.read())
        with zipfile.ZipFile(path) as z:  # one byte in the middle of the last city's save
            entry = z.getinfo("vcs/mc0/%s/%s" % (CITIES["vcs"][0], CITIES["vcs"][5]))
        blob[entry.header_offset + 30 + len(entry.filename) + entry.compress_size // 2] ^= 0xFF
        g.write(blob)
    for bad in (junk, way_out, cut, hurt):
        rc, out = both("restore-both", *fresh, bad)
        check(rc != 0 and [tree(d) for d in fresh] == was and "Nothing was changed" in out.get("message", ""), "both: %s is refused and changes nothing: %r" % (os.path.basename(bad), out))


def run_stories(exe, work):
    def folder_of(data, city):
        return os.path.join(data, "mc0", CITIES[city][0])

    def new_card(name, city, slots):
        """A data folder with that city's card: the folder's own three files, then `slots` {name on the host: bytes}."""
        data = os.path.join(work, "stories_" + name)
        folder = folder_of(data, city)
        os.makedirs(folder)
        files = [("icon.sys", b"PS2D" + b"i" * 960), ("icon", b"icon" * 500), (CITIES[city][0], b"data" * 20)] + list(slots.items())
        for n, content in files:
            with open(os.path.join(folder, n), "wb") as f:
                f.write(content)
        with open(os.path.join(folder, ".ps2x-order"), "w") as f:
            f.write("".join(n + "\n" for n, _ in files))
        return data

    def files_of(data, city):
        folder = folder_of(data, city)
        out = {}
        for n in os.listdir(folder) if os.path.isdir(folder) else []:
            with open(os.path.join(folder, n), "rb") as f:
                out[n] = f.read()
        return out

    def order_of(data, city):
        return files_of(data, city)[".ps2x-order"].decode().split("\n")[:-1]

    out_dir = os.path.join(work, "stories_out")
    os.makedirs(out_dir)
    packed = {}
    for city, (folder, export, size, title, name, host) in CITIES.items():
        card, second = stories_card(city), host.replace("1", "2", 1)
        own = new_card(city, city, {host: stories_save(city), second: stories_save(city, 3)})
        rc, out = cli(exe, own, "list", card=card)
        check(rc == 0 and [s["slot"] for s in out.get("saves", [])] == [1, 2], "%s: its two slots are listed: %r" % (city, out))
        # one save, asked for by the name on the card (the launcher's own list) and by the one on the host (backup.py's)
        for form, asked in (("zip", name), ("psu", host)):
            path = os.path.join(out_dir, "%s-one.%s" % (city, form))
            rc, out = cli(exe, own, "export-save", asked, path, form, card=card)
            check(rc == 0 and os.path.isfile(path), "%s: one save as .%s: %r" % (city, form, out))
            packed[city, form] = path
            back = os.path.join(work, "stories_back_%s_%s" % (city, form))
            os.makedirs(back)
            rc, out = cli(exe, back, "import", path, card=card)
            got = files_of(back, city)
            check(rc == 0 and out.get("saves") == 1 and got.get(host) == stories_save(city) and second not in got, "%s: it comes back from the .%s alone and unchanged: %r" % (city, form, out))
            check(order_of(back, city) == ["icon.sys", "icon", folder, host], "%s: the folder's own files are first on the card: %r" % (city, order_of(back, city)))
        rc, out = cli(exe, own, "export-save", name, out_dir, "zip", card=card)
        check(os.path.basename(out.get("path", "")).startswith(export + "-save-1_"), "%s: the file is called after the game: %r" % (city, out))
        # everything
        for what, cmd in (("zip", "export"), ("ps2", "export-card")):
            packed[city, what + "all"] = path = os.path.join(out_dir, "%s-all.%s" % (city, what))
            rc, out = cli(exe, own, cmd, path, card=card)
            back = os.path.join(work, "stories_all_%s_%s" % (city, what))
            os.makedirs(back)
            rc2, out2 = cli(exe, back, "import", path, card=card)
            check(rc == 0 and rc2 == 0 and files_of(back, city) == files_of(own, city), "%s: all saves out and in (%s): %r" % (city, what, out2))
        # the folder itself, and the card folder above it
        for what, path in (("folder", folder_of(own, city)), ("card", os.path.dirname(folder_of(own, city)))):
            packed[city, what] = path
            back = os.path.join(work, "stories_dir_%s_%s" % (city, what))
            os.makedirs(back)
            rc, out = cli(exe, back, "import", path, card=card)
            check(rc == 0 and files_of(back, city) == files_of(own, city), "%s: its %s: %r" % (city, what, out))
        # a zip somebody made of the folder's files, without an order file: the own files still come first
        loose = os.path.join(out_dir, city + "-loose.zip")
        with zipfile.ZipFile(loose, "w") as z:
            for n, content in sorted(files_of(own, city).items()):
                if n != ".ps2x-order":
                    z.writestr(n, content)
        packed[city, "loose"] = loose
        back = os.path.join(work, "stories_loose_" + city)
        os.makedirs(back)
        rc, out = cli(exe, back, "import", loose, card=card)
        check(rc == 0 and out.get("saves") == 2 and order_of(back, city)[3:] == [host, second], "%s: a zip of loose files: %r" % (city, out))
        # a damaged save is left out and named, a damaged one alone changes nothing
        broken = bytearray(stories_save(city))
        broken[500] ^= 1
        bad = new_card(city + "_bad", city, {host: stories_save(city), second: bytes(broken)})
        rc, out = cli(exe, back, "import", folder_of(bad, city), card=card)
        check(rc == 0 and out.get("saves") == 1 and "Left out" in out.get("message", "") and second not in files_of(back, city) and out.get("backup"), "%s: a damaged save is left out: %r" % (city, out))
        rc, out = cli(exe, bad, "export-save", fromhost(second), out_dir, "zip", card=card)
        check(rc != 0, "%s: and is not exported: %r" % (city, out))
        before = files_of(back, city)
        alone = new_card(city + "_alone", city, {host: bytes(broken)})
        rc, out = cli(exe, back, "import", folder_of(alone, city), card=card)
        check(rc != 0 and out.get("error") == "no_save" and files_of(back, city) == before, "%s: a damaged one alone: %r" % (city, out))
        # save files without icon.sys and the two others: from the card there is, refused when there is none
        bare = os.path.join(out_dir, city + "-bare.zip")
        with zipfile.ZipFile(bare, "w") as z:
            z.writestr(folder + "/" + host, stories_save(city, 9))
        rc, out = cli(exe, back, "import", bare, card=card)
        check(rc == 0 and files_of(back, city)[host] == stories_save(city, 9) and order_of(back, city) == ["icon.sys", "icon", folder, host], "%s: a save without the folder's files takes the card's: %r" % (city, out))
        empty = os.path.join(work, "stories_empty_" + city)
        os.makedirs(empty)
        rc, out = cli(exe, empty, "import", bare, card=card)
        check(rc != 0 and out.get("error") == "no_folder" and not os.path.exists(folder_of(empty, city)), "%s: and is refused on an empty card: %r" % (city, out))
        # quick saves: files beside the folder, in and out as they are
        quick_dir = os.path.join(own, "mc0", "quicksaves")
        os.makedirs(quick_dir)
        quick = stories_save(city, 5) + b"\n%s\n" % STORIES_MARK[city].encode() + b"kind=quick\ntime=1790000000\ntitle=Soldier\nplace=Here\n"
        with open(os.path.join(quick_dir, "quick-1.sav"), "wb") as f:
            f.write(quick)
        rc, out = cli(exe, own, "export-quick", "quick-1.sav", out_dir, card=card)
        path = out.get("path", "")
        check(rc == 0 and os.path.basename(path).startswith(export + "-quick-save-") and path.endswith(".sav"), "%s: a quick save goes out: %r" % (city, out))
        packed[city, "quick"] = path
        before = files_of(back, city)
        rc, out = cli(exe, back, "import", path, card=card)
        there = os.listdir(os.path.join(back, "mc0", "quicksaves")) if rc == 0 else []
        check(rc == 0 and out.get("quick") == 1 and len(there) == 1 and files_of(back, city) == before, "%s: and in, beside the saves: %r" % (city, out))
        rc, out = cli(exe, own, "export", os.path.join(out_dir, city + "-q.zip"), card=card)
        fresh = os.path.join(work, "stories_quick_" + city)
        os.makedirs(fresh)
        rc2, out2 = cli(exe, fresh, "import", os.path.join(out_dir, city + "-q.zip"), card=card)
        check(rc == 0 and rc2 == 0 and out2.get("saves") == 2 and out2.get("quick") == 1, "%s: a zip of everything has them too: %r" % (city, out2))
    # the other city's saves: refused in every form, named, and nothing is touched
    for city, other in (("lcs", "vcs"), ("vcs", "lcs")):
        data = new_card(city + "_other", city, {CITIES[city][5]: stories_save(city)})
        before = files_of(data, city)
        for (whose, form), path in sorted(packed.items()):
            if whose != other:
                continue
            rc, out = cli(exe, data, "import", path, card=stories_card(city))
            check(rc != 0 and out.get("error") == "other_title" and CITIES[other][3] in out.get("message", ""), "%s refuses %s's %s: %r" % (city, other, form, out))
        check(files_of(data, city) == before and os.listdir(os.path.join(data, "mc0")) == [CITIES[city][0]] and not os.path.exists(os.path.join(data, "backups")),
              "%s: nothing changed, no backup was needed" % city)


def fromhost(name):
    return name.replace("%3A", ":").replace("%2E", ".")


def run_transfer(exe, work):
    """A native phone export must reach the correct empty card without importing anything else."""
    from pathlib import Path
    base = Path(work) / "transfer"
    base.mkdir()
    projects = base / "projects"
    sa = projects / "sa/userdata/mc0"
    lcs = projects / "stories/userdata-lcs/mc0"
    vcs = projects / "stories/userdata/mc0"
    lf, vf = (CITIES[k][0] for k in ("lcs", "vcs"))
    ln, vn = (CITIES[k][5] for k in ("lcs", "vcs"))
    sn = "1  Into the Country.b"
    body = make_save("Into the Country")
    slot = body[:-4] + struct.pack("<I", sum(body[:-4]))
    first, second = stories_save("lcs"), stories_save("vcs")
    quick = slot + b"\nSA-QUICKSAVE 1\nkind=quick\ntime=100\n"
    check_only, install = "verify-saves-only", "import-saves-only"

    def put(path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def fixture(name, entries):
        path = base / (name + ".zip")
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            for key, data in entries:
                z.writestr(key, data, compress_type=zipfile.ZIP_STORED if len(data) < 64 else zipfile.ZIP_DEFLATED)
        return path

    # Generate both formats with the same native writer the Android launchers use.
    data = base / "old-sa"
    put(data / "mc0" / FOLDER / sn, slot)
    put(data / "mc0" / FOLDER / "icon.sys", b"PS2D")
    put(data / "mc0/quicksaves/quick-20261226-090000.sav", quick)
    put(data / "playtime.json", b'{"seconds":100}')
    original = base / "original.zip"
    check(cli(exe, data, "export", original)[0] == 0, "transfer: native SA export")
    put(base / "lcs/mc0" / lf / ln, first)
    put(base / "vcs/mc0" / vf / vn, second)
    put(base / "vcs/mc0/quicksaves/q1.sav", second + b"\nVCS-QUICKSAVE 1\nkind=quick\ntime=100\n")
    both = base / "both.zip"
    check(cli(exe, base / "lcs", "export-both", "lcs", "vcs", base / "vcs", both, card=stories_card("lcs"))[0] == 0,
          "transfer: native Stories export")
    before = original.read_bytes()
    for path in (original, both):
        check(cli(exe, projects, check_only, path)[0] == 0, "transfer: verify " + path.name)
    check(not projects.exists(), "transfer: verify creates no destination")

    ordinary = (FOLDER + "/" + sn, slot)
    bad = [
        [(lf + "/" + ln, first[:-1] + bytes([first[-1] ^ 1]))],
        [("lcs/mc0/" + vf + "/" + vn, second)], [(lf + "/" + ln, second)],
        [ordinary, ("quicksaves/q.sav", second + b"\nVCS-QUICKSAVE 1\n")],
        [ordinary, ("../unsafe", b"x")], [ordinary, ("sa.ini", b"x")],
        [ordinary, (FOLDER + "/1  Other.b", slot)], [ordinary, (FOLDER + "/.ps2x-order", b"../sa.ini")],
        [ordinary, (FOLDER + "/loader.so", b"x")], [("playtime.json", b"{}")],
        [(ordinary[0], slot[:5] + struct.pack("<I", 0x35DA8175) + slot[9:])],
        [ordinary, ("vcs/mc0/" + vf + "/" + vn, second)], [ordinary, (FOLDER + "/./x", b"x")],
        [ordinary, (FOLDER + "/icon.sys", b"x"), (FOLDER + "/ICON.SYS", b"x")],
    ]
    for n, entries in enumerate(bad):
        check(cli(exe, projects, install, fixture("bad", entries))[0] != 0, "transfer: refuse invalid input %d" % n)
    truncated = base / "truncated.zip"
    truncated.write_bytes(both.read_bytes()[:-30])
    check(cli(exe, projects, install, truncated)[0] != 0 and not projects.exists(), "transfer: reject truncated ZIP")
    check(cli(exe, projects, check_only, fixture("quick", [(FOLDER + "/.ps2x-order", b""), ("quicksaves/q.sav", quick)]))[0] == 0,
          "transfer: quick saves only")
    check(cli(exe, projects, check_only, fixture("backup", [("mc0/" + ordinary[0], slot), ("backup.json", b"{}")]))[0] == 0,
          "transfer: local backup layout")
    sa.mkdir(parents=True)
    put(projects / "sa/sa.ini", b"keep=1")
    put(sa.parent / "playtime.json", b"keep")
    check(cli(exe, projects, install, original)[0] == 0, "transfer: existing empty SA card")
    check((sa / FOLDER / sn).read_bytes() == slot and (sa / FOLDER / ".ps2x-order").is_file(), "transfer: SA slot and order")
    check((sa / "quicksaves/quick-20261226-090000.sav").read_bytes() == quick, "transfer: SA quick save")
    check((projects / "sa/sa.ini").read_bytes() == b"keep=1" and (sa.parent / "playtime.json").read_bytes() == b"keep"
          and original.read_bytes() == before, "transfer: settings, playtime and archive unchanged")
    check(cli(exe, projects, install, original)[1].get("error") == "occupied", "transfer: no repeat overwrite")
    put(vcs / "existing", b"old slot")
    check(cli(exe, projects, install, both)[1].get("error") == "occupied" and not lcs.exists(),
          "transfer: preflight both cities before writing either")
    one = fixture("one", [(lf + "/" + ln, first)])
    check(cli(exe, projects, install, one)[0] == 0 and (lcs / lf / ln).read_bytes() == first
          and (vcs / "existing").read_bytes() == b"old slot", "transfer: independent LCS import")
    fresh = base / "fresh"
    check(cli(exe, fresh, install, both)[0] == 0 and (fresh / lcs.relative_to(projects) / lf / ln).read_bytes() == first
          and (fresh / vcs.relative_to(projects) / vf / vn).read_bytes() == second, "transfer: both city folders")
    old = fixture("old", [("vcs/mc0/" + vf + "/" + vn, second), ("README.txt", b"Backup of the memory cards")])
    check(cli(exe, base / "old", install, old)[0] == 0 and not (base / "old/stories/userdata-lcs").exists(),
          "transfer: old Android single-city backup")
    if os.name != "nt":
        (base / "linked").symlink_to(fresh, target_is_directory=True)
        check(cli(exe, base / "linked", install, original)[0] != 0 and not (fresh / "sa").exists(), "transfer: no symlink writes")


def main():
    keep = "--keep" in sys.argv
    exe = build_cli(os.path.join(ROOT, "build", "saves_native_check"))
    work = tempfile.mkdtemp(prefix="saves_check_")
    try:
        run(exe, work)
        run_stories(exe, work)
        run_both(exe, work)
        run_transfer(exe, work)
    finally:
        if not keep:
            shutil.rmtree(work, ignore_errors=True)
    print("[saves-native] %d checks, %d failed" % (checks, len(failures)))
    sys.exit(1 if failures else 0)


def run(exe, work):
    src = os.path.join(work, "src")
    os.makedirs(src)

    def new_data(name):
        d = os.path.join(work, name)
        os.makedirs(d)
        return d

    # 1. a raw save into an empty card; the order file is written
    d = new_data("d1")
    raw = os.path.join(src, "1  Into the Country.b")
    open(raw, "wb").write(make_save("Into the Country"))
    rc, out = cli(exe, d, "import", raw)
    check(rc == 0 and out.get("imported") == ["1  Into the Country.b"], "raw save imported: %r" % out)
    check(card_files(d) == [".ps2x-order", "1  Into the Country.b"], "raw save: files %r" % card_files(d))
    check(order(d) == ["1  Into the Country.b"], "raw save: order %r" % order(d))
    check(not out.get("backup"), "no backup when there was no card")

    # 2. the same save again: not added twice, and the card was backed up first
    rc, out = cli(exe, d, "import", raw)
    check(rc == 0 and out.get("imported") == [] and out.get("skipped"), "same save twice: %r" % out)
    check(card_files(d).count("1  Into the Country.b") == 1 and len(card_files(d)) == 2, "same save twice: files")

    # 3. a PC-named save keeps its slot (GTASAsf8.b -> 8), the title names the file
    pc = os.path.join(src, "GTASAsf8.b")
    open(pc, "wb").write(make_save("End Of The Line", 5))
    rc, out = cli(exe, d, "import", pc)
    check(rc == 0 and out.get("imported") == ["8  End Of The Line.b"], "PC-named save: %r" % out)
    check(out.get("backup", "").startswith("before-import-"), "an import backs the card up first: %r" % out.get("backup"))
    check(os.path.isfile(os.path.join(d, "backups", out["backup"] + ".zip")), "the backup zip exists")
    check(order(d) == ["1  Into the Country.b", "8  End Of The Line.b"], "order after two saves %r" % order(d))
    before = open(os.path.join(d, "mc0", FOLDER, "1  Into the Country.b"), "rb").read()
    check(before == make_save("Into the Country"), "the first save is untouched")

    # 4. refused: wrong size, wrong header, a not-a-save folder
    bad = os.path.join(src, "short.b")
    open(bad, "wb").write(b"BLOCK" + b"\0" * 1000)
    rc, out = cli(exe, d, "import", bad)
    check(rc != 0 and out.get("error") == "no_save" and "1005 bytes" in out.get("message", ""), "short file refused: %r" % out)
    bad2 = os.path.join(src, "nohdr.b")
    open(bad2, "wb").write(b"XXXXX" + b"\0" * (SIZE - 5))
    rc, out = cli(exe, d, "import", bad2)
    check(rc != 0 and "header" in out.get("message", ""), "wrong header refused: %r" % out)
    real_pc = os.path.join(src, "GTASAsf3.b")
    body = bytearray(make_save("End Of The Line", 7))
    body[5:9] = struct.pack("<I", 0x35DA8175)
    open(real_pc, "wb").write(bytes(body))
    rc, out = cli(exe, d, "import", real_pc)
    check(rc != 0 and out.get("error") == "no_save" and "PC save" in out.get("message", ""), "PC save refused: %r" % out)
    rc, out = cli(exe, d, "import", os.path.join(src, "nothing-here.b"))
    check(rc != 0, "a missing file is refused")
    check(card_files(d) == [".ps2x-order", "1  Into the Country.b", "8  End Of The Line.b"], "refusals changed nothing")

    # 5. a save folder: its icon, gallery and data file come along, in the order of its .ps2x-order
    folder = os.path.join(src, "mc0", FOLDER)
    os.makedirs(folder)
    open(os.path.join(folder, "icon.sys"), "wb").write(b"PS2D" + b"\0" * 100)
    open(os.path.join(folder, "saicon.icn"), "wb").write(b"ICN" * 50)
    open(os.path.join(folder, FOLDER), "wb").write(b"d" * 1024)
    open(os.path.join(folder, "GALLERY.DAT"), "wb").write(b"g" * 4096)
    open(os.path.join(folder, "3  Hot Coffee.b"), "wb").write(make_save("Hot Coffee", 9))
    open(os.path.join(folder, "notes.txt"), "wb").write(b"not a save")
    open(os.path.join(folder, ".ps2x-order"), "w").write("icon.sys\nsaicon.icn\n%s\n3  Hot Coffee.b\nGALLERY.DAT\n" % FOLDER)
    d2 = new_data("d2")
    rc, out = cli(exe, d2, "import", folder)
    check(rc == 0 and out.get("imported") == ["3  Hot Coffee.b"], "folder import: %r" % out)
    check(order(d2) == ["icon.sys", "saicon.icn", FOLDER, "3  Hot Coffee.b", "GALLERY.DAT"], "folder import order %r" % order(d2))
    check("notes.txt" not in card_files(d2), "a file that is not the game's is never copied")
    # the parent folder (the whole mc0) works too
    d2b = new_data("d2b")
    rc, out = cli(exe, d2b, "import", os.path.join(src, "mc0"))
    check(rc == 0 and out.get("imported") == ["3  Hot Coffee.b"], "mc0 folder import: %r" % out)

    # 6. a zip of the folder (with a macOS junk entry), and a zip of one raw save
    z = os.path.join(src, "folder.zip")
    with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED) as zf:
        for n in os.listdir(folder):
            zf.write(os.path.join(folder, n), "mc0/%s/%s" % (FOLDER, n))
        zf.writestr("__MACOSX/mc0/._x", b"junk")
    d3 = new_data("d3")
    rc, out = cli(exe, d3, "import", z)
    check(rc == 0 and out.get("imported") == ["3  Hot Coffee.b"] and out.get("kind") == "zip", "zip import: %r" % out)
    check(order(d3) == order(d2), "zip import order %r" % order(d3))
    z2 = os.path.join(src, "one.zip")
    with zipfile.ZipFile(z2, "w") as zf:
        zf.write(pc, "GTASAsf8.b")
    rc, out = cli(exe, new_data("d3b"), "import", z2)
    check(rc == 0 and out.get("imported") == ["8  End Of The Line.b"], "zip of one save: %r" % out)
    z3 = os.path.join(src, "evil.zip")
    with zipfile.ZipFile(z3, "w") as zf:
        zf.writestr("../../escape.b", make_save("Evil"))
    d3c = new_data("d3c")
    rc, out = cli(exe, d3c, "import", z3)
    check(rc != 0 and "unsafe" in out.get("message", ""), "a zip with .. is refused: %r" % out)
    check(not os.path.exists(os.path.join(work, "escape.b")), "nothing escaped the card")

    # 7. a made-up memory card image (with and without spare bytes), another game's folder ignored
    files = [("icon.sys", b"PS2D" + b"\0" * 100), ("saicon.icn", b"I" * 3000), (FOLDER, b"d" * 1024),
             ("2  Mission One.b", make_save("Mission One", 3)), ("GALLERY.DAT", b"g" * 5000)]
    for ecc in (True, False):
        d4 = new_data("d4_%d" % ecc)
        card = os.path.join(src, "card%d.ps2" % ecc)
        open(card, "wb").write(make_card(files, ecc))
        rc, out = cli(exe, d4, "import", card)
        check(rc == 0 and out.get("imported") == ["2  Mission One.b"] and out.get("kind") == "memory card", "card import (ecc=%s): %r" % (ecc, out))
        check(order(d4) == ["icon.sys", "saicon.icn", FOLDER, "2  Mission One.b", "GALLERY.DAT"], "card order (ecc=%s) %r" % (ecc, order(d4)))
        check(open(os.path.join(d4, "mc0", FOLDER, "2  Mission One.b"), "rb").read() == make_save("Mission One", 3), "card save bytes (ecc=%s)" % ecc)
        check(open(os.path.join(d4, "mc0", FOLDER, "GALLERY.DAT"), "rb").read() == b"g" * 5000, "card gallery bytes (ecc=%s)" % ecc)
    blank = os.path.join(src, "blank.ps2")
    open(blank, "wb").write(b"\xff" * 8650752)
    rc, out = cli(exe, new_data("d4b"), "import", blank)
    check(rc != 0 and "empty" in out.get("message", ""), "a blank card is refused plainly: %r" % out)

    # 8. eight slots: a ninth save is refused, the card is not changed
    d5 = new_data("d5")
    for i in range(1, 9):
        p = os.path.join(src, "s%d.b" % i)
        open(p, "wb").write(make_save("Mission %d" % i, 20 + i))
        rc, out = cli(exe, d5, "import", p)
        check(rc == 0, "slot fill %d: %r" % (i, out))
    ninth = os.path.join(src, "ninth.b")
    open(ninth, "wb").write(make_save("Ninth", 99))
    rc, out = cli(exe, d5, "import", ninth)
    check(rc != 0 and out.get("error") == "slots_full", "a ninth save is refused: %r" % out)
    check(len([f for f in card_files(d5) if f.endswith(".b")]) == 8, "full card unchanged")

    # 9. export -> a zip with the folder, the saves and the order; import it into a clean data folder
    zx = os.path.join(work, "export.zip")
    rc, out = cli(exe, d, "export", zx)
    check(rc == 0 and out.get("saves") == 2, "export: %r" % out)
    names = zipfile.ZipFile(zx).namelist()
    check(sorted(names) == sorted(["%s/%s" % (FOLDER, n) for n in ["1  Into the Country.b", "8  End Of The Line.b", ".ps2x-order"]]), "export names %r" % names)
    d6 = new_data("d6")
    rc, out = cli(exe, d6, "import", zx)
    check(rc == 0 and len(out.get("imported", [])) == 2 and order(d6) == order(d), "export -> import round trip: %r / %r" % (out, order(d6)))
    # the time played goes along; an import takes the larger one, never the sum
    played = os.path.join(d, "playtime.json")
    with open(played, "w") as f:
        f.write('{"version": 1, "seconds": 7300}')
    zp = os.path.join(work, "export-played.zip")
    cli(exe, d, "export", zp)
    os.remove(played)
    for mine, want in ((None, 7300), (100, 7300), (9000, 9000)):
        d7 = os.path.join(work, "played-" + str(mine))
        os.makedirs(d7, exist_ok=True)
        legacy = os.path.join(d7, "playtime.json")
        if mine is not None:
            with open(legacy, "w") as f:
                f.write('{"version": 1, "seconds": %d}' % mine)
        rc, out = cli(exe, d7, "import", zp)
        adopted = os.path.join(d7, ".test-home", "metadata", "playtime", "sa", "legacy.json")
        with open(adopted if os.path.exists(adopted) else legacy) as f:
            got = json.load(f)["seconds"]
        check(rc == 0 and got == want, "time played: %r here, 7300 in the zip -> %r" % (mine, got))
    # export into a folder names the file itself
    ed = os.path.join(work, "exports")
    os.makedirs(ed)
    rc, out = cli(exe, d, "export", ed)
    check(rc == 0 and os.path.basename(out.get("path", "")).startswith("GTASA-saves-"), "export into a folder: %r" % out)
    rc, out = cli(exe, new_data("empty"), "export", os.path.join(work, "x.zip"))
    check(rc != 0 and out.get("error") == "no_card", "export with nothing to export: %r" % out)

    # 10. backup and restore, and tools/backup.py reads what the launcher made (and the other way round)
    rc, out = cli(exe, d, "backup", "mine")
    check(rc == 0 and out.get("saves") == 2, "backup: %r" % out)
    rc, lst = cli(exe, d, "list")
    check(any(b["name"] == "mine" for b in lst.get("backups", [])) and len(lst.get("saves", [])) == 2, "list: %r" % lst)
    env = dict(os.environ, SA_DATA_DIR=d, PYTHONUTF8="1")
    py = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "backup.py"), "list"], capture_output=True, text=True, env=env)
    check(py.returncode == 0 and "mine" in py.stdout and "2 saves" in py.stdout, "tools/backup.py lists the launcher's backup: %s" % py.stdout[:200])
    os.remove(os.path.join(d, "mc0", FOLDER, "8  End Of The Line.b"))
    rc, out = cli(exe, d, "restore", "mine")
    check(rc == 0 and os.path.exists(os.path.join(d, "mc0", FOLDER, "8  End Of The Line.b")), "restore: %r" % out)
    check(order(d) == ["1  Into the Country.b", "8  End Of The Line.b"], "restore keeps the order %r" % order(d))
    shutil.rmtree(os.path.join(d, "mc0"))
    py = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "backup.py"), "restore", "mine", "--force"], capture_output=True, text=True, env=env)
    check(py.returncode == 0 and os.path.exists(os.path.join(d, "mc0", FOLDER, "1  Into the Country.b")), "tools/backup.py restores the launcher's backup: %s" % py.stdout[-200:])
    # and the other way: a backup made by Python restores natively
    pyb = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "backup.py"), "create", "--name", "frompy"], capture_output=True, text=True, env=env)
    shutil.rmtree(os.path.join(d, "mc0"))
    rc, out = cli(exe, d, "restore", "frompy")
    check(pyb.returncode == 0 and rc == 0 and os.path.exists(os.path.join(d, "mc0", FOLDER, "8  End Of The Line.b")), "a Python backup restores natively: %r" % out)
    # free roam's card: an older backup leaves it alone, one that holds it brings it back (both programs)
    free = os.path.join(d, "mc0_freeroam", FOLDER, "1  In the beginning.b")
    os.makedirs(os.path.dirname(free))
    for how in ("the launcher", "tools/backup.py"):
        def again(name, how=how):
            if how == "the launcher":
                return cli(exe, d, "restore", name)[0]
            return subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "backup.py"), "restore", name, "--force"], capture_output=True, env=env).returncode
        with open(free, "wb") as f:
            f.write(b"first")
        cli(exe, d, "backup", "with-free-roam")
        with open(free, "wb") as f:
            f.write(b"second")
        check(again("frompy") == 0 and open(free, "rb").read() == b"second", "%s: a backup without free roam's card leaves it alone" % how)
        check(again("with-free-roam") == 0 and open(free, "rb").read() == b"first", "%s: one with it restores it" % how)
    rc, out = cli(exe, d, "restore", "../evil")
    check(rc != 0, "a backup name with a path is refused")

    run_formats(exe, work, src, d, d2, d5, new_data)


MAX_SAMPLES = os.environ.get("SA_MAX_SAMPLES") or os.path.join(ROOT, "internal", "local-data", "save-samples", "ps2-max")  # real community .max files (private, optional)


def run_max(exe, work, new_data):
    """12. .max import (read only): the C++ LZARI decoder against tools/ps2max_parse.py on real files, when they are there."""
    if not os.path.isdir(MAX_SAMPLES):
        print("[saves-native] no real .max samples in %s: the .max import is not checked" % MAX_SAMPLES)
        return
    seen = set()
    for n in sorted(os.listdir(MAX_SAMPLES)):
        if not n.endswith(".max"):
            continue
        blob = open(os.path.join(MAX_SAMPLES, n), "rb").read()
        if blob in seen:
            continue  # the same file twice under two ids
        seen.add(blob)
        scratch = os.path.join(work, "sample_" + n)
        open(scratch, "wb").write(blob)
        folder, files = ps2max_parse.parse_max(blob)
        saves = [(fn, b) for fn, b in files if fn.endswith(".b")]
        d = new_data("max_" + n)
        rc, out = cli(exe, d, "import", scratch)
        check(rc == 0 and out.get("kind") == "max file" and sorted(out.get("imported", [])) == sorted(fn for fn, _ in saves), "%s imports: %r" % (n, out))
        check(all(b[5:9] == struct.pack("<I", VERSION) and len(b) == SIZE for _, b in saves), "%s: the saves carry the game's version word" % n)
        check(all(card_bytes(d, fn) == b for fn, b in files if fn.endswith(".b") or fn.endswith(".icn") or fn == "icon.sys" or fn == FOLDER),
              "%s: the C++ decoder and the Python one agree on every file" % n)
        rc, out = cli(exe, d, "import", scratch)
        check(rc == 0 and out.get("imported") == [], "%s again: nothing added twice: %r" % (n, out))
        # refusals: cut off, a bad header, another game's folder
        open(scratch + ".cut.max", "wb").write(blob[:len(blob) // 3])
        rc, out = cli(exe, new_data("max_cut_" + n), "import", scratch + ".cut.max")
        check(rc != 0, "%s cut off is refused: %r" % (n, out))
        bad = bytearray(blob)
        bad[0x54:0x58] = struct.pack("<I", 100000)
        open(scratch + ".bad.max", "wb").write(bytes(bad))
        rc, out = cli(exe, new_data("max_bad_" + n), "import", scratch + ".bad.max")
        check(rc != 0, "%s with a bad file count is refused: %r" % (n, out))
        other = bytearray(blob)
        other[0x10:0x30] = b"BESLES-52541GTA50000".ljust(32, b"\0")
        open(scratch + ".other.max", "wb").write(bytes(other))
        rc, out = cli(exe, new_data("max_other_" + n), "import", scratch + ".other.max")
        check(rc != 0 and "another game" in out.get("message", ""), "%s of another game is refused: %r" % (n, out))


CBS_SAMPLES = os.environ.get("SA_CBS_SAMPLES") or os.path.join(ROOT, "internal", "local-data", "save-samples", "ps2-cbs")  # real CodeBreaker files (private, optional)


def make_cbs(folder, files, packed_size=True):
    """a CodeBreaker .cbs as its writers make it (ps2cbs_parse.py has the layout): the files, zlib, RC4 with the fixed table"""
    import zlib
    body = b"".join(b"\0" * 16 + struct.pack("<II", len(data), 0x8497) + b"\0" * 8 + name.encode().ljust(32, b"\0") + data for name, data in files)
    packed = ps2cbs_parse.rc4(zlib.compress(body))
    head = bytearray(ps2cbs_parse.HEADER)
    head[0:4] = b"CFU\0"
    struct.pack_into("<4I", head, 4, 0x1F40, ps2cbs_parse.HEADER, len(body), len(packed) if packed_size else 0)
    head[0x14:0x34] = folder.encode().ljust(32, b"\0")
    head[0x5C:0x5C + 8] = b"Made up\0"
    return bytes(head) + packed


def make_psv(folder, files, kind=2):
    """a PS2 save as a PlayStation 3 exports it (saves_formats.cpp has the layout; the signature is zeros here)"""
    entry = lambda name, size, mode: struct.pack("<8s8sII32s", b"", b"", size, mode, name.encode())
    at = 0x40 + 40 + 56 + 60 * len(files)
    head = struct.pack("<4sI40s8xII", b"\0VSP", 0, b"", 0x2C, kind) + struct.pack("<10I", *([0] * 9), len(files)) + entry(folder, len(files) + 2, 0x8427)
    body = b""
    for name, data in files:
        head += entry(name, len(data), 0x8497) + struct.pack("<I", at + len(body))
        body += data
    return head + body


def run_psv(exe, work, new_data):
    """.psv import (read only): a made-up PlayStation 3 export and its refusals."""
    files = [("icon.sys", b"PS2D" + b"i" * 960), ("2  Made Up.b", make_save("Made Up", 5)), ("notes.txt", b"x")]
    path = os.path.join(work, "BASLUS-20946474.PSV")

    def go(name, blob):
        with open(path, "wb") as f:
            f.write(blob)
        d = new_data(name)
        return (d,) + cli(exe, d, "import", path)

    d, rc, out = go("psv", make_psv(FOLDER, files))
    check(rc == 0 and out.get("kind") == "psv file" and out.get("imported") == ["2  Made Up.b"], "psv imports: %r" % out)
    check(card_bytes(d, "2  Made Up.b") == files[1][1] and "notes.txt" not in card_files(d), "psv: the save is byte for byte, the stray file left out")
    whole = make_psv(FOLDER, files)
    for name, blob, word in (("psv_ps1", make_psv(FOLDER, files, kind=1), "PS1"), ("psv_other", make_psv("BESLES-00000OTHER", files), "another game"),
                             ("psv_cut", whole[:len(whole) // 2], "damaged"), ("psv_short", whole[:200], "damaged"), ("psv_tiny", whole[:20], "not a")):
        d, rc, out = go(name, blob)
        check(rc != 0 and word in out.get("message", "") and not card_files(d), "%s is refused: %r" % (name, out))
    run_bad_psv(exe, work, new_data, whole, files)
    # a city's save goes to that city
    folder, _, _, _, _, host = CITIES["vcs"]
    with open(path, "wb") as f:
        f.write(make_psv(folder, [("icon.sys", b"PS2D"), ("icon", b"i"), (folder, b"d"), ("1 Soldier", stories_save("vcs"))]))
    d = new_data("psv_vcs")
    rc, out = cli(exe, d, "import", path, card=stories_card("vcs"))
    check(rc == 0 and out.get("saves") == 1 and os.path.isfile(os.path.join(d, "mc0", folder, host)), "psv: a Vice City Stories save: %r" % out)
    rc, out = cli(exe, new_data("psv_lcs"), "import", path, card=stories_card("lcs"))
    check(rc != 0 and out.get("error") == "other_title", "psv: refused in the other city: %r" % out)
    # a game that does not take .psv files (core/game.h psvSaves off): a file like any other, no save in it, nothing written
    for name, blob, card in (("sa", whole, None), ("city", open(path, "rb").read(), stories_card("vcs"))):
        d = new_data("psv_off_" + name)
        write_psv(path, blob)
        before = everything(work)
        rc, out = cli(exe, d, "import", path, card=card, psv=False)
        check(rc == 1 and "no_save" in str(out) and ".psv" not in str(out) and everything(work) == before, "psv off, %s: refused as main did: %r" % (name, out))


def everything(folder):
    """every file and folder below, with its bytes"""
    out = {}
    for at, dirs, names in os.walk(folder):
        out.update((os.path.relpath(os.path.join(at, n), folder), None) for n in dirs)
        for n in names:
            with open(os.path.join(at, n), "rb") as f:
                out[os.path.relpath(os.path.join(at, n), folder)] = f.read()
    return out


def run_bad_psv(exe, work, new_data, whole, files):
    """.psv files made to do harm: each refused with a sentence, and nothing written or changed anywhere in the test's folder."""
    first = 0x40 + 40 + 56 # the first file's entry: size at +16, mode +20, name +24 (32 bytes), place +56
    count = first - 60

    def put(at, data, blob=whole):
        return blob[:at] + data + blob[at + len(data):]

    def named(raw):
        return put(first + 24, raw[:32].ljust(32, b"\0"))
    u32 = lambda v: struct.pack("<I", v)
    top = 0xFFFFFFFF
    size, place = first + 16, first + 56
    same = put(first + 60 + 24, b"icon.sys".ljust(32, b"\0"))
    bad = [("count 0", put(count, u32(0))), ("count too high", put(count, u32(601))), ("count wraps", put(count, u32(top))), ("count past the end", put(count, u32(500))),
           ("size past the end", put(size, u32(len(whole)))), ("size wraps", put(size, u32(top))), ("place past the end", put(place, u32(len(whole) + 1))),
           ("place wraps", put(place, u32(top))), ("size and place wrap to a good sum", put(place, u32(top - 99), put(size, u32(100)))),
           ("place in the header", put(place, u32(0))), ("a folder in it", put(first + 20, u32(0x8427))), ("two files of one name", same),
           ("sizes that share bytes", put(first + 60 + 56, u32(first + 60 * len(files)), put(first + 60 + 16, u32(len(whole) - first - 60 * len(files))))),
           ("no name", named(b"")), ("NUL first", named(b"\0../../evil")), ("up", named(b"..")), ("here", named(b".")), ("../", named(b"../../evil")),
           ("root /", named(b"/tmp/evil")), ("back slash", named(b"..\\..\\evil")), ("drive and back slash", named(b"C:\\evil")), ("control character", named(b"a\nb")),
           ("32 characters", named(b"x" * 32)), ("folder ../", put(0x40 + 40 + 24, b"../../evil".ljust(32, b"\0"))), ("folder C:", put(0x40 + 40 + 24, b"C:\\evil".ljust(32, b"\0"))),
           ("folder without a name", put(0x40 + 40 + 24, bytes(32)))]
    bad += [("cut to %d bytes" % n, whole[:n]) for n in (0, 4, 63, first - 1, first, first + 59, len(whole) - 1)]
    path = os.path.join(work, "bad.psv")
    d = new_data("psv_bad")
    check(cli(exe, d, "import", write_psv(path, whole))[0] == 0, "psv: a card with a save first")
    for name, blob in bad:
        write_psv(path, blob)
        before = everything(work)
        rc, out = cli(exe, d, "import", path)
        check(rc not in (0, None) and rc > 0 and out.get("message"), "psv, %s: refused with a sentence: %s %r" % (name, rc, out))
        check(everything(work) == before, "psv, %s: nothing written, nothing changed" % name)
    # what stays allowed: a colon (real names have it, "1: In the beginning"), and what stands behind the name's end is never looked at
    folder, _, _, _, _, _ = CITIES["vcs"]
    own = [("icon.sys", b"PS2D"), ("icon", b"i"), (folder, b"d"), ("1:evil", stories_save("vcs"))]
    d = new_data("psv_colon")
    blob = make_psv(folder, own)
    blob = put(first + 24, b"icon.sys\0../../evil", blob)
    before = everything(work)
    rc, out = cli(exe, d, "import", write_psv(path, blob), card=stories_card("vcs"))
    names = sorted(n for n in os.listdir(os.path.join(d, "mc0", folder)) if n[0] != ".") if rc == 0 else []
    check(names == sorted(["1%3Aevil", "icon.sys", "icon", folder]), "psv: a colon is written as %%3A inside the card's folder, the rest of a name field is ignored: %r %r" % (names, out))
    others = [n for n in everything(work) if n not in before and "evil" in os.path.basename(n) and os.path.basename(n) != "1%3Aevil"]
    check(not others, "psv: no file of such a name anywhere else: %r" % others)


def write_psv(path, blob):
    with open(path, "wb") as f:
        f.write(blob)
    return path


def run_cbs(exe, work, new_data):
    """13. .cbs import (read only): a made-up CodeBreaker file, its refusals, and real files when they are there."""
    files = [("icon.sys", b"PS2D" + b"\0" * 960), ("2  Made Up.b", make_save("Made Up", 7)), ("5  Also Made Up.b", make_save("Also Made Up", 9)),
             ("notes.txt", b"not the game's")]
    blob = make_cbs(FOLDER, files)
    check(ps2cbs_parse.parse_cbs(blob)[2] == files, "cbs: the Python reader reads the made-up file back")
    path = os.path.join(work, "made.cbs")
    open(path, "wb").write(blob)
    d = new_data("cbs")
    rc, out = cli(exe, d, "import", path)
    check(rc == 0 and out.get("kind") == "cbs file" and sorted(out.get("imported", [])) == ["2  Made Up.b", "5  Also Made Up.b"], "cbs imports: %r" % out)
    check(all(card_bytes(d, n) == b for n, b in files[1:3]) and "notes.txt" not in card_files(d), "cbs: the saves are byte for byte, the stray file left out")
    rc, out = cli(exe, d, "import", path)
    check(rc == 0 and out.get("imported") == [], "cbs again: nothing added twice: %r" % out)
    # a packed size of 0 (the rest of the file), under another name: the content decides
    other_name = os.path.join(work, "made.bin")
    open(other_name, "wb").write(make_cbs(FOLDER, files, packed_size=False))
    rc, out = cli(exe, new_data("cbs_nosize"), "import", other_name)
    check(rc == 0 and out.get("kind") == "cbs file" and len(out.get("imported", [])) == 2, "cbs without its packed size, named .bin: %r" % out)
    # refusals: cut off, damaged, another game's folder, nothing of this game in it
    for label, bad in (("cut off", blob[:len(blob) // 2]), ("damaged", blob[:0x140] + bytes(b ^ 0x55 for b in blob[0x140:])),
                       ("another game", make_cbs("BESLES-52541GTA50000", files)), ("bad size", blob[:12] + struct.pack("<I", 1 << 30) + blob[16:])):
        bp = os.path.join(work, "bad_%s.cbs" % label.replace(" ", "_"))
        open(bp, "wb").write(bad)
        rc, out = cli(exe, new_data("cbs_" + label.replace(" ", "_")), "import", bp)
        check(rc != 0 and (label != "another game" or "another game" in out.get("message", "")), "cbs %s is refused: %r" % (label, out))
    if not os.path.isdir(CBS_SAMPLES):
        print("[saves-native] no real .cbs samples in %s: only the made-up one was checked" % CBS_SAMPLES)
        return
    for n in sorted(os.listdir(CBS_SAMPLES)):
        if n.endswith(".cbs"):
            folder, _, real = ps2cbs_parse.parse_cbs(open(os.path.join(CBS_SAMPLES, n), "rb").read())
            if folder == FOLDER:
                rc, out = cli(exe, new_data("cbs_real_" + n), "import", os.path.join(CBS_SAMPLES, n))
                check(rc == 0 and sorted(out.get("imported", [])) == sorted(fn for fn, _ in real if fn.endswith(".b")), "%s imports: %r" % (n, out))


def card_bytes(data, name):
    return open(os.path.join(data, "mc0", FOLDER, name), "rb").read()


def run_formats(exe, work, src, d, d2, d5, new_data):
    """11. one save as a zip / .psu, the card as a memory card image, and the .psu import (docs/SAVES.md)."""
    hot = "3  Hot Coffee.b"
    support = ["icon.sys", "saicon.icn", FOLDER]
    ex = os.path.join(work, "one")
    os.makedirs(ex)

    # one save as a folder zip: its icon files and data file along, no gallery, no other save; importing it gives the same save
    rc, out = cli(exe, d2, "export-save", hot, ex, "zip")
    check(rc == 0 and out.get("saves") == 1 and out.get("path", "").endswith(".zip"), "export one save (zip): %r" % out)
    names = sorted(zipfile.ZipFile(out["path"]).namelist()) if rc == 0 else []
    check(names == sorted("%s/%s" % (FOLDER, n) for n in support + [hot, ".ps2x-order"]), "one-save zip names %r" % names)
    dz = new_data("e_zip")
    rc, out2 = cli(exe, dz, "import", out["path"])
    check(rc == 0 and out2.get("imported") == [hot], "one-save zip re-imports: %r" % out2)
    check(card_bytes(dz, hot) == card_bytes(d2, hot), "one-save zip: the save is byte-identical")
    check(order(dz) == support + [hot], "one-save zip: card order %r" % order(dz))
    check("GALLERY.DAT" not in card_files(dz), "one-save zip: no gallery")

    # the same as .psu: 512-byte entries, every file padded to 1024; the independent parser reads it; re-import
    rc, out = cli(exe, d2, "export-save", hot, os.path.join(ex, "mine"), "psu")
    check(rc == 0 and out.get("path", "").endswith("mine.psu"), "export one save (psu), the extension is added: %r" % out)
    psu = open(out["path"], "rb").read()
    folder, files = ps2card_parse.parse_psu(psu)
    check(folder == FOLDER and [n for n, _ in files] == support + [hot], "psu: folder %r files %r" % (folder, [n for n, _ in files]))
    check(dict(files)[hot] == card_bytes(d2, hot) and dict(files)["saicon.icn"] == b"ICN" * 50, "psu: the files' bytes")
    check(len(psu) == 512 * 3 + sum(512 + (len(b) + 1023) // 1024 * 1024 for _, b in files), "psu: size is entries + 1024-padded data")
    dp = new_data("e_psu")
    rc, out2 = cli(exe, dp, "import", out["path"])
    check(rc == 0 and out2.get("imported") == [hot] and out2.get("kind") == "psu file", "psu imports: %r" % out2)
    check(card_bytes(dp, hot) == card_bytes(d2, hot) and order(dp) == support + [hot], "psu import: identical save, order %r" % order(dp))
    odd = os.path.join(work, "odd.bin")  # the content is enough, the name does not matter
    shutil.copy(out["path"], odd)
    rc, out2 = cli(exe, new_data("e_psu2"), "import", odd)
    check(rc == 0 and out2.get("imported") == [hot], "psu found by its content: %r" % out2)
    rc, out = cli(exe, d2, "export-save", hot, ex, "psu")
    check(rc == 0 and os.path.basename(out.get("path", "")) == "GTASA-save-3_Hot_Coffee-%s.psu" % __import__("time").strftime("%Y%m%d"), "psu into a folder is named after the save: %r" % out)

    # psu refusals: another game's folder, a cut-off file, one with ../ in a name
    other = bytearray(psu)
    other[0x40:0x40 + 32] = FOLDER.replace("BASLUS-20946", "BESLES-52541").encode().ljust(32, b"\0")
    p = os.path.join(work, "other.psu")
    open(p, "wb").write(bytes(other))
    rc, out = cli(exe, new_data("e_p1"), "import", p)
    check(rc != 0 and "another game" in out.get("message", ""), "a .psu of another game is refused: %r" % out)
    p = os.path.join(work, "cut.psu")
    open(p, "wb").write(psu[:512 * 3 + 600])
    rc, out = cli(exe, new_data("e_p2"), "import", p)
    check(rc != 0 and "cut off" in out.get("message", ""), "a cut-off .psu is refused: %r" % out)
    evil = bytearray(psu)
    evil[512 * 3 + 0x40:512 * 3 + 0x40 + 32] = b"../../escape.b".ljust(32, b"\0")
    p = os.path.join(work, "evil.psu")
    open(p, "wb").write(bytes(evil))
    rc, out = cli(exe, new_data("e_p3"), "import", p)
    check(rc != 0 and not os.path.exists(os.path.join(work, "escape.b")), "a .psu with a path in a name is refused: %r" % out)
    p = os.path.join(work, "empty.psu")
    open(p, "wb").write(b"")
    rc, out = cli(exe, new_data("e_p4"), "import", p)
    check(rc != 0, "an empty .psu is refused: %r" % out)

    # a quick save (docs/SAVES.md): the game's bytes and our lines behind them; exported as a plain save that the import takes
    dq = new_data("e_quick")
    quick = bytearray(make_save("Big Smoke"))
    quick[-4:] = struct.pack("<I", sum(quick[:-4]))
    os.makedirs(os.path.join(dq, "mc0", "quicksaves"))
    name = os.path.join(dq, "mc0", "quicksaves", "auto-20261215-120000.sav")
    with open(name, "wb") as f:
        f.write(bytes(quick) + b"\nSA-QUICKSAVE 1\nkind=auto\ntime=1765800000\ntitle=Big Smoke\nplace=Ganton\n")
    qx = os.path.join(work, "quick-out")
    os.makedirs(qx)
    rc, out = cli(exe, dq, "export-quick", os.path.basename(name), qx)
    check(rc == 0 and open(out["path"], "rb").read() == bytes(quick) and "autosave" in os.path.basename(out["path"]), "a quick save exports as the game's own file: %r" % out)
    if rc == 0:
        rc, out = cli(exe, new_data("e_quick2"), "import", out["path"])
        check(rc == 0 and len(out.get("imported", [])) == 1, "... which the import takes: %r" % out)
    # the whole export takes the quick saves along, the import puts them back beside those that are there, never into a slot
    d3 = new_data("e_quick3")
    with open(name, "rb") as f:
        held = f.read()
    rc, out = cli(exe, dq, "export", qx)
    check(rc == 0 and out.get("quick") == 1 and out.get("saves") == 0, "quick saves alone can be exported: %r" % out)
    qzip = out.get("path", "")
    qdir = os.path.join(d3, "mc0", "quicksaves")
    rc, out = cli(exe, d3, "import", qzip)
    back = sorted(os.listdir(qdir)) if os.path.isdir(qdir) else []
    check(rc == 0 and out.get("quick") == 1 and not out.get("imported") and len(back) == 1 and open(os.path.join(qdir, back[0]), "rb").read() == held,
          "... and come back as quick saves, byte for byte, in no slot: %r %r" % (out, back))
    rc, out = cli(exe, d3, "import", qzip)
    check(rc == 0 and out.get("quick") == 0 and sorted(os.listdir(qdir)) == back, "... once, however often they are imported: %r" % out)
    many = os.path.join(work, "many", "quicksaves")
    os.makedirs(many)
    for k in range(6):
        with open(os.path.join(many, "%d.sav" % k), "wb") as f:
            f.write(bytes(quick) + b"\nSA-QUICKSAVE 1\nkind=auto\ntime=%d\ntitle=Big Smoke\nplace=Ganton\n" % (1765800000 if k == 0 else 1765810000 + k * 60))
    with open(os.path.join(many, "odd.sav"), "wb") as f:
        f.write(bytes(quick) + b"\nSA-QUICKSAVE 1\nkind=quick\ntime=99999999999999999\ntitle=Far\n")
    broken = bytearray(held)
    broken[5000] ^= 1
    with open(os.path.join(many, "broken.sav"), "wb") as f:
        f.write(broken)
    rc, out = cli(exe, d3, "import", os.path.join(work, "many"))
    now = os.listdir(qdir)
    check(rc == 0 and out.get("quick") == 4 and set(back) < set(now) and len(now) == 5, "the three newest of a kind, what was there stays, a damaged one is left out, a mad date does no harm: %r %r" % (out, now))
    full = new_data("e_quick4")
    for k in range(8):
        one = os.path.join(work, "%d  Full.b" % (k + 1))
        with open(one, "wb") as f:
            f.write(make_save("Full", k))
        cli(exe, full, "import", one)
    rc, out = cli(exe, full, "import", qzip)
    check(rc == 0 and out.get("quick") == 1, "they need no free slot: %r" % out)
    rc, out = cli(exe, dq, "export-quick", "../quicksaves/auto-20261215-120000.sav", qx)
    check(rc != 0 and out.get("error") == "no_save", "a name with a path is refused: %r" % out)
    rc, out = cli(exe, dq, "backup", "with-quick")
    os.remove(name)
    rc2, out2 = cli(exe, dq, "restore", "with-quick")
    check(rc == 0 and rc2 == 0 and os.path.isfile(name), "a backup holds the quick saves: %r %r" % (out, out2))

    # export refusals
    rc, out = cli(exe, d2, "export-save", "9  Nothing.b", ex, "zip")
    check(rc != 0 and out.get("error") == "no_save", "a save that is not on the card: %r" % out)
    rc, out = cli(exe, d2, "export-save", "GALLERY.DAT", ex, "psu")
    check(rc != 0 and out.get("error") == "no_save", "the gallery is not a save: %r" % out)
    rc, out = cli(exe, d2, "export-save", hot, ex, "max")
    check(rc != 0 and out.get("error") == "usage", "an unknown format is refused: %r" % out)
    rc, out = cli(exe, new_data("e_empty"), "export-save", hot, ex, "zip")
    check(rc != 0, "nothing to export from an empty card")

    # the whole card as a formatted memory card image, read by the independent parser and by the import
    for label, data, saves in (("two saves", d, 2), ("icons and gallery", d2, 1), ("eight saves", d5, 8)):
        img_path = os.path.join(work, "card-%s.ps2" % label.replace(" ", "-"))
        rc, out = cli(exe, data, "export-card", img_path)
        check(rc == 0 and out.get("saves") == saves, "export card (%s): %r" % (label, out))
        img = open(img_path, "rb").read()
        check(len(img) == 8388608, "card image (%s) is 8,388,608 bytes: %d" % (label, len(img)))
        try:
            card = ps2card_parse.parse_card(img)
        except ps2card_parse.CardError as e:
            check(False, "card image (%s) fails the independent parser: %s" % (label, e))
            continue
        want = {"/%s/%s" % (FOLDER, n): card_bytes(data, n) for n in card_files(data) if not n.startswith(".")}
        check(card["names"] == want and card["dirs"] == ["/" + FOLDER], "card image (%s): the parser sees the card's files" % label)
        check(card["info"]["alloc_off"] == 41 and not card["info"]["ecc"], "card image (%s): geometry" % label)
        back = new_data("e_card_%d" % saves)
        rc, out2 = cli(exe, back, "import", img_path)
        check(rc == 0 and out2.get("kind") == "memory card" and len(out2.get("imported", [])) == saves, "card image (%s) imports: %r" % (label, out2))
        same = all(card_bytes(back, n) == card_bytes(data, n) for n in card_files(data) if n.endswith(".b") or n in support + ["GALLERY.DAT"])
        check(same and order(back) == [n for n in order(data)], "card image (%s) round trip: identical files, order %r" % (label, order(back)))
        # the form with the spare bytes after every page (what some tools write) reads too
        ecc = b"".join(img[i:i + 512] + b"\0" * 16 for i in range(0, len(img), 512))
        open(img_path + ".ecc", "wb").write(ecc)
        rc, out2 = cli(exe, new_data("e_ecc_%d" % saves), "import", img_path + ".ecc")
        check(rc == 0 and len(out2.get("imported", [])) == saves, "card image with spare bytes imports (%s)" % label)
    rc, out = cli(exe, new_data("e_nocard"), "export-card", os.path.join(work, "n.ps2"))
    check(rc != 0 and out.get("error") == "no_card", "export card with nothing on it: %r" % out)
    rc, out = cli(exe, d, "export-card", ex)
    check(rc == 0 and os.path.basename(out.get("path", "")).startswith("GTASA-memory-card-") and out["path"].endswith(".ps2"), "card image into a folder: %r" % out)

    run_max(exe, work, new_data)
    run_cbs(exe, work, new_data)
    run_psv(exe, work, new_data)

    # a name that does not fit a PS2 card (31 characters) is said plainly, for a card and a .psu
    dl = new_data("e_long")
    longname = "1  " + "A Very Long Mission Name Indeed" + ".b"
    os.makedirs(os.path.join(dl, "mc0", FOLDER))
    open(os.path.join(dl, "mc0", FOLDER, longname), "wb").write(make_save("Long"))
    rc, out = cli(exe, dl, "export-card", os.path.join(work, "long.ps2"))
    check(rc != 0 and "does not fit" in out.get("message", "") and not os.path.exists(os.path.join(work, "long.ps2")), "a long name stops the card image: %r" % out)
    rc, out = cli(exe, dl, "export-save", longname, os.path.join(work, "long.psu"), "psu")
    check(rc != 0 and "does not fit" in out.get("message", ""), "a long name stops the .psu: %r" % out)


if __name__ == "__main__":
    main()
