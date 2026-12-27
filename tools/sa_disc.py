#!/usr/bin/env python3
"""Read the user's own GTA: San Andreas (PS2) disc image: an .iso, or the same disc compressed as a .chd (tools/chd.py).

Plain ISO 9660 reader with no third-party dependencies. Used by the build
pipeline to pull the game executable out of the user's ISO and check that
it is the exact build this project was made for.

    python tools/sa_disc.py info    <iso>
    python tools/sa_disc.py check   <iso>      is it the supported disc? one line, or JSON with --json; exit 0 / 1
    python tools/sa_disc.py ls      <iso>
    python tools/sa_disc.py extract <iso> <ISO path> <out file>
    python tools/sa_disc.py elf     <iso> <out file>
"""
import hashlib
import json
import re
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import chd  # noqa: E402
import filehash  # noqa: E402

SECTOR = 2048

# The one supported build. The recompiled code only matches this executable.
GAME, TITLE, SERIAL, VERSION = "sa", "GTA: San Andreas", "SLUS-20946", "v1.03"
ELF_NAME = "SLUS_209.46"
ELF_SHA1 = "f5f1965481d93dc1ff9d25a09ccc3fab0bede3bf"
KNOWN_BUILDS = {
    ELF_SHA1: "SLUS-20946 (USA) v1.03",
}
KNOWN_GAMES = {
    "sa": {"elf": ELF_NAME, "sha1": ELF_SHA1,
           "title": "GTA: San Andreas - SLUS-20946 (USA) v1.03", "name": "San Andreas",
           "card": "BASLUS-20946GTA50000"},
}


def set_disc(game, elf_name, elf_sha1, title, serial, version):
    """The check and the commands below for another game's one disc (games/bully/tools/bully_disc.py)."""
    global GAME, TITLE, SERIAL, VERSION, ELF_NAME, ELF_SHA1, KNOWN_BUILDS, KNOWN_GAMES
    GAME, TITLE, SERIAL, VERSION, ELF_NAME, ELF_SHA1 = game, title, serial, version, elf_name, elf_sha1
    build = "%s (USA) %s" % (serial, version)
    KNOWN_BUILDS = {elf_sha1: build}
    KNOWN_GAMES = {game: {"elf": elf_name, "sha1": elf_sha1, "title": "%s - %s" % (title, build), "name": title}}


