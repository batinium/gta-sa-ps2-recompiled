#!/usr/bin/env python3
"""Back up the compiled game and put it back, so that a reinstall or another computer of the same kind needs no new build.
Standard library only.

    python tools/game_backup.py [--game T[,T]] make FOLDER     one file with the game that was built, into FOLDER
    python tools/game_backup.py [--game T[,T]] restore FILE    the game from such a file, in its place
    python tools/game_backup.py [--game T[,T]] check FILE      whether it could be restored here; changes nothing

--game: the titles of an app with several (GTA Stories: vcs, lcs); without it all of them. A restore puts back those of the asked titles
that are in the file.

The file is a zip with backup.json (what is in it, for which system, processor and source, the sizes and the SHA-256), <title>/<program>
and, of a Windows game, the libraries beside it without which it does not start (program_libraries.py: a fixed list, and of that what the
program asks for); on macOS and Linux it needs nothing beside it. No saves, no settings, no mods, no path of this computer. It is made from
the player's own disc: it stays with the player, nothing here sends it anywhere.

A restore reads a program out of a file, so it is strict: only the names above, each once, no path, no link, the size and the SHA-256 the
file says. The game's name, the system, the processor and the source have to be this copy's, else it says why and changes nothing. All of
it is written and checked beside the old game first, then changed over by renaming; when that fails, or is cut off (file_swap.py), the
old one is put back: at once, or at the next start of this program or of doctor.py. A program
that was put back counts as built (doctor.py asks restored_current below): the converted code is not needed to play.
With --progress json (or SA_PROGRESS=json) it prints events for the launcher.
"""
import argparse
import datetime
import hashlib
import json
import os
import platform
import re
import shutil
import stat
import subprocess
import sys
import time
import zipfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import file_swap  # noqa: E402
import games  # noqa: E402
import program_libraries  # noqa: E402

FORMAT = 1
KIND = "compiled game"
MANIFEST = "backup.json"
MANIFEST_LIMIT = 1 << 20
PROGRAM_LIMIT = 4 << 30
ROOM = 64 << 20  # left free on the drive
# build_info.json's fields that say what the program was made from; its paths (the disc, the converted code) stay here
INFO = ("source", "inputs_hash", "generated_inputs", "generated_revision", "opt", "cpu", "time", "game", "rhi_vulkan", "streamline")


def restored_current(info, recompile, game):
    """For the check of a build (doctor.py): a restored program that this source would build just the same. The converted code it came
    from is not on this computer, and only a new build needs it."""
    if not (info or {}).get("restored"):
        return False
    made_with = getattr(recompile, "revision", None)
    return info.get("generated_inputs") == wanted_inputs(recompile, game) and \
        (made_with is None or int(info.get("generated_revision") or 0) >= made_with())


def wanted_inputs(recompile, game):
    """What the converted code's stamp would say here (recompile.py inputs_hash: a game with one title may take no name)."""
    return recompile.inputs_hash(game) if recompile.inputs_hash.__code__.co_argcount else recompile.inputs_hash()


def system_name():
    """The system the program runs on: a program for Linux uses its libraries, so there the distribution counts too."""
    if platform.system() == "Darwin":
        return "macOS"
    if platform.system() == "Windows":
        return "Windows"
    names = {}
    try:
        with open("/etc/os-release", encoding="utf-8") as f:
            for line in f:
                key, _, value = line.strip().partition("=")
                names[key] = value.strip("\"'")
    except OSError:
        pass
    return " ".join(x for x in (platform.system(), names.get("ID", ""), names.get("VERSION_ID", "")) if x)


def system_release():
    """macOS' number: a program built on a newer one may not start on an older one. 0 elsewhere."""
    return int((platform.mac_ver()[0] or "0").split(".")[0]) if platform.system() == "Darwin" else 0


def describe_title():
    """One title as it is here (run as a program of its own: a toolchain knows one title)."""
    import toolchain as tc
    import backup
    import recompile
    file_swap.end_cut_off(tc.BUILD)
    info = None
    try:
        with open(os.path.join(tc.BUILD, "build_info.json"), encoding="utf-8") as f:
            info = json.load(f)
    except (OSError, ValueError):
        pass
    wanted = wanted_inputs(recompile, tc.GAME)
    program = os.path.join(tc.BUILD, os.path.basename(tc.SA_EXE))
    # a build made by hand from converted code of another folder (build.py --generated) is not what this source makes: doctor.py says so too
    code, own = tc.cached_value(tc.BUILD_DIR, "SA_GENERATED_DIR"), recompile.generated_root(tc.GAME)
    other = bool(code) and not (info or {}).get("restored") and os.path.realpath(code) != os.path.realpath(os.path.join(own, "ee"))
    return {"title": tc.GAME, "name": tc.GAME_TITLE, "folder": tc.BUILD, "program": os.path.basename(program),
            "built": os.path.isfile(program), "info": info, "inputs_hash": tc.game_inputs_hash(), "generated_inputs": wanted,
            "cpu": tc.cpu_level() or "", "version": GAME.version(), "running": backup.game_running(),
            "other_code": other, "current": not other and bool(info) and info.get("game", tc.GAME) == tc.GAME and info.get("inputs_hash") == tc.game_inputs_hash() and info.get("generated_inputs") == wanted}


