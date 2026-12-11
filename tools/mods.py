#!/usr/bin/env python3
"""The mods folder from outside the game: list, install, switch on / off, remove. Standard library only.

    python tools/mods.py list                      the mods, their state and kind (JSON with --progress json)
    python tools/mods.py install PATH... [--one]   .zip files, folders and single mod files into the mods folder; a .7z / .rar goes
                                                   is unpacked with an installed unar / 7zz / 7z / unrar / bsdtar when there is one,
                                                   else it goes to the inbox (mods/_install): the game unpacks it when it starts
    python tools/mods.py enable-all | disable-all  every mod
    python tools/mods.py earlier NAME | later NAME  the load order (a later mod wins the files it shares)
    python tools/mods.py enable NAME | disable NAME   the switch the in-game manager (F6) has (mods/modmanager.ini);
                                                      several names: all of them at once (a pack's switch)
    python tools/mods.py allow NAME | revoke NAME  script access (modmanager.ini [allow] NAME=cleo_globals, as the in-game manager writes it)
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
known. Zip entries with absolute paths, "..", drive letters or links are refused; limits: 20 000 entries, 256 MB per
file (an .img: 1 GB out of an archive, 8 GB in a folder), 2 GB per mod out of an archive; a folder over 2 GB needs --big. A .7z / .rar is unpacked by an unpacker that is already installed (unar, 7zz / 7z / 7za, unrar, bsdtar,
looked up in PATH, run with an argument list, never a shell, nothing downloaded; SA_MODS_EXTERNAL=0 turns it off) into the
staging folder and checked like a zip (entries, sizes, unsafe names, links); without one, or when it fails, the archive is
copied into the inbox and the game opens it with libarchive (and the same unpackers) before it starts. docs/MODS.md says
what the game does with each file type.
"""
import argparse
import datetime
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import toolchain as tc  # noqa: E402
import backup  # noqa: E402  (data_dir)

MAX_ENTRIES = 20000
MAX_FILE = 256 << 20          # the size rules of src/game/sa_mod_limits.h (tools/imgtxd_check.py compares them)
MAX_TOTAL = 2048 << 20        # out of an archive; a folder over it: asked first (--big is the yes), then the free space counts
MAX_IMG_ARCHIVED = 1024 << 20  # an .img: the loader reads its entries one at a time
MAX_IMG_FOLDER = 8192 << 20
DISK_RESERVE = 1024 << 20     # left free after a big copy
ASK_BIG = "mod_ask_big"       # the failure code whose message is a question: the same command with --big is the yes

DISC = {".dff", ".txd", ".col", ".ifp", ".png", ".tga", ".dds", ".bmp"}
DATA = {".ide", ".ipl", ".dat", ".cfg", ".zon"}
SCRIPT = {".lua"}
PROGRAM = {".cs", ".cs3", ".cs4", ".cm", ".cleo", ".asi", ".dll", ".exe"}
AUDIO = {".wav", ".mp3", ".ogg", ".fxt", ".gxt", ".sf"}
USEFUL = DISC | DATA | SCRIPT | PROGRAM | AUDIO
IMAGES = {".png", ".jpg", ".jpeg", ".tga", ".dds", ".bmp"}
GAME_TREE = {"models", "data", "anim", "cleo", "text", "audio", "movies", "scripts", "gta3.img", "modloader", "stream",
             "icons"}
WRAPPERS = {"gta san andreas", "gta sa", "gtasa", "gta_sa", "gta-sa", "san andreas", "mods", "mod", "files", "install",
            "game folder", "to sa folder", "modloader"}
