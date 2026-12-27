#!/usr/bin/env python3
"""The mods folder from outside the game: list, install, switch on / off, remove. Standard library only.

    python tools/mods.py list                      the mods, their state and kind (JSON with --progress json)
    python tools/mods.py install PATH... [--one]   .zip files, folders and single mod files into the mods folder; a .7z / .rar
                                                   is unpacked with an installed unar / 7zz / 7z / unrar / bsdtar when there is one,
                                                   else it goes to the inbox (mods/_install): the game unpacks it when it starts
                                                   (an Install Creator installer, .exe, always does; it is never run)
    python tools/mods.py enable-all | disable-all  every mod
    python tools/mods.py earlier NAME | later NAME  the load order (a later mod wins the files it shares)
    python tools/mods.py enable NAME | disable NAME   the switch the in-game manager (F6) has (mods/modmanager.ini);
                                                      several names: all of them at once (a pack's switch)
    python tools/mods.py allow NAME | revoke NAME  script access: on for every mod; revoke takes it away (modmanager.ini [allow] NAME=no_globals)
    python tools/mods.py remove NAME               moves the mod out of the mods folder into mods-removed/ beside it
    python tools/mods.py where                     prints the mods folder
    python tools/mods.py profile list|show|new|save|switch|delete|rename   named sets of mods that are on (+ load order)
    python tools/mods.py meta list|show|set|categories                     display names, categories, tags, notes, order
    python tools/mods.py snapshot list|take|restore                        the switches before each profile switch / import
    python tools/mods.py export FILE | import FILE [--dry-run]             mods_meta.json (no mod files) as .json / .zip
                                                   (tools/mod_profiles.py, docs/MOD_PROFILES.md: no mod folder is renamed)

--progress json (events for the launcher) goes before or after the command; --json prints the profile / meta / snapshot /
export / import result as one JSON document.

The mods folder is the one the game reads (src/game/sa_mods.cpp rootDirectory): SA_MODS_DIR, else mods_dir= in
build/sa.ini, else <data>/mods (<data>: tools/backup.py). `install` lays a mod out as the game's own installer does
(src/game/sa_modmgr.cpp place: wrapper folders such as "GTA San Andreas/" or a lone top folder are stripped, a
"modloader/" folder holds one mod per sub folder, a folder whose sub folders each hold mod files is a pack split into one
mod per part unless --one). It is unpacked into <mods>/.staging first and moved into place only when the layout is
known. Zip entries with absolute paths, "..", drive letters or links are refused. What fits on the disk is installed: there is
no other limit on sizes or on the number of files. A zip's big files go to the disk piece by piece: the free space is checked for what the zip's directory says before anything is written, no file gets more bytes than its entry says,
and a size or checksum that differs stops the install, which then leaves nothing. --skip PART leaves a part of a PC game folder's
modloader/ out (its folder name holds the text). --replace TEXT: when this install brings a mod whose name holds it, the mods of other
packs with it in their name are set aside (mods-removed). A .7z / .rar is unpacked by an unpacker that is already installed (unar, 7zz /
7z / 7za, unrar, bsdtar, the system's tar on macOS and Windows; looked up in PATH, run with an argument list, never a shell, nothing
downloaded; SA_MODS_EXTERNAL=0 turns it off). 7-Zip and bsdtar list it first: its names, links and sizes are checked and the free
space too before anything is written, as for a zip. One that nothing here can list is watched: it stops before the disk is full. It is unpacked into the staging
folder and checked again there; without an unpacker, or when it fails, the archive is
copied into the inbox and the game opens it with its own reader before it starts. docs/MODS.md says
what the game does with each file type.
"""
import argparse
import datetime
import errno
import json
import os
import re
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time
import zipfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import toolchain as tc  # noqa: E402
import backup  # noqa: E402  (data_dir)
import mod_status  # noqa: E402
import sa_paths  # noqa: E402  (free_bytes)

DISK_RESERVE = 1024 << 20     # left free after a big copy: the one size rule (src/core/mods/mod_limits.h; tools/imgtxd_check.py compares them)
ASK_PASSWORD = "mod_password"  # a copy with a password: the launcher asks for it and runs the command again with SA_MOD_PASSWORD set
PASSWORD_ENV = "SA_MOD_PASSWORD"  # the password goes in by this environment variable (never an argument another program can list), read once by main()
SECRET = {"password": ""}     # what the person typed; never printed, never logged, never passed to a tool in an argument
PASSWORD_TOOLS = ("7zz", "7z", "7za", "unrar")  # the unpackers that take it on stdin (unar and bsdtar want it as an argument)

DISC = {".dff", ".txd", ".col", ".ifp", ".png", ".tga", ".dds", ".bmp"}
DATA = {".ide", ".ipl", ".dat", ".cfg", ".zon", ".scm", ".fxs"}
SCRIPT = {".lua"}
PROGRAM = {".cs", ".cs3", ".cs4", ".cm", ".cleo", ".asi", ".dll", ".exe"}
AUDIO = {".wav", ".mp3", ".ogg", ".fxt", ".gxt", ".sf"}
ARCHIVE = {".img"}  # a mod's own archive: a folder with one next to its sub folders is one mod, not a pack
USEFUL = DISC | DATA | SCRIPT | PROGRAM | AUDIO | ARCHIVE
IMAGES = {".png", ".jpg", ".jpeg", ".tga", ".dds", ".bmp"}
GAME_TREE = {"models", "data", "anim", "cleo", "text", "audio", "movies", "scripts", "gta3.img", "modloader", "stream",
             "icons"}
WRAPPERS = {"gta san andreas", "gta sa", "gtasa", "gta_sa", "gta-sa", "san andreas", "mods", "mod", "files", "install",
            "game folder", "to sa folder", "modloader",
            "mpack", "mpack1", "mpack2", "mpack3", "mpack4", "mpack5", "mpack6", "mpack7", "mpack8", "mpack9"}
JUNK = {"__macosx", ".ds_store", "thumbs.db", "desktop.ini"}
STATE = "modmanager.ini"
# A whole PC game folder (a zip or folder such as "GTA San Andreas 20th Anniversary Edition": the game's own audio, models and
# data, its programs, and next to them modloader/ and CLEO/): only the two mod places are taken, the game's files are never copied.
PC_GAME_DIRS = {"audio", "models", "anim", "data", "movies", "text"}
PACK_SIDES = ("modloader", "cleo")
NATIVE = {".asi", ".dll", ".exe", ".cleo", ".bat", ".msi", ".lnk"}  # PC programs: never copied out of a game folder
NOTES = []  # what the last installs left out and why (printed by install_many)
LEFT = []   # the same as data: [{"what", "files", "bytes", "why"}] (the launcher's result card)
JOURNAL = ".install-journal.json"  # the mods an install is moving into place: a stop in the middle is undone from it
PACK = {}   # the install's pack options (--pack-id --pack-name --pack-version --leave-off --priority --skip): see pack_options()
RESULT = {}  # what the last install did besides the names: replaced mods, parts left off


class PasswordNeeded(Exception):
    """The archive has a password: none was given (wrong False) or the one given does not fit (wrong True). `hint` is what its comment
    offers, "" when it offers none."""

    def __init__(self, name, hint="", wrong=False):
        Exception.__init__(self, name)
        self.name, self.hint, self.wrong = name, hint, wrong


class UseExternal(Exception):
    """A zip whose encryption (AES) Python's zipfile cannot read: an installed 7-Zip does."""


PASSWORD_WORDS = r"(?:password|passwort|pass|pwd|parola|şifre|sifre|contraseña|senha|mot de passe|пароль|密码)"


def archive_password_hint(comment):
    """The password an archive's comment names ("Password: libertycity", "Пароль: ..."), else "". bytes or text."""
    if isinstance(comment, bytes):
        try:
            comment = comment.decode("utf-8")
        except UnicodeError:
            comment = comment.decode("cp437", "replace")
    m = re.search(r"(?i)\b" + PASSWORD_WORDS + r"\s*(?:is\s*)?[:=\-]\s*[\"'«]?([^\s\"'»]{1,64})", comment or "")
    return m.group(1) if m else ""


def password_question(e):
    name = e.name
    return ("The password does not fit %s. Try again." if e.wrong else "%s has a password.") % name


def ask_password(e):
    """No password was given (or a wrong one): in a terminal, ask for it without echo and return it; for the launcher, say so with a
    failure it turns into its password box (the hint and "wrong" ride along in the event), and stop."""
    if tc.json_progress():
        tc.event(error=ASK_PASSWORD, message=password_question(e), password_hint=e.hint, password_wrong=bool(e.wrong), password_name=e.name)
        sys.exit("error: " + password_question(e))
    if not (sys.stdin and sys.stdin.isatty()):
        sys.exit("error: %s Put the password in the environment variable %s and run it again." % (password_question(e), PASSWORD_ENV))
    import getpass
    return getpass.getpass("%s (password%s): " % (e.name, " [" + e.hint + "]" if e.hint else ""))


class Cancelled(SystemExit):
    """The person pressed Cancel (SIGTERM / Ctrl+C): the install stops, undoes what it moved and cleans up."""


HOLD = {"on": False, "asked": False}  # the last steps of an install run to their end: a Cancel waits until they are done


def _stop(signum, frame):
    if HOLD["on"]:
        HOLD["asked"] = True
        return
    raise Cancelled("cancelled")


def hold_cancel(on):
    """on: Cancel waits from here on. False is the default again; stop_if_asked() then acts on a Cancel that came meanwhile."""
    HOLD["on"] = on


def stop_if_asked():
    if HOLD["asked"]:
        HOLD["asked"] = False
        raise Cancelled("cancelled")


class Meter:
    """Real numbers for the launcher: `@sa {"progress": MB done, "total": MB, "note": ..., "mods_done", "mods_total", "mod",
    "bytes_done", "bytes_total"}` at most ten times a second (tools/toolchain.py event, same line the build uses)."""
    def __init__(self):
        self.reset()

    def reset(self, total_bytes=0, mods_total=0):
        self.total, self.done, self.mods_total, self.mods_done, self.last = total_bytes, 0, mods_total, 0, 0.0
        self.mod = ""

    def add(self, nbytes, mod=None, mods_done=None, force=False):
        if SLOW_MS:
            time.sleep(SLOW_MS / 1000.0)
        self.done = min(self.total, self.done + nbytes) if self.total else self.done + nbytes
        if mod is not None:
            force = force or mod != self.mod  # a new part's name is shown at once
            self.mod = mod
        if mods_done is not None:
            self.mods_done = mods_done
        self.emit(force)

    def emit(self, force=False):
        now = time.monotonic()
        if not force and now - self.last < 0.1:
            return
        self.last = now
        tc.event(progress=self.done >> 20, total=self.total >> 20, note=self.mod, bytes_done=self.done, bytes_total=self.total,
                 mods_done=self.mods_done, mods_total=self.mods_total, mod=self.mod)


SLOW_MS = int(os.environ.get("SA_MODS_TEST_SLOW_MS", "0") or 0) if os.environ.get("SA_MODS_TEST_SLOW_MS", "").isdigit() else 0  # tests: a slow disk, so a Cancel lands in the middle
METER = Meter()


def ini_value(path, key):
    value = None
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                k, sep, v = line.partition("=")
                if sep and k.strip() == key:
                    value = v.strip().strip('"')
    except OSError:
        pass
    return value


def mods_root():
    if os.environ.get("SA_MODS_DIR"):
        return os.environ["SA_MODS_DIR"]
    ini = os.environ.get("SA_SETTINGS_INI") or os.path.join(tc.BUILD, "sa.ini")
    configured = ini_value(ini, "mods_dir")
    if configured:
        return configured
    return os.path.join(backup.data_dir(), "mods")


def ext(name):
    return os.path.splitext(name)[1].lower()


def holds_useful(folder):
    for _, _, files in os.walk(folder):
        if any(ext(f) in USEFUL for f in files):
            return True
    return False


def children(folder):
    return sorted(os.path.join(folder, n) for n in os.listdir(folder))


def clean_name(name):
    out = "".join(c if c.isalnum() or c in " ._-()+" else "_" for c in name).strip(". ")
    return out[:60].rstrip(". ") or "mod"