def ask(title):
    """describe() of a title."""
    env = dict(os.environ, RECOMP_GAME=GAME["id"])
    variable = GAME["phone"].get("pack_build", {}).get("title_variable")
    if title and variable:
        env[variable] = title
    done = subprocess.run([sys.executable, "-I", "-X", "utf8", os.path.abspath(__file__), "describe"], env=env, stdout=subprocess.PIPE)
    try:
        return json.loads(done.stdout.decode("utf-8").splitlines()[-1])
    except (ValueError, IndexError):
        tc.fail("this folder's tools could not say what is built here", "python_failed")


def titles_here():
    return list(GAME["phone"].get("titles", {}).get("ids", ())) or [""]


def libraries_in(folder):
    """The libraries a backup may hold that lie in `folder`: name -> path."""
    return {n: os.path.join(folder, n) for n in program_libraries.KNOWN if os.path.isfile(os.path.join(folder, n))}


def game_libraries(program, there, dlss):
    """Of `there` (name -> path) what the game needs: what its program asks for, and NVIDIA's when it was built with DLSS."""
    return program_libraries.asked_for(program, there) + sorted(n for n in program_libraries.OPENED if dlss and n in there)


def not_known(program, folder):
    """What the program needs from its folder and a backup does not hold: names that are not on the list, and those on it that are gone."""
    names = {n.lower(): n for n in os.listdir(folder)}
    there = {names[n]: os.path.join(folder, names[n]) for n in names if n.endswith(".dll")}
    asked = {n.lower() for p in [program] + [there[n] for n in program_libraries.asked_for(program, there)] for n in program_libraries.imports(p)}
    known = {n.lower() for n in program_libraries.IMPORTED}
    return sorted(n for n in asked if (n in names) != (n in known))