JUNK = {"__macosx", ".ds_store", "thumbs.db", "desktop.ini"}
STATE = "modmanager.ini"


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
    src/game/sa_mod_install.cpp does."""
    us = name.find("_")
    if 8 <= us <= 10 and us + 1 < len(name):
        ident = name[:us]
        digits = ident.isascii() and ident.isdigit()
        token = ident.isascii() and ident.isalnum() and any(c.isdigit() for c in ident) and any(c.isalpha() for c in ident)
        if digits or token:
            return name[us + 1:]
    return name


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


def check_archived_size(rel, size):
    img = ext(rel) == ".img"
    most = MAX_IMG_ARCHIVED if img else MAX_FILE
    if size > most:
        tc.fail("%s is larger than %d MB%s" % (rel, most >> 20, " (unpack it and install the folder)" if img else ""), "mod_too_big")


def unzip(path, dest):
    with zipfile.ZipFile(path) as z:
        infos = z.infolist()
        if len(infos) > MAX_ENTRIES:
            tc.fail("the zip has more than %d entries" % MAX_ENTRIES, "mod_too_big")
        total = 0
        for info in infos:
            rel = safe_member(info.filename)
            if rel is None:
                tc.fail("the zip holds an unsafe path (%s): refused" % info.filename, "mod_unsafe")
            mode = info.external_attr >> 16
            if stat.S_ISLNK(mode):
                tc.fail("the zip holds a link (%s): refused" % info.filename, "mod_unsafe")
            if not rel or info.is_dir():
                continue
            check_archived_size(rel, info.file_size)
            total += info.file_size
            if total > MAX_TOTAL:
                tc.fail("the zip unpacks to more than %d MB" % (MAX_TOTAL >> 20), "mod_too_big")
            target = os.path.join(dest, *rel.split("/"))
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with z.open(info) as src, open(target, "wb") as out:
                shutil.copyfileobj(src, out)


EXTERNAL_NAMES = ("unar", "7zz", "7z", "7za", "unrar", "bsdtar") + (("tar",) if sys.platform in ("darwin", "win32") else ())


def external_tools():
    """The unpackers found on this computer, best first: [(name, path)]. Only these names, only in PATH and the usual install
    folders (the same list as src/game/sa_mod_external.h). SA_MODS_EXTERNAL=0: none."""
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
        for d in dirs:
            p = os.path.join(d, name + (".exe" if sys.platform == "win32" else ""))
            if os.path.isfile(p) and os.access(p, os.X_OK):
                found.append((name, p))
                break
    return found


def external_argv(name, path, archive, out):
    """The argument list (no shell) that unpacks `archive` into `out`; the same as src/game/sa_mod_external.h."""
    if name == "unar":
        return [path, "-q", "-D", "-f", "-o", out, archive]
    if name == "unrar":
        return [path, "x", "-y", "-o+", "-idq", "-p-", archive, out + os.sep]
    if name in ("bsdtar", "tar"):
        return [path, "-x", "-f", archive, "-C", out]
    return [path, "x", "-y", "-bso0", "-bsp0", "-aoa", "-o" + out, "--", archive]  # 7zz / 7z / 7za


def tree_size(folder):
    """(entries, bytes) of a tree without following links."""
    entries = total = 0
    for d, dirs, files in os.walk(folder):
        entries += len(dirs) + len(files)
        for f in files:
            try:
                st = os.lstat(os.path.join(d, f))
                if stat.S_ISREG(st.st_mode):
                    total += st.st_size
            except OSError:
                pass
    return entries, total


def no_unpacker_hint():
    fix = {"win32": "winget install 7zip.7zip", "darwin": "brew install unar"}.get(sys.platform, "sudo apt install unar")
    return ("no unpacker for it was found on this computer (looked for unar, 7zz, 7z, 7za, unrar, bsdtar). To open it here: %s "
            "(macOS: brew install unar; Windows: winget install 7zip.7zip; Linux: sudo apt install unar), or repack it as a .zip" % fix)


def unpack_external(archive, dest):
    """Unpacks a .rar / .7z with the first installed unpacker that works into `dest` (empty), checking the tree like unzip.
    (True, ""): unpacked. (False, why): no tool, or none could open it (the caller keeps the archive in the inbox and says why).
    An unsafe or too big archive stops the command (tc.fail), as a zip does."""
    tools = external_tools()
    if not tools:
        why = no_unpacker_hint()
        print("[mods] " + os.path.basename(archive) + ": " + why)
        return False, why
    work = os.path.join(dest, ".sa-ext")
    for name, path in tools:
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
        log = tempfile.TemporaryFile()
        try:
            proc = subprocess.Popen(external_argv(name, path, archive, work), stdin=subprocess.DEVNULL, stdout=log,
                                    stderr=subprocess.STDOUT)
        except OSError:
            continue
        over = False
        while proc.poll() is None:
            try:
                proc.wait(1.0)
            except subprocess.TimeoutExpired:
                n, b = tree_size(work)
                if n > MAX_ENTRIES or b > MAX_TOTAL:
                    proc.kill()
                    proc.wait()
                    over = True
        log.close()
        if over:
            tc.fail("the archive unpacks to more than %d MB or %d entries: refused" % (MAX_TOTAL >> 20, MAX_ENTRIES), "mod_too_big")
        if proc.returncode != 0 or not os.listdir(work):
            continue
        if [n for n in os.listdir(dest) if n != ".sa-ext"]:  # a tool wrote "../x": outside the unpacking folder
            tc.fail("the archive holds an unsafe path (a file outside the unpacking folder): refused", "mod_unsafe")
        count = total = 0
        for d, dirs, files in os.walk(work):
            for n in dirs + files:
                p = os.path.join(d, n)
                rel = os.path.relpath(p, work).replace(os.sep, "/")
                if safe_member(rel) != rel:
                    tc.fail("the archive holds an unsafe path (%s): refused" % rel, "mod_unsafe")
                count += 1
                if count > MAX_ENTRIES:
                    tc.fail("the archive has more than %d entries" % MAX_ENTRIES, "mod_too_big")
                st = os.lstat(p)
                if stat.S_ISLNK(st.st_mode) or not (stat.S_ISREG(st.st_mode) or stat.S_ISDIR(st.st_mode)):
                    os.remove(p)  # links and special files are never kept
                elif stat.S_ISREG(st.st_mode):
                    check_archived_size(rel, st.st_size)
                    total += st.st_size
                    if total > MAX_TOTAL:
                        tc.fail("the archive unpacks to more than %d MB" % (MAX_TOTAL >> 20), "mod_too_big")
        for n in os.listdir(work):
            shutil.move(os.path.join(work, n), os.path.join(dest, n))
        shutil.rmtree(work, ignore_errors=True)
        print("[mods] %s unpacked with %s" % (os.path.basename(archive), name))
        return True, ""
    shutil.rmtree(work, ignore_errors=True)
    why = "the unpackers on this computer could not open it (damaged or password protected?). Or repack it as a .zip"
    print("[mods] %s: %s" % (os.path.basename(archive), why))
    return False, why


def gb_text(n):
    """8.5 GB, 340 MB (gbText of src/game/sa_mod_limits.h)."""
    return "%.1f GB" % (n / (1 << 30)) if n >= 1000 << 20 else "%d MB" % ((n + (1 << 20) - 1) >> 20)


def big_question(name, size):
    return "%s is %s. Big mods take disk space and memory. Install it anyway?" % (name, gb_text(size))


def clone_file(src, dst):
    """The copy of a file that shares its blocks (APFS): takes no time and no space. False: not possible here."""
    if sys.platform != "darwin":
        return False
    try:
        import ctypes
        return ctypes.CDLL(None).clonefile(os.fsencode(src), os.fsencode(dst), 0) == 0
    except (OSError, AttributeError):
        return False


def copy_folder(src, dest, big=False):
    files, total = [], 0
    for d, dirs, names in os.walk(src):
        dirs[:] = [x for x in dirs if not os.path.islink(os.path.join(d, x))]
        rel = os.path.relpath(d, src)
        os.makedirs(os.path.join(dest, rel), exist_ok=True)
        for f in names:
            p = os.path.join(d, f)
            if os.path.islink(p) or not os.path.isfile(p):
                continue
            size = os.path.getsize(p)
            most = MAX_IMG_FOLDER if ext(f) == ".img" else MAX_FILE
            if size > most:
                tc.fail("%s is larger than %d MB" % (f, most >> 20), "mod_too_big")
            total += size
            files.append((p, os.path.join(dest, rel, f), size))
            if len(files) > MAX_ENTRIES:
                tc.fail("the folder has more than %d files" % MAX_ENTRIES, "mod_too_big")
    if total > MAX_TOTAL and not big:
        tc.fail(big_question(os.path.basename(src), total), ASK_BIG)
    left, checked = total, total <= MAX_FILE
    for p, to, size in files:
        if not (size >= 16 << 20 and clone_file(p, to)):
            if not checked:  # the first real copy: a full disk is said now, not after 6 GB
                checked = True
                free = shutil.disk_usage(dest).free
                if free < left + DISK_RESERVE:
                    tc.fail("not enough disk space: it needs %s, %s is free" % (gb_text(left + DISK_RESERVE), gb_text(free)), "no_space")
            shutil.copy2(p, to)
        left -= size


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


def place(staging, fallback, root, one, source_name):
    """The unpacked tree in `staging` moved into the mods folder as one mod or several (sa_modmgr.cpp place)."""
    remove_junk(staging)
    top, candidate, via_modloader, into_mod = staging, "", False, False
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

    if via_modloader and not into_mod:
        found = sub_mods(top)
        if not found and holds_useful(top):
            consider(top, candidate or fallback)
        for m in found:
            consider(m, os.path.basename(m))
    elif holds_useful(top):
        consider(top, candidate or fallback)
    if not outs:
        tc.fail("no mod files found (expected .dff .txd .ide .dat .cfg .ifp .col or .lua files, or a game-tree folder like "
                "models/ or data/)", "mod_empty")
    made = []
    for folder, name, pack in outs:
        to = unique_dir(root, clean_name(name))
        shutil.move(folder, to)
        with open(os.path.join(to, "mod.ini"), "a", encoding="utf-8") as f:
            if pack:
                f.write("pack=%s\n" % pack)
            f.write("installed_from=%s\n" % source_name)
        made.append(os.path.basename(to))
    return made, packs


def install(source, one=False, keep=True, big=False, inbox=False):
    """One source; returns (names made, packs, archive not unpacked or None, why). A .7z / .rar that no installed unpacker could
    open is copied into the inbox (keep; the inbox installer passes False: it is there already) and named. Failures stop the
    whole command (tc.fail)."""
    source = os.path.abspath(source)
    if not os.path.exists(source):
        tc.fail("not found: " + source, "not_found")
    root = mods_root()
    tc.stage("install", "Installing " + os.path.basename(source))
    e = ext(source)
    archive_ext = os.path.isfile(source) and e in (".7z", ".rar")
    if os.path.isfile(source) and e not in (".zip",) and e not in USEFUL and not archive_ext:
        tc.fail("%s is not a mod file (a .zip, a folder, or a file such as .dff .txd .ide .dat .cfg .lua)" %
                os.path.basename(source), "mod_unknown")
    os.makedirs(root, exist_ok=True)
    staging = os.path.join(root, ".staging")
    shutil.rmtree(staging, ignore_errors=True)
    os.makedirs(staging)
    try:
        fallback = without_site_id(os.path.splitext(os.path.basename(source))[0] if os.path.isfile(source) else os.path.basename(source))
        if os.path.isdir(source):
            if not inbox and os.path.commonpath([source, os.path.abspath(root)]) in (source, os.path.abspath(root)):
                tc.fail("that folder is (or holds) the mods folder itself", "mod_unsafe")
            copy_folder(source, os.path.join(staging, without_site_id(os.path.basename(source))), big)
        elif e == ".zip":
            try:
                unzip(source, staging)
            except zipfile.BadZipFile:
                tc.fail("%s is not a readable zip" % os.path.basename(source), "mod_bad_archive")
        elif archive_ext:
            ok, why = unpack_external(source, staging)
            if not ok:  # it stays in the inbox (the game also tries libarchive, then the same tools, when it starts)
                return [], [], queue(source) if keep else os.path.basename(source), why
        else:  # a single mod file: a mod of its own
            os.makedirs(os.path.join(staging, fallback))
            shutil.copy2(source, os.path.join(staging, fallback, os.path.basename(source)))
        made, packs = place(staging, fallback, root, one, os.path.basename(source))
    finally:
        shutil.rmtree(staging, ignore_errors=True)
    return made, packs, None, ""


def install_many(sources, one=False, big=False):
    made, packs, queued, why = [], [], [], ""
    for source in sources if not big else ():  # asked before anything is installed: the yes runs the whole command again
        if os.path.isdir(source) and folder_bytes(source) > MAX_TOTAL:
            tc.fail(big_question(os.path.basename(os.path.abspath(source)), folder_bytes(source)), ASK_BIG)
    for source in sources:
        m, p, q, w = install(source, one, big=big)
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
    message = ". ".join(parts) or "Nothing to install"
    print("[mods] " + message)
    tc.event(result="ok", command="install", mods=made, queued=queued, message=message, root=mods_root())


def read_state(root):
    """modmanager.ini as the game writes it: [enabled] name=0|1, [priority] name=N (sa_mods.cpp)."""
    state = {"enabled": [], "priority": [], "allow": []}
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
    kinds, files, size, unsupported = set(), 0, 0, 0
    for d, _, names in os.walk(folder):
        for n in names:
            e = ext(n)
            p = os.path.join(d, n)
            files += 1
            try:
                size += os.path.getsize(p)
            except OSError:
                pass
            if e in SCRIPT:
                kinds.add("script")
            elif e in (".dff", ".txd", ".col"):
                kinds.add("model")
            elif e in DATA:
                kinds.add("data")
            elif e == ".ifp":
                kinds.add("animation")
            elif e in PROGRAM or e in AUDIO:
                unsupported += 1
    return sorted(kinds), files, size, unsupported


INBOX = "_install"
ARCHIVES = {".zip", ".7z", ".rar"}


def mod_files(folder):
    """The mod's files as lower-case relative names, for conflicts (what two mods both replace)."""
    names = set()
    for d, _, files in os.walk(folder):
        for n in files:
            if ext(n) in DISC | DATA | SCRIPT | PROGRAM | AUDIO and n.lower() not in ("mod.ini", "readme.txt"):
                names.add(n.lower())
    return names