class IsoImage:
    def __init__(self, path):
        source = filehash.path_or_fd(path)
        self.f = os.fdopen(os.dup(source), "rb") if isinstance(source, int) else open(path, "rb")
        self.chd = chd.ChdFile(self.f) if chd.is_chd(self.f) else None
        pvd = self.read_sectors(16, 1)
        if len(pvd) < SECTOR:
            raise ValueError("too small for a disc image")
        if pvd[0] != 1 or pvd[1:6] != b"CD001":
            raise ValueError("not an ISO 9660 image (no primary volume descriptor)")
        self.volume_id = pvd[40:72].decode("ascii", "replace").strip()
        self.root = self._parse_record(pvd[156:190])

    def read_sectors(self, lba, count):
        if self.chd:
            return self.chd.read(lba * SECTOR, count * SECTOR)
        self.f.seek(lba * SECTOR)
        return self.f.read(count * SECTOR)

    @staticmethod
    def _parse_record(rec):
        length = rec[0]
        lba = struct.unpack_from("<I", rec, 2)[0]
        size = struct.unpack_from("<I", rec, 10)[0]
        flags = rec[25]
        name_len = rec[32]
        name = rec[33:33 + name_len].decode("ascii", "replace")
        return {"len": length, "lba": lba, "size": size, "dir": bool(flags & 2), "name": name}

    def list_dir(self, rec):
        data = self.read_sectors(rec["lba"], (rec["size"] + SECTOR - 1) // SECTOR)
        pos = 0
        while pos < len(data):
            length = data[pos]
            if length == 0:  # records never straddle sectors; skip to next one
                pos = (pos // SECTOR + 1) * SECTOR
                continue
            r = self._parse_record(data[pos:pos + length])
            pos += length
            if r["name"] in ("\x00", "\x01"):
                continue
            r["name"] = r["name"].split(";")[0]
            yield r

    def walk(self, rec=None, prefix=""):
        rec = rec or self.root
        for r in self.list_dir(rec):
            path = prefix + r["name"]
            if r["dir"]:
                yield from self.walk(r, path + "/")
            else:
                yield path, r

    def find(self, path):
        cur = self.root
        for part in path.replace("\\", "/").strip("/").upper().split("/"):
            for r in self.list_dir(cur):
                if r["name"].upper() == part:
                    cur = r
                    break
            else:
                return None
        return cur

    def read_file(self, rec):
        return self.read_sectors(rec["lba"], (rec["size"] + SECTOR - 1) // SECTOR)[:rec["size"]]


def check(iso, games=("sa",)):
    """Is `iso` the supported disc? {"ok": bool, "code": ..., "message": ..., "boot": "SLUS_209.46", "title": ...}.
    Codes: ok, not_found, not_iso, not_ps2, other_release, unsupported_build. Reads SYSTEM.CNF and the ELF only (a
    second, not a hash of the whole image)."""
    _ = games
    if not os.path.isfile(filehash.path_or_fd(iso)):
        return {"ok": False, "code": "not_found", "message": "file not found: " + iso}
    ext = os.path.splitext(iso)[1].lower()
    if ext in (".bin", ".cue", ".cso", ".zso", ".zip", ".7z", ".rar", ".gz", ".mdf", ".nrg", ".img"):
        return {"ok": False, "code": "not_iso", "message": "a %s file: the game reads .iso and .chd images only. "
                "Extract or convert it to .iso first (7-Zip for archives; maxcso for .cso)" % ext}
    try:
        img = IsoImage(iso)
    except (OSError, ValueError) as e:
        return {"ok": False, "code": "not_iso", "message": "not a readable disc image (%s)" % e}
    cnf = img.find("SYSTEM.CNF")
    boot = ""
    if cnf and not cnf["dir"]:
        m = re.search(r"BOOT2\s*=\s*cdrom0:\\?([^;\s]+)", img.read_file(cnf).decode("ascii", "replace"))
        boot = m.group(1) if m else ""
    if not boot:
        return {"ok": False, "code": "not_ps2", "message": "not a PS2 game disc (no SYSTEM.CNF)"}
    if boot.upper() != ELF_NAME:
        return {"ok": False, "code": "other_release", "boot": boot, "game": "",
                "message": "this disc is %s (%s). Only %s for the USA (%s %s) is supported" % ("another game", boot, TITLE, SERIAL, VERSION)}
    rec = img.find(ELF_NAME)
    if not rec:
        return {"ok": False, "code": "not_ps2", "boot": boot, "message": ELF_NAME + " missing from the image (a damaged copy?)"}
    sha1 = hashlib.sha1(img.read_file(rec)).hexdigest()
    if sha1 not in KNOWN_BUILDS:
        return {"ok": False, "code": "unsupported_build", "boot": boot, "sha1": sha1,
                "message": "unsupported build of the executable (sha1 %s): a modified or damaged copy?" % sha1}
    return {"ok": True, "code": "ok", "boot": boot, "sha1": sha1, "game": GAME,
            "title": TITLE + " - " + KNOWN_BUILDS[sha1],
            "message": TITLE + " - " + KNOWN_BUILDS[sha1]}


def cmd_check(iso, as_json=False, any_game=False):
    _ = any_game
    result = check(iso)
    print(json.dumps(result) if as_json else ("ok: " if result["ok"] else "error: ") + result["message"])
    sys.exit(0 if result["ok"] else 1)


def cmd_info(iso):
    img = IsoImage(iso)
    print("volume:", img.volume_id)
    rec = img.find(ELF_NAME)
    if not rec:
        sys.exit("error: %s not found on disc - is this %s (USA)?" % (ELF_NAME, TITLE))
    sha1 = hashlib.sha1(img.read_file(rec)).hexdigest()
    print("elf:", ELF_NAME, "lba", rec["lba"], "size", rec["size"])
    print("sha1:", sha1, "->", KNOWN_BUILDS.get(sha1, "UNKNOWN BUILD (unsupported)"))


def cmd_ls(iso):
    for path, r in IsoImage(iso).walk():
        print("%8d %10d %s" % (r["lba"], r["size"], path))


def cmd_extract(iso, src, out):
    img = IsoImage(iso)
    rec = img.find(src)
    if not rec or rec["dir"]:
        sys.exit("error: %s not found" % src)
    with open(out, "wb") as f:
        f.write(img.read_file(rec))


def cmd_elf(iso, out):
    img = IsoImage(iso)
    rec = img.find(ELF_NAME)
    if not rec:
        sys.exit("error: %s not found on disc - is this %s (USA)?" % (ELF_NAME, TITLE))
    data = img.read_file(rec)
    sha1 = hashlib.sha1(data).hexdigest()
    if sha1 not in KNOWN_BUILDS:
        sys.exit("error: unsupported executable build (sha1 %s)" % sha1)
    with open(out, "wb") as f:
        f.write(data)
    print("extracted %s (%s)" % (ELF_NAME, KNOWN_BUILDS[sha1]))


def main(argv):
    if len(argv) >= 3 and argv[1] == "check":
        return cmd_check(argv[2], "--json" in argv[3:], "--any" in argv[3:])
    cmds = {"info": (cmd_info, 1), "ls": (cmd_ls, 1), "extract": (cmd_extract, 3), "elf": (cmd_elf, 2)}
    if len(argv) < 2 or argv[1] not in cmds or len(argv) - 2 != cmds[argv[1]][1]:
        sys.exit(__doc__)
    fn, _ = cmds[argv[1]]
    fn(*argv[2:])


if __name__ == "__main__":
    main(sys.argv)