def without_site_id(name):
    """Download sites put an id in front of the file name ("1294601349_tvr_sagaris"): dropped, as withoutSiteId in
    src/core/mods/mod_install.cpp does."""
    us = name.find("_")
    if 8 <= us <= 10 and us + 1 < len(name):
        ident = name[:us]
        digits = ident.isascii() and ident.isdigit()
        token = ident.isascii() and ident.isalnum() and any(c.isdigit() for c in ident) and any(c.isalpha() for c in ident)
        if digits or token:
            name = name[us + 1:]
    nexus = re.fullmatch(r"(.*\S) \d+ \S+ \d{4}-\d\d-\d\dT\d\d-\d\dZ \w+", name, re.ASCII)  # Nexus Mods: behind the name
    return nexus.group(1) if nexus else name


def unique_dir(root, name):
    path = os.path.join(root, name)
    i = 2
    while os.path.exists(path):
        path = os.path.join(root, "%s-%d" % (name, i))
        i += 1
    return path


def remove_junk(folder):
    for d, dirs, files in os.walk(folder, topdown=False):
        for n in dirs + files:
            if n.lower() in JUNK:
                p = os.path.join(d, n)
                shutil.rmtree(p, ignore_errors=True) if os.path.isdir(p) else os.remove(p)


def safe_member(name):
    """A zip entry's path, or None when it could land outside the folder it is unpacked into."""
    n = name.replace("\\", "/")
    if n.startswith("/") or (len(n) > 1 and n[1] == ":"):
        return None
    parts = [p for p in n.split("/") if p not in ("", ".")]
    if any(p == ".." for p in parts):
        return None
    return "/".join(parts)


def game_folder_prefix(rels):
    """The folder that is a whole PC game folder holding modloader/, as a tuple of path parts (() = the top), else None.
    `rels`: file paths with '/'. It is one when modloader/ sits next to two of the game's own folders (audio, models ...) or
    next to an .exe; modloader/ at the top or one or two wrapper folders down."""
    parts_of = [r.split("/") for r in rels]
    seen = []
    for parts in parts_of:
        for depth in range(min(3, len(parts) - 1)):
            if parts[depth].lower() == "modloader" and tuple(parts[:depth]) not in seen:
                seen.append(tuple(parts[:depth]))
    for prefix in sorted(seen, key=len):
        n, level = len(prefix), {}
        for parts in parts_of:
            if len(parts) > n and tuple(parts[:n]) == prefix:
                level[parts[n].lower()] = level.get(parts[n].lower(), False) or len(parts) > n + 1
        if len([k for k, folder in level.items() if folder and k in PC_GAME_DIRS]) >= 2 or \
                any(not folder and k.endswith(".exe") for k, folder in level.items()):
            return prefix
    return None


def skipped_part(part):
    """The player chose not to install this part of modloader/ (--skip TEXT: its folder's name holds the text, case ignored)."""
    name = part.split("/")[-1].lower()
    return "/" in part and any(s and s.lower() in name for s in PACK.get("skip", []))


def game_folder_plan(files):
    """`files`: [(rel, size)] of a zip or a folder. None when it is not a whole PC game folder. Else (kept, left): `kept` the
    set of rel paths that are mods (the parts of modloader/ and CLEO/), `left` [(what, files, bytes, why)] for the rest.
    A part of modloader/ that the player skipped is left out whole."""
    prefix = game_folder_prefix([r for r, _ in files])
    if prefix is None:
        return None
    n = len(prefix)
    groups, parts_size, parts_bad = {}, {}, {}  # left-out label -> [files, bytes, why]; part -> bytes; part -> why not
    natives = [0, 0]
    keep = {}
    for rel, size in files:
        parts = rel.split("/")
        inside = tuple(parts[:n]) == prefix and len(parts) > n
        side = parts[n].lower() if inside and len(parts) > n + 1 else ""
        if side not in PACK_SIDES:
            label = parts[n] + ("/" if len(parts) > n + 1 else "") if inside else parts[0] + "/"
            g = groups.setdefault(label, [0, 0, "the PC game's own files (the game uses its disc's)"])
            g[0] += 1
            g[1] += size
            continue
        if side == "modloader" and parts[n + 1].lower() == ".data":
            g = groups.setdefault("modloader/.data/", [0, 0, "Mod Loader's own plug-in files (PC code)"])
            g[0] += 1
            g[1] += size
            continue
        if ext(rel) in NATIVE:
            natives[0] += 1
            natives[1] += size
            continue
        part = (parts[n] + "/" + parts[n + 1]) if side == "modloader" and len(parts) > n + 2 else parts[n]
        keep[rel] = part
        parts_size[part] = parts_size.get(part, 0) + size
        if skipped_part(part):
            parts_bad[part] = NOT_CHOSEN
    left = [(label, g[0], g[1], g[2]) for label, g in sorted(groups.items())]
    if natives[0]:
        left.append(("PC plug-ins (.asi .dll .exe .cleo)", natives[0], natives[1], "native PC code never runs here"))
    for part, why in sorted(parts_bad.items()):
        cnt = sum(1 for p in keep.values() if p == part)
        left.append((part, cnt, parts_size[part], why))
    kept = {rel: part for rel, part in keep.items() if part not in parts_bad}  # rel -> the part (mod) it belongs to
    return kept, left


NOT_CHOSEN = "not chosen"  # why a part was left out: the player's own choice (--skip)


def left_out_data(left):
    return [{"what": w, "files": n, "bytes": b, "why": why} for w, n, b, why in left]


def left_out_text(left):
    """One line for the player: what a game-folder install left behind and why (the biggest of the game's own files by name)."""
    skipped = sorted([x for x in left if x[3].startswith("the PC game")], key=lambda x: -x[2])
    parts = []
    if skipped:
        names = [x[0].rstrip("/") for x in skipped[:6]]
        more = " and %d more" % (len(skipped) - 6) if len(skipped) > 6 else ""
        parts.append("the PC game's own files (%s%s; %s: the game uses its disc's)" % (", ".join(names), more, gb_text(sum(x[2] for x in skipped))))
    parts += ["%s (%d files, %s: %s)" % (x[0].rstrip("/"), x[1], gb_text(x[2]), x[3]) for x in left if not x[3].startswith("the PC game")]
    return "Left out of the PC game folder: " + "; ".join(parts)


def modloader_priorities(folder):
    """{lower-case mod folder: priority} from `folder`/modloader.ini: the profile that [Folder.Config] Profile= names (else
    Default), its [Profiles.<name>.Priority] lines. {} when there is no file."""
    sections, section = {}, None
    try:
        with open(os.path.join(folder, "modloader.ini"), encoding="utf-8", errors="replace") as f:
            for line in f:
                line = line.strip()
                if not line or line[0] in ";#":
                    continue
                if line.startswith("[") and line.endswith("]"):
                    section = line[1:-1].strip().lower()
                    sections.setdefault(section, [])
                elif section is not None and "=" in line:
                    k, _, v = line.partition("=")
                    sections[section].append((k.strip(), v.strip()))
    except OSError:
        return {}
    profile = dict(sections.get("folder.config", [])).get("Profile", "Default").lower()
    out = {}
    for k, v in sections.get("profiles.%s.priority" % profile, []):
        try:
            out[k.lower()] = max(0, min(100, int(v)))
        except ValueError:
            pass
    return out


def free_room(path):
    """Free space where `path` is. SA_MODS_FREE_BYTES=N pretends there are N (the tests' full disk)."""
    fake = os.environ.get("SA_MODS_FREE_BYTES", "")
    if fake.isdigit():
        return int(fake)
    return sa_paths.free_bytes(path or ".")


def space_reserve(need):
    return DISK_RESERVE if need >= 256 << 20 else 16 << 20


def check_space(root, need):
    """The stage "space": what is about to be written has room, or the install stops before it writes anything."""
    tc.stage("space", "Checking the free space")
    free = free_room(root)
    print("[mods] needs %s, %s free" % (gb_text(need), gb_text(free)))
    if free < need + space_reserve(need):
        tc.fail("not enough disk space: it needs %s (and %s to spare), %s is free. Free some space and press Try again." %
                (gb_text(need), gb_text(space_reserve(need)), gb_text(free)), "no_space")


def disk_write(what, write, *args):
    """`write(*args)`; a disk that fills up while a big mod is written (another program took the space) is said in plain words."""
    try:
        return write(*args)
    except OSError as e:
        if e.errno in (errno.ENOSPC, getattr(errno, "EDQUOT", errno.ENOSPC)):
            tc.fail("not enough disk space: the disk filled up while %s was written. Free some space and press Try again." % what, "no_space")
        tc.fail("cannot write %s: %s" % (what, e.strerror or e), "mod_failed")


def write_all(raw, data):
    """All of `data` into an unbuffered file (one write may take less on a nearly full disk): an error is raised here, not at close."""
    view = memoryview(data)
    while view:
        view = view[raw.write(view):]


def copy_metered(src, dst, mod):
    """A file copy that counts its bytes in the meter (one big file moves the bar too)."""
    name = os.path.basename(dst)
    with open(src, "rb") as a, disk_write(name, open, dst, "wb", 0) as b:
        while True:
            chunk = a.read(1 << 20)
            if not chunk:
                break
            disk_write(name, write_all, b, chunk)
            METER.add(len(chunk), mod)
    try:
        shutil.copystat(src, dst)
    except OSError:
        pass


def entry_name(info):
    """A zip entry's name. One that does not say it is UTF-8 was read as code page 437; when its bytes are UTF-8 it is that (the same
    rule as src/util/zip.h nameText)."""
    if not info.flag_bits & 0x800:
        try:
            return info.filename.encode("cp437").decode("utf-8")
        except UnicodeError:
            pass
    return info.filename


def zip_plan(z):
    """What an install takes out of the open zip `z`, from its directory alone: (chosen [(info, rel)], {rel: part} or {}, what a whole
    PC game folder leaves out or None, bytes). An entry that is unsafe stops the command (tc.fail)."""
    infos = z.infolist()
    items = []
    for info in infos:
        rel = safe_member(entry_name(info))
        if rel is None:
            tc.fail("the zip holds an unsafe path (%s): refused" % info.filename, "mod_unsafe")
        if stat.S_ISLNK(info.external_attr >> 16):
            tc.fail("the zip holds a link (%s): refused" % info.filename, "mod_unsafe")
        if rel and not info.is_dir():
            items.append((info, rel))
    plan = game_folder_plan([(rel, info.file_size) for info, rel in items])
    chosen = [(info, rel) for info, rel in items if not plan or rel in plan[0]]
    return chosen, plan[0] if plan else {}, plan[1] if plan else None, sum(info.file_size for info, _ in chosen)


def unzip(path, dest, space_at=None):
    """Unpacks a zip into `dest`; a whole PC game folder only as far as modloader/ and CLEO/ go (game_folder_plan): what
    was left out is added to NOTES. Stages: check (the entries, the sizes), space, unpack (the meter). An entry of gigabytes goes to
    the disk in pieces; no entry gets more bytes than the directory says (what check_space was asked for)."""
    tc.stage("check", "Checking the archive")
    with zipfile.ZipFile(path) as z:
        chosen, parts, left, total = zip_plan(z)
        base = os.path.basename(path)
        locked = [info for info, _ in chosen if info.flag_bits & 1]
        if locked:  # a password: zipfile reads the old ZipCrypto itself; AES (method 99) goes to an installed 7-Zip
            if not SECRET["password"]:
                raise PasswordNeeded(base, archive_password_hint(z.comment))
            if any(info.compress_type == 99 for info in locked):
                raise UseExternal()
            z.setpassword(SECRET["password"].encode("utf-8"))
        if left:
            NOTES.append(left_out_text(left))
            LEFT[:] = left_out_data(left)
        try:
            bad = z.testzip() if total < (64 << 20) else None  # small archives: every file is read once to find a damaged one
        except RuntimeError:  # ZipCrypto: the password's check byte does not fit
            raise PasswordNeeded(base, archive_password_hint(z.comment), True)
        if bad and locked:  # a wrong ZipCrypto password passes its check byte one time in 256 and fails here
            raise PasswordNeeded(base, archive_password_hint(z.comment), True)
        if bad:
            tc.fail("the zip is damaged (%s cannot be read)" % bad, "mod_bad_archive")
        check_space(space_at or dest, total)
        tc.stage("unpack", "Unpacking")
        left_in = {}
        for rel in parts.values():
            left_in[rel] = left_in.get(rel, 0) + 1
        METER.reset(total, len(left_in) or 1)
        METER.emit(True)
        for info, rel in chosen:
            part = parts.get(rel, "")
            target = os.path.join(dest, *rel.split("/"))
            name = os.path.basename(rel)
            disk_write(name, lambda folder: os.makedirs(folder, exist_ok=True), os.path.dirname(target))
            written = 0
            try:
                with z.open(info) as src, disk_write(name, open, target, "wb", 0) as out:
                    while True:
                        chunk = src.read(1 << 20)
                        if not chunk:
                            break
                        written += len(chunk)
                        if written > info.file_size:
                            break
                        disk_write(name, write_all, out, chunk)
                        METER.add(len(chunk), part.split("/")[-1] if part else name)
            except (zlib.error, EOFError):
                written = -1
            except zipfile.BadZipFile:
                if locked:
                    raise PasswordNeeded(base, archive_password_hint(z.comment), True)
                raise
            except RuntimeError as e:
                if locked:  # "Bad password for file"
                    raise PasswordNeeded(base, archive_password_hint(z.comment), True)
                tc.fail("%s cannot be unpacked: %s" % (rel, e), "mod_bad_archive")
            except NotImplementedError as e:  # a packing method zipfile does not know
                tc.fail("%s cannot be unpacked: %s" % (rel, e), "mod_bad_archive")
            if written != info.file_size:
                tc.fail("the zip is damaged (%s does not unpack to the size it says)" % rel, "mod_bad_archive")
            if part:
                left_in[part] -= 1
                if left_in[part] == 0:
                    METER.mods_done += 1
        METER.mods_done = METER.mods_total
        METER.emit(True)