def folder_bytes(path):
    total = 0
    for base, _dirs, files in os.walk(path):
        for f in files:
            try:
                total += os.path.getsize(os.path.join(base, f))
            except OSError:
                pass
    return total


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
            if os.path.isfile(p) and ext(n) in ARCHIVES:
                try:
                    waiting.append({"name": n, "size": os.path.getsize(p)})
                except OSError:
                    pass
            elif os.path.isdir(p) and folder != root and not n.startswith("."):
                waiting.append({"name": n, "size": folder_bytes(p)})
    return waiting


def install_inbox(big=False):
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
            if (os.path.isfile(p) and ext(n) in ARCHIVES) or (os.path.isdir(p) and folder != root):
                items.append(p)
    made, packs, held, why, installed, question = [], [], [], "", 0, ""
    done = os.path.join(inbox, ".installed")
    for z in items:
        if os.path.isdir(z):  # read where it is: a folder can be gigabytes
            if not big and folder_bytes(z) > MAX_TOTAL:  # it waits for the person's yes; the others go on
                question = question or big_question(os.path.basename(z), folder_bytes(z))
                continue
            m, p, q, w = install(z, keep=False, big=big, inbox=True)
        else:  # an archive: opened outside the mods folder
            scratch = tempfile.mkdtemp(prefix="sa-inbox-")
            try:
                copy = os.path.join(scratch, os.path.basename(z))
                shutil.copy2(z, copy)
                m, p, q, w = install(copy, keep=False)
            finally:
                shutil.rmtree(scratch, ignore_errors=True)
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
    if question and not installed:
        tc.fail(question, ASK_BIG)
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
    tc.event(result="ok", command="install-inbox", mods=made, queued=[], message=message, root=root,
             **({"ask_big": question} if question else {}))


