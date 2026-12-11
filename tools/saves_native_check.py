#!/usr/bin/env python3
"""The launcher's native saves code (launcher/model/saves_native.cpp): import, export, backup, restore and list on scratch
folders. Standard library and a C++ compiler (with zlib) only; nothing outside the scratch folder is written, no game data
is used (the saves are made up: 202,752 bytes starting with BLOCK and the game's version word).

    python3 tools/saves_native_check.py [--keep]

Builds tests/saves_native/saves_native_cli.cpp, then checks: a raw save, a PC-named save (GTASAsf8.b -> slot 8), the same
save twice (not added twice), a PC save (refused: other version word), a save folder with its icon, gallery and order file, a zip of one, a made-up PS2 memory card
image (with spare bytes), saves that are refused (wrong size, wrong header, a zip with ../), a full card (8 slots), the backup
every import makes, export -> import round trip, restore, and that tools/backup.py lists and restores a backup the launcher
made. Exits non-zero on a difference.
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
import ps2max_parse  # noqa: E402
from sa_paths import ROOT  # noqa: E402

SOURCES = ["tests/saves_native/saves_native_cli.cpp", "launcher/model/saves_native.cpp", "launcher/model/saves_formats.cpp", "launcher/model/mods_native.cpp",
           "launcher/model/json.cpp", "src/debug/bundle.cpp", "src/debug/scrub.cpp", "src/game/sa_mod_install.cpp"]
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
    return headless.build_test("saves_native_check", SOURCES, "saves_native_cli", out_dir=out_dir, includes=("launcher",),
                               deps=("launcher/model/saves_native.h", "launcher/model/saves_formats.h","launcher/model/mods_native.h", "src/util/*.h"),
                               flags=("-std=c++20", "-O1", "-Wall", "-Wextra", "-Wno-deprecated-declarations", "-DSA_MODS_ZLIB"), libs=("-lz",),
                               label="saves-native")


def make_save(title, salt=0):
    body = bytearray(SIZE)
    body[0:5] = b"BLOCK"
    body[5:9] = struct.pack("<I", VERSION)
    body[9:9 + len(title)] = title.encode()
    for i in range(200, SIZE, 997):
        body[i] = (i + salt) & 0xFF
    return bytes(body)


def cli(exe, data, *args):
    p = subprocess.run([exe, data, *args], capture_output=True, text=True)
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
def make_card(files, ecc=True, extra_folder=True):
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
    folders = [("BASLUS-20946GTA50000", files)]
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


def main():
    keep = "--keep" in sys.argv
    exe = build_cli(os.path.join(ROOT, "build", "saves_native_check"))
    work = tempfile.mkdtemp(prefix="saves_check_")
    try:
        run(exe, work)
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