EXTERNAL_NAMES = ("unar", "7zz", "7z", "7za", "unrar", "bsdtar") + (("tar",) if sys.platform.startswith(("darwin", "win32", "freebsd")) else ())


def external_tools():
    """The unpackers found on this computer, best first: [(name, path)]. Only these names, only in PATH and the usual install
    folders (the same list as src/core/mods/mod_external.h). SA_MODS_EXTERNAL=0: none."""
    if os.environ.get("SA_MODS_EXTERNAL", "") == "0":
        return []
    dirs = [d for d in os.environ.get("PATH", "").split(os.pathsep) if d]
    if sys.platform == "win32":
        for var in ("ProgramFiles", "ProgramFiles(x86)", "ProgramW6432"):
            if os.environ.get(var):
                dirs += [os.path.join(os.environ[var], "7-Zip"), os.path.join(os.environ[var], "WinRAR")]
    else:
        dirs += ["/opt/homebrew/bin", "/usr/local/bin", "/usr/bin", "/bin", "/snap/bin"]
    found = []
    for name in EXTERNAL_NAMES:
        # Windows: only its own tar reads a .7z (a GNU tar of Git or MSYS may come first in PATH)
        system = [os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32")] if sys.platform == "win32" and name == "tar" else dirs
        for d in system:
            p = os.path.join(d, name + (".exe" if sys.platform == "win32" else ""))
            if os.path.isfile(p) and os.access(p, os.X_OK):
                found.append((name, p))
                break
    return found


def external_argv(name, path, archive, out):
    """The argument list (no shell) that unpacks `archive` into `out`; the same as src/core/mods/mod_external.h."""
    if name == "unar":
        return [path, "-q", "-D", "-f", "-o", out, archive]
    if name == "unrar":
        return [path, "x", "-y", "-o+", "-idq", "-p-", archive, out + os.sep]
    if name in ("bsdtar", "tar"):
        return [path, "-x", "-f", archive, "-C", out]
    return [path, "x", "-y", "-bso0", "-bsp0", "-aoa", "-o" + out, "--", archive]  # 7zz / 7z / 7za


def external_env():
    """The environment of an unpacker: names with accents need a UTF-8 locale (an app started from the desktop has none)."""
    env = dict(os.environ)
    if sys.platform != "win32":
        env["LC_ALL"] = "en_US.UTF-8" if sys.platform == "darwin" else "C.UTF-8"
    return env


def list_argv(name, path, archive):
    """The argument list that lists `archive` with sizes; None for a tool that is not asked (the same as src/core/mods/mod_external.h)."""
    if name in ("7zz", "7z", "7za"):
        return [path, "l", "-slt", "-ba", "-sccUTF-8", "--", archive]
    return [path, "-t", "-v", "-f", archive] if name in ("bsdtar", "tar") else None


def parse_listing(name, text):
    """[(rel, bytes, "file" | "link")] from a listing; None when a line is not understood. Folders are left out."""
    out = []
    if name in ("bsdtar", "tar"):
        for line in text.splitlines():
            m = re.match(r"(\S)\S*\s+\d+\s+\S+\s+\S+\s+(\d+)\s+\S+\s+\S+\s+\S+ (.+)$", line)
            if not m:
                return None
            if m.group(1) != "d":
                out.append((m.group(3), int(m.group(2)), "file" if m.group(1) == "-" else "link"))
        return out
    entry = {}
    for line in text.splitlines() + [""]:
        key, sep, value = line.partition(" = ")
        if sep or line.endswith(" ="):
            entry[key[:-2] if not sep else key] = value
        elif not line.strip() and entry:
            rel, flags = entry.get("Path"), entry.get("Attributes", "")
            if not rel:
                return None
            if not (flags.startswith("D") or entry.get("Folder") == "+"):
                size = entry.get("Size", "")
                link = " l" in flags or entry.get("Symbolic Link") or entry.get("Hard Link")
                out.append((rel, int(size) if size.isdigit() else 0, "link" if link else "file"))
            entry = {}
    return out


def list_external(archive):
    """What is in a .7z / .rar: [(rel, bytes, kind)], by the first installed tool that can list it; None: none can."""
    for name, path in external_tools():
        argv = list_argv(name, path, archive)
        if not argv:
            continue
        try:
            r = subprocess.run(argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=external_env(), timeout=120)
        except (OSError, subprocess.TimeoutExpired):
            continue
        files = parse_listing(name, r.stdout.decode("utf-8", "replace")) if r.returncode == 0 else None
        if files:
            return files
    return None


def external_plan(archive):
    """The bytes a .7z / .rar unpacks to, from its listing, after the checks a zip gets; None when nothing here can list it."""
    files = list_external(archive)
    if files is None:
        return None
    for rel, size, kind in files:
        if safe_member(rel) is None:
            tc.fail("the archive holds an unsafe path (%s): refused" % rel[:60], "mod_unsafe")
        if kind == "link":
            tc.fail("the archive holds a link (%s): refused" % rel[:60], "mod_unsafe")
    return sum(size for _, size, _ in files)


def archive_tools(archive):
    """external_tools() in the order to unpack `archive`: a .7z with 7-Zip or bsdtar first, a .rar with unar first."""
    tools = external_tools()
    return sorted(tools, key=lambda t: t[0] == "unar") if ext(archive) == ".7z" else tools


def keep_game_mods(folder):
    """An unpacked PC game folder: everything that is not a mod goes (game_folder_plan), as it is never taken out of a zip."""
    files = folder_files(folder)
    plan = game_folder_plan([(rel, size) for rel, _, size in files])
    if not plan:
        return
    for rel, path, _ in files:
        if rel not in plan[0]:
            os.remove(path)
    NOTES.append(left_out_text(plan[1]))
    LEFT[:] = left_out_data(plan[1])


def tree_size(folder):
    """The bytes of a tree without following links."""
    total = 0
    for d, _, files in os.walk(folder):
        for f in files:
            try:
                st = os.lstat(os.path.join(d, f))
                if stat.S_ISREG(st.st_mode):
                    total += st.st_size
            except OSError:
                pass
    return total


def no_unpacker_hint():
    fix = {"win32": "winget install 7zip.7zip", "darwin": "brew install unar"}.get(
        sys.platform, "sudo pkg install unar" if sys.platform.startswith("freebsd") else "sudo apt install unar")
    return ("no unpacker for it was found on this computer (looked for unar, 7zz, 7z, 7za, unrar, bsdtar). To open it here: %s "
            "(macOS: brew install unar; Windows: winget install 7zip.7zip; Linux: sudo apt install unar). The launcher and the game unpack it without one" % fix)


def run_external(argv, work, log, total, secret=""):
    """Runs an unpacker and shows its progress by what it has written into `work`. (exit code, why it was stopped or ""):
    it wrote more than the archive's list said (`total`; None: there is no list), or the disk runs out.
    `secret` (a password) goes in on the tool's standard input, one line: never in `argv`, where any program could list it."""
    proc = subprocess.Popen(argv, stdin=subprocess.PIPE if secret else subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, env=external_env())
    if secret:
        try:
            proc.stdin.write((secret + "\n").encode("utf-8"))
            proc.stdin.close()
        except OSError:  # the tool did not wait for it
            pass
    try:
        while True:
            try:
                return proc.wait(0.5), ""
            except subprocess.TimeoutExpired:
                b = tree_size(work)
                if total is not None and b > total + (1 << 20):
                    return 1, "mod_too_big"
                if free_room(work) < space_reserve(b):
                    return 1, "no_space"
                if total:
                    METER.add(max(0, b - METER.done))
    finally:  # too much, or Cancel (SystemExit): the tool does not go on alone
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def unpack_external(archive, dest, space_at=None):
    """Unpacks a .rar / .7z with the first installed unpacker that works into `dest` (empty), checking the tree like unzip.
    (True, ""): unpacked. (False, why): no tool, or none could open it (the caller keeps the archive in the inbox and says why).
    An unsafe archive stops the command (tc.fail), as a zip does."""
    tools = archive_tools(archive)
    secret = SECRET["password"]
    if secret:  # only the tools that read it from stdin
        tools = [t for t in tools if t[0] in PASSWORD_TOOLS]
    if not tools:
        why = no_unpacker_hint() if not secret else password_tool_hint()
        print("[mods] " + os.path.basename(archive) + ": " + why)
        return False, why
    tc.stage("check", "Checking the archive")
    total = external_plan(archive)  # None: no tool here can list it, so it is watched while it is unpacked
    if total is not None:
        check_space(space_at or dest, total)
    else:  # no tool here can say what is in it: at least its own size must fit
        check_space(space_at or dest, os.path.getsize(archive))
    tc.stage("unpack", "Unpacking")
    METER.reset(total or 0, 1)
    METER.mod = os.path.basename(archive)
    METER.emit(True)
    work = os.path.join(dest, ".sa-ext")
    locked = False  # a tool's own words say the archive has a password
    for name, path in tools:
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
        METER.done = 0
        with tempfile.TemporaryFile(dir=os.path.dirname(dest)) as log:  # beside the mods, like everything an install writes
            try:
                code, over = run_external(external_argv(name, path, archive, work), work, log, total, secret if name in PASSWORD_TOOLS else "")
            except OSError:
                continue
            if code != 0:
                log.seek(0)
                said = log.read(1 << 16).decode("utf-8", "replace").lower()
                locked = locked or any(w in said for w in ("password", "passphrase", "encrypted", "break signaled"))
        if over == "mod_too_big":
            tc.fail("the archive unpacks to more than it says (%s): refused" % gb_text(total), over)
        if over or (code != 0 and free_room(dest) < 64 << 20):
            tc.fail("not enough disk space: the disk filled up while it was unpacked. Free some space and press Try again.", "no_space")
        if code != 0 or not os.listdir(work):
            continue
        if [n for n in os.listdir(dest) if n != ".sa-ext"]:  # a tool wrote "../x": outside the unpacking folder
            tc.fail("the archive holds an unsafe path (a file outside the unpacking folder): refused", "mod_unsafe")
        size = 0
        for d, dirs, files in os.walk(work):
            for n in dirs + files:
                p = os.path.join(d, n)
                rel = os.path.relpath(p, work).replace(os.sep, "/")
                if safe_member(rel) != rel:
                    tc.fail("the archive holds an unsafe path (%s): refused" % rel, "mod_unsafe")
                st = os.lstat(p)
                if stat.S_ISLNK(st.st_mode) or not (stat.S_ISREG(st.st_mode) or stat.S_ISDIR(st.st_mode)):
                    os.remove(p)  # links and special files are never kept
                elif stat.S_ISREG(st.st_mode):
                    size += st.st_size
                    if total is not None and size > total + (1 << 20):
                        tc.fail("the archive unpacks to more than it says (%s): refused" % gb_text(total), "mod_too_big")
        for n in os.listdir(work):
            shutil.move(os.path.join(work, n), os.path.join(dest, n))
        shutil.rmtree(work, ignore_errors=True)
        keep_game_mods(dest)
        METER.mods_done = 1
        METER.add(max(0, size - METER.done), force=True)
        print("[mods] %s unpacked with %s" % (os.path.basename(archive), name))
        return True, ""
    shutil.rmtree(work, ignore_errors=True)
    if locked:  # asked for, or the one given does not fit
        raise PasswordNeeded(os.path.basename(archive), "", bool(secret))
    why = "the unpackers on this computer could not open it (damaged or password protected?). Unpack it yourself and install the folder"
    print("[mods] %s: %s" % (os.path.basename(archive), why))
    return False, why


def password_tool_hint():
    fix = {"win32": "winget install 7zip.7zip", "darwin": "brew install sevenzip"}.get(
        sys.platform, "sudo pkg install 7-zip" if sys.platform.startswith("freebsd") else "sudo apt install 7zip")
    return ("a copy with a password needs 7-Zip (or unrar for a .rar) on this computer, and none was found. To open it here: %s" % fix)


def gb_text(n):
    """8.5 GB, 340 MB (gbText of src/core/mods/mod_limits.h)."""
    return "%.1f GB" % (n / (1 << 30)) if n >= 1000 << 20 else "%d MB" % ((n + (1 << 20) - 1) >> 20)


def clone_file(src, dst):
    """The copy of a file that shares its blocks (APFS): takes no time and no space. False: not possible here."""
    if sys.platform != "darwin":
        return False
    try:
        import ctypes
        return ctypes.CDLL(None).clonefile(os.fsencode(src), os.fsencode(dst), 0) == 0
    except (OSError, AttributeError):
        return False


def folder_files(src):
    """[(rel, abs path, size)] of the regular files below `src` (no links followed)."""
    files = []
    for d, dirs, names in os.walk(src):
        dirs[:] = [x for x in dirs if not os.path.islink(os.path.join(d, x))]
        for f in names:
            p = os.path.join(d, f)
            if os.path.islink(p) or not os.path.isfile(p):
                continue
            files.append((os.path.relpath(p, src).replace(os.sep, "/"), p, os.path.getsize(p)))
    return files


def folder_plan(src):
    """(files to copy [(rel, path, size)], what a whole PC game folder leaves out or None, {rel: part} or {}) for a folder."""
    files = folder_files(src)
    plan = game_folder_plan([(rel, size) for rel, _, size in files])
    if plan:
        files = [f for f in files if f[0] in plan[0]]
    return files, plan[1] if plan else None, plan[0] if plan else {}


def copy_folder(src, dest, space_at=None):
    tc.stage("check", "Looking through the folder")
    chosen, left, parts = folder_plan(src)
    if left:
        NOTES.append(left_out_text(left))
        LEFT[:] = left_out_data(left)
    total = 0
    for rel, p, size in chosen:
        os.makedirs(os.path.dirname(os.path.join(dest, rel)), exist_ok=True)
        total += size
    if sys.platform != "darwin":  # APFS shares the blocks of a big file (clone_file): there the space is checked at the first real copy
        check_space(space_at or dest, total)
    else:
        tc.stage("space", "Checking the free space")
    tc.stage("unpack", "Copying")
    files = [(rel, p, os.path.join(dest, rel), size) for rel, p, size in chosen]
    left_bytes, checked = total, total <= 256 << 20 or sys.platform != "darwin"
    left_in = {}
    for rel in parts.values():
        left_in[rel] = left_in.get(rel, 0) + 1
    METER.reset(total, len(left_in) or 1)
    METER.emit(True)
    for rel, p, to, size in files:
        part = parts.get(rel, "")
        name = part.split("/")[-1] if part else os.path.basename(rel)
        if size >= 16 << 20 and clone_file(p, to):
            METER.add(size, name)
        else:
            if not checked:  # the first real copy: a full disk is said now, not after 6 GB
                checked = True
                free = free_room(dest)
                if free < left_bytes + DISK_RESERVE:
                    tc.fail("not enough disk space: it needs %s, %s is free. Free some space and press Try again." %
                            (gb_text(left_bytes + DISK_RESERVE), gb_text(free)), "no_space")
            copy_metered(p, to, name)
        left_bytes -= size
        if part:
            left_in[part] -= 1
            if left_in[part] == 0:
                METER.mods_done += 1
    METER.mods_done = METER.mods_total
    METER.emit(True)


def sub_mods(folder):
    """Child folders of `folder` that are mods of a pack (none when `folder` itself is one mod)."""
    out = []
    for c in children(folder):
        if os.path.isdir(c):
            if os.path.basename(c).lower() in GAME_TREE:
                return []
            if holds_useful(c):
                out.append(c)
        elif ext(c) in USEFUL and ext(c) not in IMAGES:
            return []
    return out


CLEO_START = {".cs", ".csa", ".cs3", ".cs4"}  # scripts that start with the game (scriptExt of src/game/sa_cleo.cpp)
# folders of a CLEO/ that belong to CLEO itself or only sort loose scripts: never a mod of their own
CLEO_OWN_DIRS = {"cleo_saves", "cleo_text", "cleo_modules", "cleo_plugins", "scripts"}


def cleo_parts(side):
    """The script sets in the CLEO/ of a whole PC game folder that are mods of their own: a sub folder with its own starting
    scripts, when other scripts stay outside it. It stays with the rest when the two belong together: a file outside has the
    folder's name, a script outside names a path in the folder, or one of its scripts names a file that lies loose in CLEO/.
    Returns the folder names (cleoParts of src/core/mods/mod_install.cpp: the same rule)."""
    files = [(rel, p) for rel, p, _ in folder_files(side)]
    loose = [rel.lower() for rel, _ in files if "/" not in rel]
    texts = {}
    for rel, p in files:
        if ext(rel) in CLEO_START or ext(rel) in (".csi", ".cm"):
            with open(p, "rb") as f:
                texts[rel] = f.read().lower().replace(b"/", b"\\")
    out = []
    for name in sorted({rel.split("/")[0] for rel, _ in files if "/" in rel}):
        low, inside = name.lower(), name + "/"
        if low in CLEO_OWN_DIRS or low in GAME_TREE or not any(r.startswith(inside) and ext(r) in CLEO_START for r in texts):
            continue
        if not any(not r.startswith(inside) and ext(r) in CLEO_START for r in texts):
            continue  # nothing else starts from here: CLEO/ is this one mod
        if any(not r.startswith(inside) and os.path.splitext(r.split("/")[-1])[0].lower() == low for r, _ in files):
            continue
        mine = os.fsencode(low) + b"\\"
        if any(mine in t for r, t in texts.items() if not r.startswith(inside)):
            continue
        if any(b"cleo\\" + os.fsencode(f) in t for r, t in texts.items() if r.startswith(inside) for f in loose):
            continue
        out.append(name)
    return out


def split_cleo(side):
    """[(folder, mod name, pack)] of a game folder's CLEO/: the script sets (cleo_parts) each in a mod "<set> - CLEO scripts" of the
    pack <set>, so it is switched together with the set's parts of modloader/; everything else in one mod. A set keeps its folder
    inside the mod: its scripts name their files as CLEO\\<set>\\..."""
    outs = []
    for i, name in enumerate(cleo_parts(side)):
        own = os.path.join(os.path.dirname(side), ".cleo-part-%d" % i)
        os.makedirs(own)
        shutil.move(os.path.join(side, name), os.path.join(own, name))
        outs.append((own, name + " - CLEO scripts", name))
    if not outs or holds_useful(side):
        outs.insert(0, (side, "CLEO scripts", ""))
    return outs


# a zip inside a mod that holds only sounds in bank folders (the PC readme says to import them with a tool): unpacked
SOUND_ZIP_FILE = re.compile(r"(?:.*?/)??((?:(?:genrl|feet|pain_a|spc_ea|spc_fa|spc_ga|spc_na|spc_pa)/)?bank_\d+/[^/]+\.(?:wav|ogg|mp3))$", re.I)


def sound_zip_files(path):
    """[(entry's path, path inside the mod)] when the zip at `path` holds bank sounds and nothing else but text files, else []."""
    try:
        with zipfile.ZipFile(path) as z:
            names = [safe_member(entry_name(i)) for i in z.infolist() if not i.is_dir()]
    except (OSError, zipfile.BadZipFile, UnicodeDecodeError, NotImplementedError):
        return []
    out = []
    for rel in names:
        if rel is None:
            return []
        if not rel or ext(rel) in (".txt", ".url", ".nfo") or rel.startswith("__MACOSX/") or os.path.basename(rel) in (".DS_Store", "Thumbs.db"):
            continue
        hit = SOUND_ZIP_FILE.match(rel)
        if not hit:
            return []
        out.append((rel, hit.group(1)))
    return out


def add_sound_zips(staging, outs, fallback):
    """The sound zips in `staging` unpacked into the mod they came with: the deepest one that holds the zip, else the only
    one (a zip beside the game folder of the download); with no other mod file the sounds are a mod of their own. A zip
    beside a pack of several mods stays where it is."""
    zips = []
    for base, _, files in os.walk(staging):
        zips += [os.path.join(base, f) for f in sorted(files) if ext(f) == ".zip"]
    for path in sorted(zips):
        sounds = sound_zip_files(path)
        if not sounds:
            continue
        holding = [o[0] for o in outs if path.startswith(o[0] + os.sep)]
        if holding:
            owner = max(holding, key=len)
        elif len(outs) == 1:
            owner = outs[0][0]
        elif not outs:
            owner = os.path.join(staging, ".sounds")
            os.makedirs(owner)
            outs.append((owner, fallback, ""))
        else:
            continue
        work = os.path.join(staging, ".sound-zip")
        unzip(path, work, staging)
        for rel, to in sounds:
            target = os.path.join(owner, *to.split("/"))
            if not os.path.exists(target):  # a loose file of the mod wins over the zip's
                os.makedirs(os.path.dirname(target), exist_ok=True)
                os.replace(os.path.join(work, *rel.split("/")), target)
        shutil.rmtree(work, ignore_errors=True)
        NOTES.append("Unpacked the sounds in " + os.path.basename(path))
        os.remove(path)


# a mod's numbered saved-mission files (DYOM1.dat ...): a PC player drops them into one folder, so they belong at the mod's root
MISSION_FILE = re.compile(r"dyom\d+\.dat$", re.I)
# a PC "mission pack" folder (MPACK): its three files as the game folder would hold them
MPACK_FILES = (("scr.scm", ("data", "script", "main.scm")), ("script.img", ("data", "script", "script.img")),
               ("text.gxt", ("text", "american.gxt")))


def pc_folders(staging):
    """PC-only folder shapes in the unpacked tree, laid out as a mod folder before it is placed (pcFolders of
    src/core/mods/mod_install.cpp: the same rules)."""
    for base, dirs, files in list(os.walk(staging)):
        here = {n.lower(): n for n in files}
        if "scr.scm" in here:
            for name, to in MPACK_FILES:
                target = os.path.join(base, *to)
                if name in here and not os.path.exists(target):
                    os.makedirs(os.path.dirname(target), exist_ok=True)
                    os.replace(os.path.join(base, here[name]), target)
        if base != staging and not any(d.lower() == "sd" for d in dirs):  # beside SD/ (their sound) they are at the root already
            for name in sorted(files):
                target = os.path.join(os.path.dirname(base), name)
                if MISSION_FILE.match(name) and not os.path.exists(target):
                    os.replace(os.path.join(base, name), target)


def place(staging, fallback, root, one, source_name):
    """The unpacked tree in `staging` moved into the mods folder as one mod or several (sa_modmgr.cpp place)."""
    remove_junk(staging)
    pc_folders(staging)
    top, candidate, via_modloader, into_mod, sides = staging, "", False, False, None
    beside = []  # game-tree folders next to modloader/ (Effects Loader's models/effects/): one more mod each (src/core/mods/mod_install.cpp planLayout)
    for _ in range(5):
        dirs, other = [], False
        for c in children(top):
            if os.path.isdir(c):
                dirs.append(c)
            elif ext(c) in USEFUL and ext(c) not in IMAGES:
                other = True
        if not dirs or other:
            break
        real = [d for d in dirs if holds_useful(d)]
        if len(real) == 2 and {os.path.basename(d).lower() for d in real} == set(PACK_SIDES):
            sides = {os.path.basename(d).lower(): d for d in real}  # a game folder's mod places, side by side
            break
        names = [os.path.basename(d).lower() for d in real]
        if not via_modloader and len(real) > 1 and "modloader" in names and all(n in GAME_TREE and n != "cleo" for n in names):
            beside = [d for d in real if os.path.basename(d).lower() != "modloader"]
            real = [d for d in real if os.path.basename(d).lower() == "modloader"]
        if len(real) != 1:
            break
        name = os.path.basename(real[0]).lower()
        if name == "modloader":
            top, via_modloader = real[0], True
            continue
        if name in GAME_TREE:
            break
        top = real[0]
        if via_modloader:
            into_mod = True
        if name not in WRAPPERS:
            candidate = os.path.basename(real[0])
    outs, packs = [], []

    def consider(folder, name):
        subs = [] if one else sub_mods(folder)
        if len(subs) >= 2:
            outs.extend((s, name + " - " + os.path.basename(s), name) for s in subs)
            packs.append("%s (%d parts)" % (name, len(subs)))
        else:
            outs.append((folder, name, ""))

    prios = {}
    if sides:  # modloader/ one mod per folder, CLEO/ one more (and one per script set in it); the pack's own priorities from modloader.ini
        ml = sides["modloader"]
        prios = modloader_priorities(ml)
        for m in sub_mods(ml):
            consider(m, os.path.basename(m))
        outs.extend(split_cleo(sides["cleo"]))
    elif via_modloader and not into_mod:
        found = sub_mods(top)
        prios = modloader_priorities(top)
        if not found and holds_useful(top):
            consider(top, candidate or fallback)
        for m in found:
            consider(m, os.path.basename(m))
    elif holds_useful(top):
        consider(top, candidate or fallback)
    for d in beside:  # kept as a game tree (models/effects/...) in a folder of its own, a part of the pack
        packs_in = sorted({o[2] for o in outs if o[2]})
        pack = packs_in[0] if len(packs_in) == 1 else candidate or fallback
        effects = all(os.path.relpath(os.path.join(b, f), d).replace(os.sep, "/").split("/")[0].lower() == "effects"
                      for b, _, fs in os.walk(d) for f in fs if ext(f) in USEFUL)
        wrap = os.path.join(staging, BESIDE + os.path.basename(d))
        os.makedirs(wrap, exist_ok=True)
        os.replace(d, os.path.join(wrap, os.path.basename(d)))
        outs.append((wrap, pack + " - " + ("Effects" if effects else os.path.basename(d)), pack))
    leave_out(staging, PACK.get("leave_out", []))
    add_sound_zips(staging, outs, fallback)
    if not outs:
        tc.fail("no mod files found (expected .dff .txd .ide .dat .cfg .ifp .col or .lua files, or a game-tree folder like "
                "models/ or data/)", "mod_empty")
    if sides and not PACK.get("name"):
        PACK["_default_name"] = fallback  # a whole PC game folder: its parts are one pack, named after the file
    return finish_place(root, outs, prios, source_name), packs


def leave_out(staging, names):
    """A catalogue entry's "leave_out" step: files of these names (case ignored) are not installed."""
    wanted = {n.lower() for n in names}
    for base, _, files in os.walk(staging):
        for f in files:
            if f.lower() in wanted:
                os.remove(os.path.join(base, f))


def pack_options():
    """The recipe's side of an install (see docs/MOD_PACKS.md): id, name, version, parts to leave off, priorities."""
    return PACK


def journal_path(root):
    return os.path.join(root, JOURNAL)


def journal_write(root, data):
    """The whole journal or the one before it, never half of one (also after a power cut)."""
    tmp = journal_path(root) + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, journal_path(root))