def listing():
    root = mods_root()
    state = read_state(root)
    switches = {k.lower(): truthy(v) for k, v in state["enabled"]}
    order = {k.lower(): v for k, v in state["priority"]}
    allowed = {k.lower(): v for k, v in state.get("allow", [])}
    mods = []
    for path in children(root) if os.path.isdir(root) else []:
        name = os.path.basename(path)
        if not os.path.isdir(path) or name.startswith(".") or name == INBOX:
            continue
        ini = mod_ini(path)
        enabled = switches.get(name.lower(), ini.get("enabled", "1") not in ("0", "false", "no", "off"))
        kinds, files, size, unsupported = describe(path)
        try:
            added = os.path.getmtime(path)
        except OSError:
            added = 0
        try:
            priority = int(order.get(name.lower(), ini.get("priority", 50)))
        except ValueError:
            priority = 50
        mods.append({"name": name, "title": ini.get("name") or name, "enabled": enabled, "kinds": kinds,
                     "files": files, "size": size, "unsupported": unsupported, "pack": ini.get("pack", ""),
                     "author": ini.get("author", ""), "version": ini.get("version", ""), "path": path,
                     "description": ini.get("description", ""), "homepage": ini.get("homepage", ""),
                     "priority": priority, "added": added, "allowed": allowed.get(name.lower(), ""),
                     "wants_script": os.path.isdir(os.path.join(path, "cleo")) or "cleo_globals" in ini.get("permissions", ""),
                     "_files": mod_files(path)})
    # conflicts: another mod that replaces the same file names; the higher priority (then the later name) wins
    for m in mods:
        m["conflicts"] = sorted(o["name"] for o in mods
                                if o is not m and m["_files"] & o["_files"] and (m["enabled"] and o["enabled"]))
        m["conflict_files"] = len(set().union(*[m["_files"] & o["_files"] for o in mods
                                                if o["name"] in m["conflicts"]] or [set()]))
    for m in mods:
        del m["_files"]
    mods.sort(key=lambda m: (-m["added"], m["name"].lower()))
    inbox = read_inbox(root)
    for m in mods:
        print("%-3s %-40s %s, %d files" % ("on" if m["enabled"] else "off", m["name"], "/".join(m["kinds"]) or "-", m["files"]))
    if not mods:
        print("[mods] no mods in " + root)
    tc.event(result="ok", command="list", root=root, exists=os.path.isdir(root), mods=mods, inbox=inbox)