def changed_source():
    """True when files the game is built from differ from this copy's commit, so that the version alone does not say what it was made from; None:
    no git here."""
    try:
        done = subprocess.run(["git", "-C", tc.ROOT, "-c", "core.quotePath=false", "status", "--porcelain", "--no-renames", "--untracked-files=all"],
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    except OSError:
        return None
    if done.returncode != 0:
        return None
    names = {line[3:].strip('"') for line in done.stdout.decode("utf-8", "replace").splitlines()}
    return bool(names) and not names.isdisjoint(tc.game_input_files())


def which_build(part, version):
    """The build in words, for the log: its version, its source, by hand or not, its optimisation."""
    info = part["info"]
    source = info.get("source") if isinstance(info.get("source"), dict) else {}
    words = ["version %s" % version, "source %s" % str(source.get("commit") or info.get("inputs_hash") or "?")[:10]]
    words += ["with files changed by hand"] if part.get("changed") else []
    words += [str(info["opt"]).split(" - ")[0]] if info.get("opt") else []
    return ", ".join(words)


def need_room(folder, size):
    free = shutil.disk_usage(folder).free
    if free < size + ROOM:
        tc.fail("%d MB are needed in %s, %d MB are free" % ((size + ROOM) >> 20, folder, free >> 20), "no_space")


def copy_counted(src, dst, size, done, total):
    """`src` to `dst` with the launcher's progress; the SHA-256 of what was read. Stops when there is more than `size`."""
    h, got = hashlib.sha256(), 0
    while True:
        block = src.read(1 << 20)
        if not block:
            return h.hexdigest(), got
        got += len(block)
        if got > size:
            return "", got
        h.update(block)
        dst.write(block)
        tc.event(progress=(done + got) >> 20, total=max(1, total >> 20))


# ---- make ------------------------------------------------------------------------------------------------------------------

def make_backup(folder, titles):
    folder = os.path.abspath(folder)
    if not os.path.isdir(folder):
        tc.fail("there is no folder %s" % folder, "backup_folder")
    heres = [ask(t) for t in titles]
    ready = [h for h in heres if h["built"] and h["current"]]
    if not ready:
        if any(h["built"] and h["other_code"] for h in heres):
            tc.fail("the game was built from converted code of another folder, which a backup can't tell from the game's own: build it again, "
                    "then back it up", "backup_not_built")
        old = [h["name"] for h in heres if h["built"]]
        tc.fail("%s was built from another version: build it again, then back it up" % " and ".join(old) if old else
                "%s is not built yet" % " and ".join(h["name"] for h in heres), "backup_not_built")
    for h in ready:
        program = os.path.join(h["folder"], h["program"])
        odd = not_known(program, h["folder"])
        if odd:
            tc.fail("%s needs %s beside it, and a backup can't hold that: build the game again, then back it up" % (h["program"], ", ".join(odd)), "backup_not_built")
        h["libraries"] = game_libraries(program, libraries_in(h["folder"]), h["info"].get("streamline"))
    total = sum(os.path.getsize(os.path.join(h["folder"], n)) for h in ready for n in [h["program"]] + h["libraries"])
    need_room(folder, total)
    changed = changed_source()
    system = system_name()
    manifest = {"format": FORMAT, "kind": KIND, "game": GAME["id"], "version": ready[0]["version"], "system": system,
                "system_release": system_release(), "machine": platform.machine().lower(), "made": int(time.time()), "titles": []}
    which = "-" + "-".join(h["title"] for h in ready) if len(titles_here()) > 1 else ""
    base = re.sub(r"[^A-Za-z0-9._-]+", "-", "%s-compiled-game%s-%s-%s-%s" % (
        GAME["assets"], which, ready[0]["version"], system, datetime.datetime.now().strftime("%Y%m%d")))
    path, n = os.path.join(folder, base + ".zip"), 1
    while os.path.exists(path):
        n += 1
        path = os.path.join(folder, "%s-%d.zip" % (base, n))
    part = "%s.%d.part" % (path, os.getpid())
    print("[backup] writing " + path, flush=True)
    try:
        done = 0
        with zipfile.ZipFile(part, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            def add(here, name):
                nonlocal done
                path_in, size = os.path.join(here["folder"], name), os.path.getsize(os.path.join(here["folder"], name))
                entry = zipfile.ZipInfo("%s/%s" % (here["title"], name), time.localtime()[:6])
                entry.compress_type, entry.external_attr, entry.file_size = zipfile.ZIP_DEFLATED, (stat.S_IFREG | 0o755) << 16, size
                with open(path_in, "rb") as src, z.open(entry, "w") as dst:
                    sha, got = copy_counted(src, dst, size, done, total)
                if got != size:
                    tc.fail("the game changed while it was copied: try again", "backup_not_built")
                done += size
                return {"size": size, "sha256": sha}

            for here in ready:
                part_of = {"title": here["title"], "name": here["name"], "program": here["program"], **add(here, here["program"]),
                           "libraries": [{"name": n, **add(here, n)} for n in here["libraries"]], "changed": changed,
                           "info": {k: here["info"][k] for k in INFO if k in here["info"]}}
                manifest["titles"].append(part_of)
                print("[backup] %s: %s" % (here["name"], which_build(part_of, here["version"])), flush=True)
            z.writestr(MANIFEST, json.dumps(manifest, indent=1))
        os.replace(part, path)
    except OSError as e:
        tc.fail("%s can't be written: %s" % (path, e.strerror or e), "no_space" if e.errno == 28 else "backup_folder")
    finally:
        if os.path.exists(part):
            os.remove(part)
    names = [h["name"] for h in ready]
    print("[backup] %s (%d MB): %s" % (path, os.path.getsize(path) >> 20, " and ".join(names)))
    tc.event(result="ok", path=path, names=names, size=os.path.getsize(path))


# ---- restore ---------------------------------------------------------------------------------------------------------------

def damaged(why):
    tc.fail("this is not a whole backup of a compiled game (%s)" % why, "backup_damaged")


def title_files(part):
    """(name, its line in the list) of a title's program and libraries."""
    return [(part["program"], part)] + [(lib["name"], lib) for lib in part["libraries"]]


def read_manifest(z):
    """The manifest of an open backup, with every entry of the file accounted for: nothing else may be in it."""
    names = [i.filename for i in z.infolist()]
    if MANIFEST not in names:
        damaged("it has no %s" % MANIFEST)
    if len(set(names)) != len(names):
        damaged("a name is in it twice")
    if z.getinfo(MANIFEST).file_size > MANIFEST_LIMIT:
        damaged("its list is too long")
    try:
        m = json.loads(z.read(MANIFEST).decode("utf-8"))
        parts = {t["title"]: t for t in m["titles"]}
        wanted = {MANIFEST}
        for t in m["titles"]:
            for word in (t["title"], t["program"]):
                if not re.fullmatch(r"[A-Za-z0-9_]+(\.exe)?", word):
                    damaged("a name in it is not a program's")
            if not isinstance(t["info"], dict) or not isinstance(t["libraries"], list):
                damaged("its list is wrong")
            for lib in t["libraries"]:
                if lib["name"] not in program_libraries.KNOWN or not t["program"].endswith(".exe"):
                    damaged("a name in it is not one of the game's libraries")
            for name, f in title_files(t):
                wanted.add("%s/%s" % (t["title"], name))
                if not (isinstance(f["size"], int) and 0 < f["size"] <= PROGRAM_LIMIT and re.fullmatch(r"[0-9a-f]{64}", f["sha256"])):
                    damaged("its list is wrong")
        strings = [m["game"], m["version"], m["system"], m["machine"]]
        if m.get("kind") != KIND or not parts or not all(isinstance(s, str) for s in strings):
            damaged("its list is wrong")
    except (ValueError, KeyError, TypeError, AttributeError):
        damaged("its list can't be read")
    if set(names) != wanted:
        damaged("it has files that do not belong in it")
    for i in z.infolist():
        kind = stat.S_IFMT(i.external_attr >> 16)
        if kind not in (0, stat.S_IFREG) or i.flag_bits & 1:
            damaged("it has a link or a locked file in it")
    for t in m["titles"]:
        if any(z.getinfo("%s/%s" % (t["title"], name)).file_size != f["size"] for name, f in title_files(t)):
            damaged("a size is wrong")
    if m["format"] != FORMAT:
        tc.fail("this backup is from another version of the launcher (its kind is %s, this one reads %s)" % (m["format"], FORMAT), "backup_version")
    return m


def check_backup(z, titles):
    """The manifest's titles that are wanted, each with the place it goes to; stops with the reason when it does not fit here."""
    m = read_manifest(z)
    if m["game"] != GAME["id"]:
        tc.fail("this backup is of another game (%s)" % ", ".join(str(t.get("name", "")) for t in m["titles"]), "backup_other_game")
    parts = [t for t in m["titles"] if t["title"] in titles or titles == [""]]
    if not parts:
        tc.fail("this backup is of %s" % " and ".join(str(t.get("name", t["title"])) for t in m["titles"]), "backup_other_game")
    here = {t["title"]: ask(t["title"]) for t in parts}
    if (m["system"], m["machine"]) != (system_name(), platform.machine().lower()) or int(m.get("system_release") or 0) > system_release():
        tc.fail("this backup was made on %s %s(%s); this computer has %s (%s)" % (
            m["system"], "%s " % m["system_release"] if m.get("system_release") else "", m["machine"], system_name(), platform.machine().lower()),
            "backup_other_system")
    for t in parts:
        h = here[t["title"]]
        if t["program"] != h["program"]:
            damaged("the program has another name")
        if (t["info"].get("cpu") or "") != h["cpu"]:
            tc.fail("this backup is for %s processors; this computer's is %s" % (t["info"].get("cpu") or "other", h["cpu"] or "another"), "backup_other_system")
        if t["info"].get("inputs_hash") != h["inputs_hash"] or t["info"].get("generated_inputs") != h["generated_inputs"]:
            tc.fail("this backup was made with version %s, and this is version %s" % (m["version"], h["version"]) if m["version"] != h["version"] else
                    "this backup was made from other source files than this copy of version %s has" % h["version"], "backup_version")
    return m, [(t, here[t["title"]]) for t in parts]


def open_backup(path):
    if not os.path.isfile(path):
        tc.fail("there is no file %s" % path, "no_backup")
    try:
        return zipfile.ZipFile(path)
    except (zipfile.BadZipFile, OSError) as e:
        damaged(str(e))


def put_back(z, path, parts):
    """The files of an open, checked backup in their places (their folders are locked)."""
    total = sum(f["size"] for t, _ in parts for _, f in title_files(t))
    done, places, temporary = 0, [], []
    print("[backup] reading " + path, flush=True)
    try:
        for t, here in parts:
            need_room(here["folder"], sum(f["size"] for _, f in title_files(t)))
            new = {}
            for name, f in title_files(t):
                places.append(os.path.join(here["folder"], name))
                new[name] = file_swap.new_name(places[-1])
                temporary.append(new[name])
                with z.open("%s/%s" % (t["title"], name)) as src, open(new[name], "wb") as dst:
                    sha, got = copy_counted(src, dst, f["size"], done, total)
                    dst.flush()
                    os.fsync(dst.fileno())
                if got != f["size"] or sha != f["sha256"]:
                    damaged("a file in it is not the one that was saved")
                os.chmod(new[name], 0o755)
                done += got
            program = new.pop(t["program"])
            if program_libraries.asked_for(program, {n: new[n] for n in new if n in program_libraries.IMPORTED}) != sorted(n for n in new if n in program_libraries.IMPORTED):
                damaged("it has a library the game does not use")
            asked = {n.lower() for p in [program, *new.values()] for n in program_libraries.imports(p)}
            if not {n.lower() for n in program_libraries.IMPORTED} & asked <= {n.lower() for n in new}:
                damaged("a library the game needs is not in it")
            info = dict({k: t["info"][k] for k in INFO if k in t["info"]}, iso="", restored=int(time.time()))
            places.append(os.path.join(here["folder"], "build_info.json"))
            temporary.append(file_swap.new_name(places[-1]))
            with open(temporary[-1], "w", encoding="utf-8") as f:
                json.dump(info, f, indent=1)
        try:
            file_swap.swap(places)
        except OSError as e:
            tc.fail("the game in its folder can't be replaced: %s. Nothing was changed" % (e.strerror or e), "file_locked")
    except (zipfile.BadZipFile, EOFError, NotImplementedError, RuntimeError, zlib.error) as e:
        damaged(str(e) or "it ends too early")
    except (OSError, ValueError) as e:
        tc.fail("the game can't be written: %s" % (getattr(e, "strerror", None) or e), "no_space" if getattr(e, "errno", 0) == 28 else "file_locked")
    finally:
        for f in temporary:
            if os.path.exists(f) and not os.path.exists(os.path.join(os.path.dirname(f), file_swap.JOURNAL)):
                os.remove(f)


def restore_backup(path, titles):
    path = os.path.abspath(path)
    with open_backup(path) as z:
        m, parts = check_backup(z, titles)
        if any(h["running"] for _, h in parts):
            tc.fail("the game is running: quit it first", "game_running")
        if len({h["folder"] for _, h in parts}) < len(parts):  # that variable names one title's folder
            tc.fail("%s is set: restore one game at a time (--game)" % GAME["build_folder"]["variable"], "backup_folder")
        for _, here in parts:
            os.makedirs(here["folder"], exist_ok=True)
        try:
            with file_swap.Lock([here["folder"] for _, here in parts]):
                put_back(z, path, parts)
        except file_swap.Busy:
            tc.fail("another copy of this program is working in the game's folder: wait for it, then try again", "file_locked")
    names = [t.get("name", t["title"]) for t, _ in parts]
    for t, _ in parts:
        print("[backup] restored: %s (%s)" % (t.get("name", t["title"]), which_build(t, m["version"])))
    tc.event(result="ok", names=names, version=m["version"])


def main():
    ap = argparse.ArgumentParser(description="back up the compiled game and put it back")
    ap.add_argument("--game", default="", help="the titles, with a comma between (an app with several)")
    ap.add_argument("--progress", choices=("text", "json"))
    sub = ap.add_subparsers(dest="command", required=True)
    sub.add_parser("make").add_argument("folder")
    sub.add_parser("restore").add_argument("file")
    sub.add_parser("check").add_argument("file")
    sub.add_parser("describe")
    a = ap.parse_args()
    if a.progress == "json":
        tc.set_json_progress()
    if a.command == "describe":
        print(json.dumps(describe_title()))
        return
    titles = [t for t in a.game.split(",") if t] if len(titles_here()) > 1 else []
    for t in titles:
        if t not in titles_here():
            tc.fail("unknown title %r (%s)" % (t, ", ".join(titles_here())))
    titles = titles or titles_here()
    if a.command == "make":
        make_backup(a.folder, titles)
    elif a.command == "restore":
        restore_backup(a.file, titles)
    else:
        with open_backup(os.path.abspath(a.file)) as z:
            m, parts = check_backup(z, titles)
        tc.event(result="ok", names=[t.get("name", t["title"]) for t, _ in parts], version=m["version"])
        for t, _ in parts:
            print("[backup] fits: %s (%s)" % (t.get("name", t["title"]), which_build(t, m["version"])))


if __name__ == "__main__":
    GAME = games.use_tools()  # `import toolchain` gives the game's own
    import toolchain as tc  # noqa: E402
    main()