def journal_drop(root):
    """The journal goes. Where it cannot be deleted (a virus scanner holds it) it is emptied, so that it can never undo anything later."""
    for wait in (0, 0.1, 0.3, 0.6):
        time.sleep(wait)
        for step in (lambda: os.remove(journal_path(root)), lambda: journal_write(root, {"committed": True, "made": [], "old": []})):
            try:
                step()
                return
            except FileNotFoundError:
                return
            except OSError:
                pass


def journal_read(root):
    """The journal as a dict, None when there is none, {} when its text makes no sense. Raises OSError when it cannot be read now."""
    try:
        with open(journal_path(root), encoding="utf-8") as f:
            j = json.load(f)
    except FileNotFoundError:
        return None
    except ValueError:
        return {}
    return j if isinstance(j, dict) else {}


ASIDE = ".replaced-"  # an older part of a pack while the new one moves in: .replaced-NAME (the game and the lists skip dot folders)
BESIDE = ".beside-"  # the wrapper of a game tree beside modloader/ (models/effects/): one more part, switched on


def aside_folders(root):
    return [os.path.basename(p) for p in children(root) if os.path.basename(p).startswith(ASIDE) and os.path.isdir(p)]


def plain_name(name):
    return isinstance(name, str) and "/" not in name and safe_member(name) == name