def switch_all(on):
    root = mods_root()
    state = read_state(root)
    names = [os.path.basename(p) for p in (children(root) if os.path.isdir(root) else [])
             if os.path.isdir(p) and not os.path.basename(p).startswith(".") and os.path.basename(p) != INBOX]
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


def move(name, step):
    """Load order: step -1 earlier (lower priority, applied first), +1 later (wins). Writes distinct priorities."""
    root, _ = find_mod(name)
    state = read_state(root)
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
        entries.append([pr, n.lower(), n])
    entries.sort()
    at = next(i for i, e in enumerate(entries) if e[2] == name)
    to = at + step
    if 0 <= to < len(entries):
        entries[at], entries[to] = entries[to], entries[at]
    state["priority"] = [[e[2], str(min(100, 10 + i * 2))] for i, e in enumerate(entries)]
    write_state(root, state)
    message = "%s now loads %s" % (name, "later (wins more files)" if step > 0 else "earlier")
    print("[mods] " + message)
    tc.event(result="ok", command="later" if step > 0 else "earlier", name=name, message=message)


def queue(source):
    """A .7z / .rar the python tools cannot open: copied into the inbox, the game unpacks it before its next start."""
    root = mods_root()
    inbox = os.path.join(root, INBOX)
    os.makedirs(inbox, exist_ok=True)
    target = os.path.join(inbox, os.path.basename(source))
    if not os.path.exists(target):
        shutil.copy2(source, target)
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
    """allow / revoke: the same [allow] line the in-game manager writes (sa_mods.cpp setPermission): the folder name = cleo_globals;
    revoke takes cleo_globals out (a line left empty is not written)."""
    root, _ = find_mod(name)
    state = read_state(root)
    perm = "cleo_globals"
    at = next((kv for kv in state["allow"] if kv[0].lower() == name.lower()), None)
    parts = [t.strip() for t in (at[1] if at else "").split(",") if t.strip() and t.strip().lower() != perm]
    if on:
        parts.append(perm)
    if at:
        at[1] = ",".join(parts)
    else:
        state["allow"].append([name, ",".join(parts)])
    write_state(root, state)
    message = "%s: script access %s: applies at the next start" % (name, "allowed" if on else "revoked")
    print("[mods] " + message)
    tc.event(result="ok", command="allow" if on else "revoke", name=name, message=message)