def undo_install(root, j):
    """An install that did not get to its end: its new mods go, the older parts come back. False when something is in the way (a file
    is open in another program): the journal stays and the next try goes on from there."""
    old = [(o, h) for o, h in j.get("old", []) if plain_name(o) and plain_name(h)]
    if not j:  # a damaged journal: nothing is deleted; what was set aside comes back where its place is free
        old = [(h[len(ASIDE):], h) for h in aside_folders(root)]
    home = {o.lower(): h for o, h in old}
    clear = True
    for i, name in enumerate(j.get("made", [])):
        path = os.path.join(root, name) if plain_name(name) else ""
        if not path or not os.path.isdir(path):
            continue
        if name.lower() in home and not os.path.isdir(os.path.join(root, home[name.lower()])):
            continue  # the older part itself, back in its place already (an undo that was stopped too)
        gone = os.path.join(root, ".staging", "undo-%d-%d" % (os.getpid(), i))
        try:  # out of the way with one rename: never a half deleted mod under its name
            os.makedirs(os.path.dirname(gone), exist_ok=True)
            os.rename(path, gone)
        except OSError:
            shutil.rmtree(path, ignore_errors=True)
            clear = clear and not os.path.exists(path)
    for orig, hidden in old:
        h, o = os.path.join(root, hidden), os.path.join(root, orig)
        if os.path.isdir(h) and not os.path.exists(o):
            try:
                os.rename(h, o)
            except OSError:
                clear = False
    return clear


def to_removed(root, path, name):
    """The folder `path` moved to mods-removed as NAME-DATE (made only now, when something goes there). Returns where it is."""
    bin_dir = bin_dir_of(root)
    os.makedirs(bin_dir, exist_ok=True)
    target = unique_dir(bin_dir, name + "-" + datetime.datetime.now().strftime("%Y%m%d-%H%M%S"))
    shutil.move(path, target)
    return target


def put_aside_away(root):
    """The older parts an install replaced go to mods-removed. The ones that cannot stay where they are (hidden, never loaded, never
    brought back, never deleted) and a later install tries again. True: something moved."""
    left, moved = [], False
    for hidden in aside_folders(root):
        try:
            to_removed(root, os.path.join(root, hidden), hidden[len(ASIDE):])
            moved = True
        except OSError:
            left.append(hidden)
    if left:
        NOTES.append("the older version could not be moved to %s: it stays in the mods folder as %s, switched off" % (bin_dir_of(root), ", ".join(left)))
    return moved


def finish_install(root, j):
    """What is left to do once the new mods are in place. The install counts as done: nothing here fails it or takes a mod away."""
    off = [n for n in j.get("off", []) if plain_name(n) and os.path.isdir(os.path.join(root, n))]
    try:
        st = read_state(root)
        known = {k.lower() for k, _ in st["enabled"]}
        off = [n for n in off if n.lower() not in known]
        if off:
            st["enabled"] += [[n, "0"] for n in off]
            left_off = read_left_off(root)  # the pack's switch leaves them off too
            for n in off:
                left_off.setdefault(pack_key(mod_ini(os.path.join(root, n))), set()).add(mod_status.low(n))
            write_left_off(root, left_off)
            write_state(root, st)
    except OSError as e:
        NOTES.append("these parts could not be switched off (%s): %s" % (e.strerror or e, ", ".join(off)))
    put_aside_away(root)
    journal_drop(root)


def recover(root):
    """After an install that was stopped (killed, crashed, the power went). Before all its mods were in place it is undone: the new ones
    go, the older parts of the pack come back. Once they were (the journal says "committed") only the rest of the work is done and no
    mod is ever removed. The staging folder goes. Returns (something was done, all of it was: False when a file
    in use is in the way)."""
    did, clear = False, True
    try:
        j = journal_read(root)
    except OSError:
        return False, False
    if j is not None:
        did = True
        if j.get("committed"):
            finish_install(root, j)
        else:
            clear = undo_install(root, j)
            if clear:
                journal_drop(root)
    if clear:
        did = put_aside_away(root) or did
    if os.path.isfile(journal_path(root) + ".tmp"):  # stopped while the journal was written
        os.remove(journal_path(root) + ".tmp")
    staging = os.path.join(root, ".staging")
    if os.path.isdir(staging):
        shutil.rmtree(staging, ignore_errors=True)
        did = True
    return did, clear


def pack_members(root, pack_id):
    """The folders of the mods installed from the pack `pack_id` (mod.ini pack_id=)."""
    out = []
    for path in children(root) if os.path.isdir(root) else []:
        n = os.path.basename(path)
        if os.path.isdir(path) and not n.startswith(".") and n != INBOX and mod_ini(path).get("pack_id", "").lower() == pack_id.lower():
            out.append(n)
    return out


def same_mods(root, texts, names):
    """The installed mods this install brings again (PackOptions --replace TEXT): the text is in one of the new `names` and in theirs."""
    texts = [t.lower() for t in texts if t and any(t.lower() in n.lower() for n in names)]
    return [os.path.basename(p) for p in (children(root) if texts and os.path.isdir(root) else [])
            if os.path.isdir(p) and not os.path.basename(p).startswith(".") and os.path.basename(p) != INBOX
            and any(t in os.path.basename(p).lower() for t in texts)]


def bin_dir_of(root):
    # beside the mods folder (the default: <data>/mods-removed), so a scratch SA_MODS_DIR leaves the real data home alone
    return os.path.join(os.path.dirname(os.path.abspath(root)), "mods-removed")


def finish_place(root, outs, prios, source_name):
    """The sorted mods moved into place, all or none: a journal lists what was moved, so a cancel or a crash is undone (recover).
    A pack installed again (same pack_id) first sets its older parts aside; they go to mods-removed once the new ones are in."""
    pack_id, pack_name, pack_ver = PACK.get("id", ""), PACK.get("name", "") or PACK.get("_default_name", ""), PACK.get("version", "")
    leave_off = {x.lower() for x in PACK.get("leave_off", [])}
    archive_of = [x.lower() for x in PACK.get("archive_of", []) if x]
    wanted = {k.lower(): v for k, v in PACK.get("priority", {}).items()}
    tc.stage("sort", "Putting the mods in place")
    total = len(outs)
    METER.reset(0, total)
    METER.mods_done = 0
    METER.emit(True)
    state0 = read_state(root)
    known = {k.lower() for k, _ in state0["enabled"]}
    old = pack_members(root, pack_id) if pack_id else []
    old += [n for n in same_mods(root, PACK.get("replace", []), [name for _, name, _ in outs]) if n not in old]
    journal = {"made": [], "old": []}
    made, ranked, off, aside = [], 0, [], []
    try:
        journal_write(root, journal)
        for n in old:  # set aside (a rename each): the new parts take the same folder names
            hidden = os.path.basename(unique_dir(root, ASIDE + n))
            journal["old"].append([n, hidden])
            journal_write(root, journal)
            os.rename(os.path.join(root, n), os.path.join(root, hidden))
            aside.append((n, hidden))
        for index, (folder, name, pack) in enumerate(outs):
            to = unique_dir(root, clean_name(name))
            with open(os.path.join(folder, "mod.ini"), "a", encoding="utf-8") as f:
                group = pack_name or pack
                if group:
                    f.write("pack=%s\n" % group)
                if pack_id:
                    f.write("pack_id=%s\n" % pack_id)
                if pack_ver:
                    f.write("pack_version=%s\n" % pack_ver)
                f.write("installed_from=%s\n" % source_name)
                if (PACK.get("whole_archive") or any(k in name.lower() for k in archive_of)) and "img_full" not in mod_ini(folder):  # [sa] a recipe step: the part's whole-game archive is used
                    f.write("img_full=1\n")
                # Mod Loader's modloader.ini names a priority per folder of the pack; the part keeps it (unless the part says its own)
                key = (pack or name).lower()
                rank = wanted.get(name.lower(), wanted.get(key, prios.get(key)))
                if rank is None:  # a recipe names a part by a piece of its name ("Exterior")
                    rank = next((v for k, v in wanted.items() if k and k in name.lower()), None)
                if rank is not None and "priority" not in mod_ini(folder):
                    f.write("priority=%d\n" % max(0, min(100, int(rank))))
                    ranked += 1
            journal["made"].append(os.path.basename(to))
            journal_write(root, journal)
            shutil.move(folder, to)
            made.append(os.path.basename(to))
            # [sa] a pack part whose folder starts with '.' is optional: PC Mod Loader ignores it, so it is installed switched off
            # (not the installer's own wrapper of a game tree beside modloader/, ".beside-models": [sa] that part is on, as on the PC)
            optional = total > 1 and os.path.basename(folder).startswith(".") and not os.path.basename(folder).startswith(BESIDE)
            # like --priority, --leave-off takes a piece of the part's name: the full one starts with the name of the player's file
            if (optional or any(k and k in name.lower() for k in leave_off) or (pack or "").lower() in leave_off) and os.path.basename(to).lower() not in known:
                off.append(os.path.basename(to))
            METER.mods_done = index + 1
            METER.add(0, name, force=index + 1 == total)
        # every new mod is in place: from this line on the install is done, whatever happens to the rest
        hold_cancel(True)
        journal = {"committed": True, "made": [], "old": journal["old"], "off": off}
        journal_write(root, journal)
    except BaseException:
        hold_cancel(True)  # a second Cancel does not stop the undoing
        recover(root)
        hold_cancel(False)
        HOLD["asked"] = False
        raise
    finish_install(root, journal)
    hold_cancel(False)
    if ranked:
        NOTES.append("modloader.ini: the pack's own priority set for %d mods" % ranked)
    RESULT["replaced"] = [n for n, _ in aside]
    RESULT["left_off"] = off
    return made


def install(source, one=False, keep=True, inbox=False):
    """One source; returns (names made, packs, archive not unpacked or None, why). A .7z / .rar that no installed unpacker could
    open is copied into the inbox (keep; the inbox installer passes False: it is there already) and named. Failures stop the
    whole command (tc.fail)."""
    source = os.path.abspath(source)
    if not os.path.exists(source):
        tc.fail("not found: " + source, "not_found")
    root = mods_root()
    e = ext(source)
    archive_ext = os.path.isfile(source) and e in (".7z", ".rar")
    if os.path.isfile(source) and e not in (".zip",) and e not in USEFUL and not archive_ext:
        tc.fail("%s is not a mod file (a .zip, a folder, or a file such as .dff .txd .ide .dat .cfg .lua)" %
                os.path.basename(source), "mod_unknown")
    os.makedirs(root, exist_ok=True)
    PACK.pop("_default_name", None)
    if not recover(root)[1]:  # what an install that was stopped left behind
        tc.fail("an earlier install was stopped and cannot be undone yet: a file in %s is in use. Close the game and other programs that "
                "use the folder, then press Try again." % root, "mod_failed")
    staging = os.path.join(root, ".staging")
    os.makedirs(staging)
    try:
        fallback = without_site_id(os.path.splitext(os.path.basename(source))[0] if os.path.isfile(source) else os.path.basename(source))
        if os.path.isdir(source):
            if not inbox and os.path.commonpath([source, os.path.abspath(root)]) in (source, os.path.abspath(root)):
                tc.fail("that folder is (or holds) the mods folder itself", "mod_unsafe")
            copy_folder(source, os.path.join(staging, without_site_id(os.path.basename(source))), root)
        elif e == ".zip":
            try:
                unzip(source, staging, root)
            except (zipfile.BadZipFile, UnicodeDecodeError):
                tc.fail("%s is not a readable zip" % os.path.basename(source), "mod_bad_archive")
            except UseExternal:  # an AES zip: nothing was written yet
                ok, why = unpack_external(source, staging, root)
                if not ok:
                    tc.fail(why, "mod_failed")
        elif archive_ext:
            ok, why = unpack_external(source, staging, root)
            if not ok:  # it stays in the inbox (the game reads it itself when it starts)
                return [], [], queue(source) if keep else os.path.basename(source), why
        elif is_installer(source):  # read as an archive, never run: by the launcher and the game
            return [], [], queue(source) if keep else os.path.basename(source), "the launcher (Mods) and the game read this installer"
        else:  # a single mod file: a mod of its own
            tc.stage("unpack", "Copying " + os.path.basename(source))
            size = os.path.getsize(source)
            check_space(root, size)
            os.makedirs(os.path.join(staging, fallback))
            METER.reset(size, 1)
            copy_metered(source, os.path.join(staging, fallback, os.path.basename(source)), os.path.basename(source))
            METER.mods_done = 1
            METER.emit(True)
        made, packs = place(staging, fallback, root, one, os.path.basename(source))
    finally:
        shutil.rmtree(staging, ignore_errors=True)
    return made, packs, None, ""


def install_many(sources, one=False):
    made, packs, queued, why = [], [], [], ""
    del NOTES[:]
    del LEFT[:]
    RESULT.clear()
    for at, source in enumerate(sources):
        stop_if_asked()  # a Cancel that came while the mod before it was being finished
        if len(sources) > 1:  # the launcher's "2 of 6"
            tc.event(item=at + 1, items=len(sources), name=os.path.basename(source))
        while True:
            try:
                m, p, q, w = install(source, one)
                break
            except PasswordNeeded as e:  # a terminal asks here; the launcher is told and runs the command again with the password
                SECRET["password"] = ask_password(e)
        made += m
        packs += p
        if q:
            queued.append(q)
            why = why or w
    parts = []
    if made:
        parts.append(("Installed " + made[0]) if len(made) == 1 else "Installed %d mods" % len(made))
        if packs:
            parts[-1] += " from the pack " + ", ".join(packs)
    if queued:
        parts.append(("%s was not installed and stays in the inbox" % queued[0]) if len(queued) == 1
                     else "%d archives were not installed and stay in the inbox" % len(queued))
        parts[-1] += ": " + why
    parts += NOTES  # what a whole PC game folder left out, and why
    message = ". ".join(parts) or "Nothing to install"
    tc.stage("finish", "Finishing")
    print("[mods] " + message)
    tc.event(result="ok", command="install", mods=made, queued=queued, message=message, root=mods_root(), left_out=list(NOTES),
             left=list(LEFT), replaced=RESULT.get("replaced", []), left_off=RESULT.get("left_off", []),
             pack=PACK.get("name", "") or ("" if not made else RESULT.get("pack", "")), pack_id=PACK.get("id", ""),
             pack_version=PACK.get("version", ""))


def read_state(root):
    """modmanager.ini as the game writes it: [enabled] name=0|1, [priority] name=N, [wins] WINNER=LOSER (sa_mods.cpp)."""
    state = {"enabled": [], "priority": [], "allow": [], "wins": []}
    section = None
    try:
        with open(os.path.join(root, STATE), encoding="utf-8", errors="replace") as f:
            for line in f:
                line = line.strip()
                if not line or line[0] in ";#":
                    continue
                if line.startswith("[") and line.endswith("]"):
                    section = line[1:-1].strip().lower()
                    continue
                k, sep, v = line.partition("=")
                if sep and section in state:
                    state[section].append([k.strip(), v.strip()])
    except OSError:
        pass
    return state


def write_state(root, state):
    with open(os.path.join(root, STATE), "w", encoding="utf-8") as f:
        f.write("; written by the in-game mod manager; it overrides mods.ini, modloader.ini and mod.ini\n[enabled]\n")
        for k, v in state["enabled"]:
            f.write("%s=%s\n" % (k, v))
        f.write("\n[priority]\n")
        for k, v in state["priority"]:
            f.write("%s=%s\n" % (k, v))
        f.write("\n[allow]\n")  # the game's permissions per mod (sa_mods.cpp): keep them
        for k, v in state.get("allow", []):
            if v:
                f.write("%s=%s\n" % (k, v))
        if state.get("wins"):
            f.write("\n[wins]\n")
        for k, v in state.get("wins", []):
            f.write("%s=%s\n" % (k, v))


def truthy(v):
    return v.strip().lower() in ("1", "true", "yes", "on")


def mod_ini(folder):
    values = {}
    try:
        with open(os.path.join(folder, "mod.ini"), encoding="utf-8", errors="replace") as f:
            for line in f:
                k, sep, v = line.partition("=")
                if sep:
                    values[k.strip().lower()] = v.strip()
    except OSError:
        pass
    return values


def describe(folder):
    kinds, files, size, plugins, status = set(), 0, 0, 0, mod_status.Folder()
    for d, _, names in os.walk(folder):
        for n in names:
            e = ext(n)
            p = os.path.join(d, n)
            files += 1
            try:
                size += os.path.getsize(p)
            except OSError:
                pass
            status.add(os.path.relpath(p, folder).replace(os.sep, "/"), p)
            if e in mod_status.PLUGINS:
                plugins += 1
            elif e in SCRIPT or e in PROGRAM:
                kinds.add("script")
            elif e in (".dff", ".txd", ".col"):
                kinds.add("model")
            elif e in DATA:
                kinds.add("data")
            elif e == ".ifp":
                kinds.add("animation")
            elif e in AUDIO:
                kinds.add("sound")
    return sorted(kinds), files, size, plugins, status


INBOX = "_install"
ARCHIVES = {".zip", ".7z", ".rar"}


def mod_files(folder):
    """The mod's files as lower-case relative names, for conflicts (what two mods both replace). Not its Lua
    scripts: a mod runs its own main.lua, nobody else's."""
    names = set()
    for d, _, files in os.walk(folder):
        for n in files:
            if ext(n) in (DISC | DATA | PROGRAM | AUDIO) - SCRIPT and n.lower() not in ("mod.ini", "readme.txt"):
                names.add(n.lower())
    return names


# A mod's whole game archive against a single file of another mod: the rule and its reasons are in src/core/mods/mod_rank.h
GAME_ARCHIVES = {"gta3.img", "gta_int.img", "player.img", "cutscene.img", "cuts.img"}


def archived_names(folder, full):
    """The models, textures and collision (lower-case names) in the game archives a mod brings; an archive of more than 2000 entries (a
    copy of the whole game's) counts only with img_full=1 (`full`)."""
    names = set()
    for d, _, files in os.walk(folder):
        for n in files:
            if n.lower() not in GAME_ARCHIVES:
                continue
            try:
                with open(os.path.join(d, n), "rb") as f:
                    head = f.read(8)
                    count = int.from_bytes(head[4:8], "little")
                    if len(head) < 8 or head[:4] != b"VER2" or count > (40000 if full else 2000):
                        continue
                    table = f.read(count * 32)
            except OSError:
                continue
            if len(table) < count * 32:
                continue
            for i in range(count):
                name = mod_status.low(table[i * 32 + 8:i * 32 + 32].split(b"\0")[0].decode("latin-1"))
                if len(name) > 4 and name[-4:] in (".dff", ".txd", ".col"):
                    names.add(name)
    return names


def choices_of(state):
    """The [wins] lines as (winner, loser) pairs, lower case; of two lines about the same pair the later one counts."""
    pairs = set()
    for w, l in state.get("wins", []):
        w, l = mod_status.low(w), mod_status.low(l)
        if w and l and w != l:
            pairs.discard((l, w))
            pairs.add((w, l))
    return pairs


def loose_wins(loose, packed, choices):
    return (mod_status.low(packed), mod_status.low(loose)) not in choices


def set_winner(state, winner, loser):
    """The player's choice for two mods: the only line about them."""
    two = {mod_status.low(winner), mod_status.low(loser)}
    state["wins"] = [kv for kv in state["wins"] if {mod_status.low(kv[0]), mod_status.low(kv[1])} != two] + [[winner, loser]]