def remove(name):
    root, path = find_mod(name)
    # beside the mods folder (the default: <data>/mods-removed), so a scratch SA_MODS_DIR leaves the real data home alone
    bin_dir = os.path.join(os.path.dirname(os.path.abspath(root)), "mods-removed")
    os.makedirs(bin_dir, exist_ok=True)
    target = unique_dir(bin_dir, name + "-" + datetime.datetime.now().strftime("%Y%m%d-%H%M%S"))
    shutil.move(path, target)
    state = read_state(root)
    state["enabled"] = [kv for kv in state["enabled"] if kv[0].lower() != name.lower()]
    state["priority"] = [kv for kv in state["priority"] if kv[0].lower() != name.lower()]
    if os.path.isfile(os.path.join(root, STATE)):
        write_state(root, state)
    message = "Removed %s (moved to %s)" % (name, target)
    print("[mods] " + message)
    tc.event(result="ok", command="remove", name=name, moved_to=target, message=message)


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
    i.add_argument("path", nargs="+")
    i.add_argument("--one", action="store_true", help="keep a pack together as one mod")
    for p in (i, sub.add_parser("install-inbox", parents=[after])):
        p.add_argument("--big", action="store_true", help="yes, install a folder over %d MB" % (MAX_TOTAL >> 20))
    sub.add_parser("enable-all", parents=[after])
    sub.add_parser("disable-all", parents=[after])
    for verb in ("enable", "disable"):
        sub.add_parser(verb, parents=[after]).add_argument("name", nargs="+")
    for verb in ("remove", "earlier", "later", "allow", "revoke"):
        sub.add_parser(verb, parents=[after]).add_argument("name")
    import mod_profiles  # imports this module: loaded here, not at the top
    mod_profiles.add_parsers(sub, after)
    a = ap.parse_args()
    if a.progress == "json":
        tc.set_json_progress()
    if a.cmd in mod_profiles.COMMANDS:
        mod_profiles.run(a)
    elif a.cmd == "list":
        listing()
    elif a.cmd == "where":
        print(mods_root())
        tc.event(result="ok", command="where", root=mods_root())
    elif a.cmd == "install":
        install_many(a.path, a.one, a.big)
    elif a.cmd == "install-inbox":
        install_inbox(a.big)
    elif a.cmd in ("enable-all", "disable-all"):
        switch_all(a.cmd == "enable-all")
    elif a.cmd in ("earlier", "later"):
        move(a.name, 1 if a.cmd == "later" else -1)
    elif a.cmd in ("enable", "disable"):
        switch(a.name, a.cmd == "enable")
    elif a.cmd in ("allow", "revoke"):
        switch_script_access(a.name, a.cmd == "allow")
    else:
        remove(a.name)


if __name__ == "__main__":
    main()