def folder_bytes(path):
    total = 0
    for base, _dirs, files in os.walk(path):
        for f in files:
            try:
                total += os.path.getsize(os.path.join(base, f))
            except OSError:
                pass
    return total


def is_installer(path):
    """A Clickteam Install Creator .exe (docs/MODS.md): an archive for src/core/mods/mod_clickteam.cpp, which looks closer."""
    if ext(path) != ".exe":
        return False
    try:
        with open(path, "rb") as f:
            return b"wwgT)H" in f.read(8 << 20)
    except OSError:
        return False


def waits(path):
    """A file the inbox installs."""
    return os.path.isfile(path) and (ext(path) in ARCHIVES or is_installer(path))


def read_inbox(root):
    """What waits for the game to install it at its next start (docs/MODS.md, the inbox): archives in the inbox and in the
    mods folder, folders in the inbox (a folder in the mods folder itself is already a mod)."""
    waiting = []
    for folder in (os.path.join(root, INBOX), root):
        try:
            names = sorted(os.listdir(folder))
        except OSError:
            continue
        for n in names:
            p = os.path.join(folder, n)
            if waits(p):
                try:
                    waiting.append({"name": n, "size": os.path.getsize(p)})
                except OSError:
                    pass
            elif os.path.isdir(p) and folder != root and not n.startswith("."):
                waiting.append({"name": n, "size": folder_bytes(p)})
    return waiting


def install_inbox():
    """Install what waits in the inbox now: archives in the mods folder and in `_install`, and folders in `_install`. A .7z / .rar
    is unpacked with an installed unpacker (unpack_external); with none, or none that can open it, it stays in the inbox and the
    message says why (the install hint). Any other failed item stays too; the others still go."""
    root = mods_root()
    inbox = os.path.join(root, INBOX)
    items = []
    for folder in (inbox, root):
        try:
            names = sorted(os.listdir(folder))
        except OSError:
            continue
        for n in names:
            p = os.path.join(folder, n)
            if n.startswith("."):
                continue
            if waits(p) or (os.path.isdir(p) and folder != root):
                items.append(p)
    made, packs, held, why, installed = [], [], [], "", 0
    done = os.path.join(inbox, ".installed")
    for at, z in enumerate(items):
        stop_if_asked()
        if len(items) > 1:  # the launcher's "2 of 6"
            tc.event(item=at + 1, items=len(items), name=os.path.basename(z))
        if os.path.isdir(z):  # read where it is: a folder can be gigabytes
            m, p, q, w = install(z, keep=False, inbox=True)
        else:  # an archive, read where it is: it can be gigabytes too
            try:
                m, p, q, w = install(z, keep=False, inbox=True)
            except PasswordNeeded:  # no box in the inbox: it stays, and Add mod asks
                m, p, q, w = [], [], os.path.basename(z), "it has a password: add it with Add mod and type the password there"
        if q:  # no unpacker (or none could open it): it stays in the inbox
            held.append(q)
            why = why or w
            continue
        installed += 1
        made += m
        packs += p
        os.makedirs(done, exist_ok=True)
        target = os.path.join(done, os.path.basename(z))
        if os.path.isdir(target):
            shutil.rmtree(target)
        elif os.path.exists(target):
            os.remove(target)
        shutil.move(z, target)
    parts = []
    if installed:
        parts.append("Installed %d mod%s from %d item%s in the inbox" % (len(made), "" if len(made) == 1 else "s", installed,
                     "" if installed == 1 else "s"))
    if held:
        parts.append(("%s was not installed and stays in the inbox" % held[0]) if len(held) == 1
                     else "%d archives were not installed and stay in the inbox" % len(held))
        parts[-1] += ": " + why
        if not installed:
            tc.fail(parts[-1], "mod_failed")
    message = ". ".join(parts) or "Nothing to install in the inbox"
    print("[mods] " + message)
    tc.event(result="ok", command="install-inbox", mods=made, queued=[], message=message, root=root)


def access_of(granted):
    """The [allow] line as the game reads it: every script permission is on unless the player revoked it (no_globals)."""
    if "no_globals" in [t.strip().lower() for t in granted.split(",")]:
        return ""
    return ",".join(mod_status.PERMISSIONS)


def listing():
    root = mods_root()
    state = read_state(root)
    switches = {k.lower(): v for k, v in state["enabled"]}
    left_off = read_left_off(root)
    order = {k.lower(): v for k, v in state["priority"]}
    allowed = {k.lower(): v for k, v in state.get("allow", [])}
    mods = []
    for path in children(root) if os.path.isdir(root) else []:
        name = os.path.basename(path)
        if not os.path.isdir(path) or name.startswith(".") or name == INBOX:
            continue
        ini = mod_ini(path)
        enabled = switched_on(ini, switches, name)
        kinds, files, size, plugins, status = describe(path)
        try:
            added = os.path.getmtime(path)
        except OSError:
            added = 0
        try:
            priority = int(order.get(name.lower(), ini.get("priority", 50)))
        except ValueError:
            priority = 50
        mods.append({"name": name, "title": ini.get("name") or name, "enabled": enabled, "kinds": kinds,
                     "files": files, "size": size, "unsupported": plugins, "pack": ini.get("pack", ""), "pack_id": ini.get("pack_id", ""), "pack_version": ini.get("pack_version", ""),
                     "left_off": mod_status.low(name) in left_off.get(pack_key(ini), ()),
                     "author": ini.get("author", ""), "version": ini.get("version", ""), "path": path,
                     "description": ini.get("description", ""), "homepage": ini.get("homepage", ""),
                     "priority": priority, "added": added, "allowed": access_of(allowed.get(name.lower(), "")),
                     "wants_script": os.path.isdir(os.path.join(path, "cleo")) or os.path.isfile(os.path.join(path, "scripts", "main.lua")),
                     "_files": mod_files(path), "_packed": archived_names(path, truthy(ini.get("img_full", "0"))) if enabled else set(), "_status": status, "_id": ini.get("id", "")})
    # conflicts: another mod that replaces the same file names; the higher priority (then the later name) wins
    # (`by_order`); a single file wins over one in a game archive unless the player chose otherwise (`wins_over`)
    choices = choices_of(state)
    for m in mods:
        shared = set()
        m.update(conflicts=[], by_order=[], wins_over=[])
        for o in mods:
            if o is m or not (m["enabled"] and o["enabled"]):
                continue
            same = m["_files"] & o["_files"] | m["_packed"] & o["_packed"]
            over, under = m["_files"] & o["_packed"], m["_packed"] & o["_files"]
            if same or over or under:
                m["conflicts"].append(o["name"])
                shared |= same | over | under
            if same:
                m["by_order"].append(o["name"])
            if (over and loose_wins(m["name"], o["name"], choices)) or (under and not loose_wins(o["name"], m["name"], choices)):
                m["wins_over"].append(o["name"])
        for key in ("conflicts", "by_order", "wins_over"):
            m[key].sort()
        m["conflict_files"] = len(shared)
    # does it work: the game's own answer of its last start, else a guess (tools/mod_status.py)
    records = mod_status.read_records(root)
    on = {mod_status.low(n) for m in mods if m["enabled"] for n in (m["name"], m["title"], m["_id"]) if n}
    for m in mods:
        rec, status = records.get(mod_status.low(m["name"])), m["_status"]
        m["chip"], m["why"], m["why_n"], m["why_name"] = mod_status.decide(
            rec, m["enabled"], bool(m["allowed"]), status.print(), lambda name: mod_status.low(name) in on, status.guess())
        for k in ("_files", "_packed", "_status", "_id"):
            del m[k]
    mods.sort(key=lambda m: (-m["added"], m["name"].lower()))
    inbox = read_inbox(root)
    for m in mods:
        print("%-3s %-40s %s, %d files" % ("on" if m["enabled"] else "off", m["name"], "/".join(m["kinds"]) or "-", m["files"]))
    if not mods:
        print("[mods] no mods in " + root)
    tc.event(result="ok", command="list", root=root, exists=os.path.isdir(root), mods=mods, inbox=inbox)


def switched_on(ini, switches, name):
    """Is the mod on: the mod manager's switch (modmanager.ini, lower-case name -> value), else its own mod.ini."""
    own = switches.get(name.lower())
    return truthy(own) if own is not None else ini.get("enabled", "1") not in ("0", "false", "no", "off")


LEFT_OFF = "modpacks.ini"  # per pack the parts that stay off when it is switched on again (src/core/mods/mod_pack.h: the same file and rule)


def pack_key(ini):
    return mod_status.low(ini.get("pack", "").strip())


def read_left_off(root):
    out, now = {}, None
    try:
        with open(os.path.join(root, LEFT_OFF), encoding="utf-8", errors="surrogateescape") as f:
            for line in map(str.strip, f):
                if not line or line[0] == ";":
                    continue
                if line[0] == "[" and line[-1] == "]":
                    now = out.setdefault(mod_status.low(line[1:-1]), set())
                elif now is not None:
                    now.add(mod_status.low(line))
    except OSError:
        pass
    return out


def write_left_off(root, left_off):
    path = os.path.join(root, LEFT_OFF)
    with open(path + ".tmp", "w", encoding="utf-8", errors="surrogateescape", newline="\n") as f:
        f.write("; parts of a mod pack that stay off when the whole pack is switched on again\n")
        for key in sorted(left_off):
            f.write("[%s]\n%s" % (key, "".join(n + "\n" for n in sorted(left_off[key]))))
    os.replace(path + ".tmp", path)


def note_left_off(root, state, names):
    """Before `names` are switched off together: a pack that is off as a whole then keeps which of its parts were off already."""
    switches = {k.lower(): v for k, v in state["enabled"]}
    off = {mod_status.low(n) for n in names}
    packs = {}
    for path in children(root) if os.path.isdir(root) else []:
        n = os.path.basename(path)
        if not os.path.isdir(path) or n.startswith(".") or n == INBOX:
            continue
        ini = mod_ini(path)
        if pack_key(ini):
            packs.setdefault(pack_key(ini), []).append((mod_status.low(n), switched_on(ini, switches, n)))
    left_off, changed = read_left_off(root), False
    for key, parts in packs.items():
        if any(on for _, on in parts) and not any(on and n not in off for n, on in parts) and sum(n in off for n, _ in parts) >= 2:
            left_off[key] = {n for n, on in parts if not on}
            changed = True
    if changed:
        write_left_off(root, left_off)


def switch_all(on):
    root = mods_root()
    state = read_state(root)
    names = [os.path.basename(p) for p in (children(root) if os.path.isdir(root) else [])
             if os.path.isdir(p) and not os.path.basename(p).startswith(".") and os.path.basename(p) != INBOX]
    if not on:
        note_left_off(root, state, names)
    seen = set()
    for kv in state["enabled"]:
        kv[1] = "1" if on else "0"
        seen.add(kv[0].lower())
    for n in names:
        if n.lower() not in seen:
            state["enabled"].append([n, "1" if on else "0"])
    write_state(root, state)
    message = "All %d mods are %s: applies at the next start" % (len(names), "on" if on else "off")
    print("[mods] " + message)
    tc.event(result="ok", command="enable-all" if on else "disable-all", message=message)


def load_entries(root, state, keep=""):
    """The mods in load order (names); a mod whose priority is 0 or less is switched off by it: not listed, unless it is `keep`."""
    saved = {k.lower(): v for k, v in state["priority"]}
    entries = []
    for path in children(root):
        n = os.path.basename(path)
        if not os.path.isdir(path) or n.startswith(".") or n == INBOX:
            continue
        try:
            pr = int(saved.get(n.lower(), mod_ini(path).get("priority", 50)))
        except ValueError:
            pr = 50
        if pr > 0 or n == keep:
            entries.append((pr, n.lower(), n))
    return [e[2] for e in sorted(entries)]


def write_order(root, state, names):
    """Distinct priorities for `names` in this order: steps of two from 10 while they fit under 100, else one by one (no two the same)."""
    listed = {n.lower() for n in names}
    state["priority"] = [kv for kv in state["priority"] if kv[0].lower() not in listed and os.path.isdir(os.path.join(root, kv[0]))]
    state["priority"] += [[n, str(10 + i * 2 if len(names) <= 46 else 1 + i)] for i, n in enumerate(names)]
    write_state(root, state)


def move(name, step):
    """Load order: step -1 earlier (lower priority, applied first), +1 later (wins)."""
    root, _ = find_mod(name)
    state = read_state(root)
    names = load_entries(root, state, name)
    at = names.index(name)
    to = at + step
    if 0 <= to < len(names):
        names[at], names[to] = names[to], names[at]
    write_order(root, state, names)
    message = "%s now loads %s" % (name, "later (wins more files)" if step > 0 else "earlier")
    print("[mods] " + message)
    tc.event(result="ok", command="later" if step > 0 else "earlier", name=name, message=message)


def set_order(given, wins=None):
    """Load order in one write: the named mods take the places they hold now in the order given; every other mod keeps its place.
    `wins`: [winner, loser], also the player's choice for these two (src/core/mods/mod_rank.h)."""
    for n in (wins or []) + given:
        root, _ = find_mod(n)
    state = read_state(root)
    names = load_entries(root, state)
    wanted = list(dict.fromkeys(n for n in given if n in names))
    places = [i for i, n in enumerate(names) if n in wanted]
    for i, n in zip(places, wanted):
        names[i] = n
    if wins:
        set_winner(state, *wins)
    write_order(root, state, names)
    message = "The load order is changed: applies at the next start"
    print("[mods] " + message)
    tc.event(result="ok", command="order", name=given[0], message=message)


def queue(source):
    """A .7z / .rar or an installer the python tools cannot open: copied into the inbox, the game unpacks it before its next start."""
    root = mods_root()
    inbox = os.path.join(root, INBOX)
    os.makedirs(inbox, exist_ok=True)
    target = os.path.join(inbox, os.path.basename(source))
    if not os.path.exists(target):
        check_space(root, os.path.getsize(source))
        try:
            disk_write(os.path.basename(source), shutil.copy2, source, target)
        except BaseException:  # half an archive in the inbox would be tried at every start
            if os.path.exists(target):
                os.remove(target)
            raise
    return os.path.basename(source)


def find_mod(name):
    root = mods_root()
    path = os.path.join(root, name)
    if os.path.dirname(os.path.abspath(path)) != os.path.abspath(root) or not os.path.isdir(path):
        tc.fail("no mod called %s in %s" % (name, root), "no_mod")
    return root, path


def switch(names, on):
    names = [names] if isinstance(names, str) else list(names)
    root = None
    for name in names:  # every name checked before anything is written
        root, _ = find_mod(name)
    state = read_state(root)
    if not on and len(names) > 1:
        note_left_off(root, state, names)
    for name in names:
        for kv in state["enabled"]:
            if kv[0].lower() == name.lower():
                kv[1] = "1" if on else "0"
                break
        else:
            state["enabled"].append([name, "1" if on else "0"])
    write_state(root, state)
    name = names[0]
    if len(names) > 1:
        message = "%d mods are %s: applies at the next start" % (len(names), "on" if on else "off")
    else:
        message = "%s is %s: applies at the next start (or press R in the game's mod manager)" % (name, "on" if on else "off")
    print("[mods] " + message)
    tc.event(result="ok", command="enable" if on else "disable", name=name, message=message)


def switch_script_access(name, on):
    """allow / revoke: the same [allow] line the in-game manager writes (sa_mods.cpp setScriptAccess): every permission is on
    for every mod; revoke writes no_globals (all of them off for this mod), allow takes it out again."""
    root, _ = find_mod(name)
    state = read_state(root)
    at = next((kv for kv in state["allow"] if kv[0].lower() == name.lower()), None)
    parts = [t.strip() for t in (at[1] if at else "").split(",") if t.strip() and t.strip().lower() != "no_globals"]
    parts += [] if on else ["no_globals"]
    if at:
        at[1] = ",".join(parts)
    else:
        state["allow"].append([name, ",".join(parts)])
    write_state(root, state)
    message = "%s: script access %s: applies at the next start" % (name, "allowed" if on else "revoked")
    print("[mods] " + message)
    tc.event(result="ok", command="allow" if on else "revoke", name=name, message=message)


def take_away(root, path, name):
    """to_removed for the remove commands: what is in the way is said in plain words."""
    try:
        return to_removed(root, path, name)
    except OSError as e:
        tc.fail("cannot move %s to %s: %s" % (name, bin_dir_of(root), e.strerror or e), "mod_failed")


def remove(name):
    root, path = find_mod(name)
    target = take_away(root, path, name)
    state = read_state(root)
    state["enabled"] = [kv for kv in state["enabled"] if kv[0].lower() != name.lower()]
    state["priority"] = [kv for kv in state["priority"] if kv[0].lower() != name.lower()]
    state["wins"] = [kv for kv in state["wins"] if mod_status.low(name) not in (mod_status.low(kv[0]), mod_status.low(kv[1]))]
    if os.path.isfile(os.path.join(root, STATE)):
        write_state(root, state)
    message = "Removed %s (moved to %s)" % (name, target)
    print("[mods] " + message)
    tc.event(result="ok", command="remove", name=name, moved_to=target, message=message)


def remove_pack(key):
    """Every mod of a pack (mod.ini pack_id= or pack= equal to `key`, case ignored) moves to mods-removed, as `remove` does one."""
    key = key.strip()
    if not key:  # every mod without a pack has an empty pack name
        tc.fail("remove-pack needs the name or the id of a pack", "bad_arguments")
    root = mods_root()
    names = []
    for path in children(root) if os.path.isdir(root) else []:
        n = os.path.basename(path)
        if not os.path.isdir(path) or n.startswith(".") or n == INBOX:
            continue
        ini = mod_ini(path)
        if key.lower() in (ini.get("pack_id", "").lower(), ini.get("pack", "").lower()):
            names.append(n)
    if not names:
        tc.fail("no mods of the pack %s in %s" % (key, root), "no_mod")
    bin_dir = bin_dir_of(root)
    for i, n in enumerate(names):
        METER.reset(0, len(names))
        METER.mods_done = i
        tc.stage("remove", "Removing " + n)
        take_away(root, os.path.join(root, n), n)
    state = read_state(root)
    gone = {n.lower() for n in names}
    state["enabled"] = [kv for kv in state["enabled"] if kv[0].lower() not in gone]
    state["priority"] = [kv for kv in state["priority"] if kv[0].lower() not in gone]
    if os.path.isfile(os.path.join(root, STATE)):
        write_state(root, state)
    message = "Removed %d mods of %s (moved to %s)" % (len(names), key, bin_dir)
    print("[mods] " + message)
    tc.event(result="ok", command="remove-pack", names=names, moved_to=bin_dir, message=message)


def cleanup():
    """After a stopped install: what it left (the staging folder, mods half moved) is undone. Safe to run any time."""
    root = mods_root()
    did, clear = recover(root) if os.path.isdir(root) else (False, True)
    message = "Cleaned up what the stopped install left behind" if did else "Nothing to clean up"
    if not clear:
        message = "A file in the mods folder is in use: the stopped install is undone at the next try"
    print("[mods] " + message)
    tc.event(result="ok", command="cleanup", message=message)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--progress", choices=("text", "json"), default="text", help="json: events for the launcher")
    # the same option after the command; SUPPRESS keeps a value given before it
    after = argparse.ArgumentParser(add_help=False)
    after.add_argument("--progress", choices=("text", "json"), default=argparse.SUPPRESS, help=argparse.SUPPRESS)
    ap.add_argument("--json", action="store_true", help="profile / meta / snapshot / export / import: one JSON document")
    after.add_argument("--json", action="store_true", default=argparse.SUPPRESS, help=argparse.SUPPRESS)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list", parents=[after])
    sub.add_parser("where", parents=[after])
    i = sub.add_parser("install", parents=[after])
    # dup-ok: a list of argparse options has the token shape of every tool's options
    i.add_argument("path", nargs="+")
    i.add_argument("--one", action="store_true", help="keep a pack together as one mod")
    i.add_argument("--pack-id", default="", help="a known pack (docs/MOD_PACKS.md): its mods carry pack_id=; installing it again replaces them")
    i.add_argument("--pack-name", default="", help="the group name the pack's mods carry (pack=)")
    i.add_argument("--pack-version", default="", help="pack_version= of the pack's mods")
    i.add_argument("--leave-off", action="append", default=[], help="a part of the pack that is installed switched off (repeatable)")
    i.add_argument("--priority", action="append", default=[], help="PART=N load priority 0-100 (repeatable)")
    i.add_argument("--skip", action="append", default=[], help="a part of a PC game folder that is not installed (its folder's name holds this; repeatable)")
    i.add_argument("--leave-out", action="append", default=[], help="a file of this name is not installed (repeatable)")
    i.add_argument("--whole-archive", action="store_true", help="the pack's own whole-game archives (gta3.img ...) are used: writes img_full=1 into every part's mod.ini")
    i.add_argument("--archive-of", action="append", default=[], metavar="PART", help="the same, only for the parts whose name holds this (repeatable)")
    i.add_argument("--replace", action="append", default=[], help="mods of other packs with this in their name are set aside when the install brings one (repeatable)")
    for p in (i, sub.add_parser("install-inbox", parents=[after])):
        p.add_argument("--big", action="store_true", help=argparse.SUPPRESS)  # older scripts: there is nothing to ask any more
    sub.add_parser("cleanup", parents=[after])
    sub.add_parser("remove-pack", parents=[after]).add_argument("name")
    sub.add_parser("enable-all", parents=[after])
    sub.add_parser("disable-all", parents=[after])
    for verb in ("enable", "disable", "order"):
        p = sub.add_parser(verb, parents=[after])
        p.add_argument("name", nargs="+")
        if verb == "order":
            p.add_argument("--wins", nargs=2, metavar=("WINNER", "LOSER"), help="the player's choice for two mods: also over a single file or a game archive")
    for verb in ("remove", "earlier", "later", "allow", "revoke"):
        sub.add_parser(verb, parents=[after]).add_argument("name")
    import mod_profiles  # imports this module: loaded here, not at the top
    mod_profiles.add_parsers(sub, after)
    a = ap.parse_args()
    SECRET["password"] = os.environ.pop(PASSWORD_ENV, "")  # once, and no tool started later inherits it
    if a.progress == "json":
        tc.set_json_progress()
    if a.cmd in ("install", "install-inbox", "remove-pack"):  # Cancel: the launcher's SIGTERM stops the work and undoes it
        for sig in (signal.SIGTERM, signal.SIGINT, getattr(signal, "SIGBREAK", signal.SIGINT)):  # Windows: a Cancel is Ctrl+Break to the process group
            signal.signal(sig, _stop)
    if a.cmd in mod_profiles.COMMANDS:
        mod_profiles.run(a)
    elif a.cmd == "list":
        listing()
    elif a.cmd == "where":
        print(mods_root())
        tc.event(result="ok", command="where", root=mods_root())
    elif a.cmd == "install":
        if not (a.pack_id == "" or all(c.isalnum() or c in "-_." for c in a.pack_id)):
            tc.fail("a pack id has letters, digits, - _ . only", "bad_arguments")
        prio = {}
        for item in a.priority:
            k, sep, v = item.rpartition("=")
            if not sep or not v.strip().lstrip("-").isdigit():
                tc.fail("--priority wants PART=NUMBER", "bad_arguments")
            prio[k] = int(v)
        PACK.update({"id": a.pack_id, "name": a.pack_name, "version": a.pack_version, "leave_off": a.leave_off, "priority": prio, "skip": a.skip, "replace": a.replace, "leave_out": a.leave_out, "whole_archive": a.whole_archive, "archive_of": a.archive_of})
        install_many(a.path, a.one)
    elif a.cmd == "cleanup":
        cleanup()
    elif a.cmd == "remove-pack":
        remove_pack(a.name)
    elif a.cmd == "install-inbox":
        install_inbox()
    elif a.cmd in ("enable-all", "disable-all"):
        switch_all(a.cmd == "enable-all")
    elif a.cmd in ("earlier", "later"):
        move(a.name, 1 if a.cmd == "later" else -1)
    elif a.cmd == "order":
        set_order(a.name, a.wins)
    elif a.cmd in ("enable", "disable"):
        switch(a.name, a.cmd == "enable")
    elif a.cmd in ("allow", "revoke"):
        switch_script_access(a.name, a.cmd == "allow")
    else:
        remove(a.name)


if __name__ == "__main__":
    main()
