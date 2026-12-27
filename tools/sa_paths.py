#!/usr/bin/env python3
"""Where everything of yours lives: the data home (one folder per user, outside the source folder).

    python3 tools/sa_paths.py                       where things are now, and why
    python3 tools/sa_paths.py --json                the same as JSON (the launcher reads it)
    python3 tools/sa_paths.py set PATH              keep the data home in PATH from now on (another drive...)
    python3 tools/sa_paths.py reset                 back to the default place
    python3 tools/sa_paths.py migrate [--dry-run]   "Move my data to the data home": COPIES the build folder's settings,
                                                    logs, captures, screenshots, the game, the recompiled code and the
                                                    game's data folder (saves, mods, backups) into the data home. Never
                                                    deletes or overwrites anything; refuses when the drive is too full
    python3 tools/sa_paths.py copy-disc ISO [--dry-run]   copy your disc image into the data home (4.5 GB; only when you
                                                    ask: the default is to remember where it is)
    python3 tools/sa_paths.py repo-check [--json]   game files inside this source folder (they are kept out of git, but
                                                    belong in the data home)
    python3 tools/sa_paths.py sync-source DIR       copy a source tree (the one inside the launcher's app) to
                                                    <home>/source, where the tools run and the game is compiled from
    python3 tools/sa_paths.py build-home            the data home under a name compilers can take (Linux, the AppImage):
                                                    itself, or a link to it when its path has a space in it

The data home (default):
    macOS    ~/Library/Application Support/GTASARecompiled
    Windows  %LOCALAPPDATA%\\GTASARecompiled
    Linux    $XDG_DATA_HOME/gta-sa-recompiled (~/.local/share/gta-sa-recompiled)

It holds what used to be in the source folder's build/: the built game (sa / sa.exe at its top, with sa.ini, the
launcher's launcher.ini, logs/, crashes/, captures/, screenshots/), the CMake trees (release/), the disc's executable
and overlays (elf/...), and besides: generated-sa/ (the recompiled code), data/ (the game's data folder: mc0/ mc1/ the
memory cards, mods/, backups/, recordings/, cache/), android/ (the phone pack and app), disc/ (a copy of your disc, only
if you asked for one) and source/ (when the launcher brought its own source). sa-home.json marks the folder.

Which folder is used, first match wins:
    1. SA_HOME                                  (the environment; for one run, or tests)
    2. the "data home" setting                  (location.txt in the default place: `set` / the launcher's Settings)
    3. the default place, once it is set up     (it has sa-home.json)
    4. the source folder's build/               (the layout from before the data home: a build/ with a game, sa.ini or
                                                 CMake tree in it, or .sa-build-dir; and any git checkout used by hand,
                                                 so the README's manual build is unchanged). Nothing moves until you say so
    5. the default place                        (a new setup: the launcher, or a source tree without .git)
The launcher resolves the same way and passes SA_HOME to every tool it runs when it uses the data home.
SA_BUILD_DIR still overrides the build folder alone (developers). SA_DATA_DIR still overrides the game's data folder.
The game finds the same folder by itself: src/util/sa_home.h is this resolver in C++ (a sa-home.json next to the game,
or SA_HOME).
"""
import argparse
import glob
import json
import os
import platform
import re
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import progress  # noqa: E402  the @sa progress lines

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARKER = "sa-home.json"
LOCATION = "location.txt"
APP_DIR = {"Windows": "GTASARecompiled", "Darwin": "GTASARecompiled"}
LINUX_APP_DIR = "gta-sa-recompiled"
# what the game's data folder was called before the data home (src/main.cpp defaultDataDirectory: GTASARecomp/SA)
LEGACY_DATA_APP = "GTASARecomp"
GB = 1 << 30
DISC_SIZE = 4500 * (1 << 20)  # a San Andreas DVD image: 4.2 GiB
# things a build folder holds that are the player's (copied by migrate) - the rest is rebuilt
SETTINGS_FILES = ("sa.ini", "launcher.ini", "trainer.ini", "launcher_state.json", "build_info.json")
USER_DIRS = ("logs", "crashes", "captures", "screenshots", "recordings", "reports")
GAME_FILES = ("sa", "sa.exe")  # the built game: location-independent, copied so Play works before a rebuild


def main_checkout(root=ROOT):
    """The main checkout of a worktree (where the gitignored internal/ and generated-sa/ live, and the builds a linked
    worktree shares), or root (not a worktree, no git)."""
    import subprocess
    try:
        common = subprocess.run(["git", "-C", root, "rev-parse", "--path-format=absolute", "--git-common-dir"],
                                capture_output=True, text=True, errors="replace", timeout=10).stdout.strip()
        if common:
            return os.path.dirname(common)
    except Exception:
        pass
    return root


def sdl3_source(given=None, default_too=True):
    """An SDL3 source tree (has include/SDL3/SDL.h) for the launcher checks' compiles: `given`, deps/sdl3 (always when
    default_too, else only without `given`), then a CMake download in build/*/_deps/sdl3-src here or in the main
    checkout. None when there is none."""
    return _library_source("sdl3", os.path.join("include", "SDL3", "SDL.h"), given, default_too)


def rcheevos_source(given=None):
    """An rcheevos source tree (has include/rc_client.h), looked for in the same places."""
    return _library_source("rcheevos", os.path.join("include", "rc_client.h"), given)


def _library_source(name, header, given=None, default_too=True):
    candidates = [given] if given else []
    if default_too or not given:
        candidates += [os.path.join(ROOT, "deps", name)]
    candidates += sorted(glob.glob(os.path.join(ROOT, "build", "*", "_deps", name + "-src")))
    main = main_checkout()
    if main != ROOT:
        candidates += sorted(glob.glob(os.path.join(main, "build", "*", "_deps", name + "-src")))
    for c in candidates:
        if c and os.path.isfile(os.path.join(c, header)):
            return c
    return None


def _system():
    return platform.system()


def default_home(env=None):
    """The platform's place for the data home. SA_HOME_DEFAULT replaces it (tests: never the player's real one)."""
    env = os.environ if env is None else env
    if env.get("SA_HOME_DEFAULT"):
        return os.path.abspath(env["SA_HOME_DEFAULT"])
    system = _system()
    if system == "Windows":
        base = env.get("LOCALAPPDATA") or os.path.join(os.path.expanduser("~"), "AppData", "Local")
        return os.path.join(base, APP_DIR["Windows"])
    if system == "Darwin":
        return os.path.join(os.path.expanduser("~"), "Library", "Application Support", APP_DIR["Darwin"])
    xdg = env.get("XDG_DATA_HOME", "")
    base = xdg if xdg.startswith("/") else os.path.join(os.path.expanduser("~"), ".local", "share")
    return os.path.join(base, LINUX_APP_DIR)


def legacy_data_dir(env=None):
    """The game's data folder before the data home (src/main.cpp): GTASARecomp/SA in the platform's place."""
    env = os.environ if env is None else env
    system = _system()
    if system == "Windows":
        base = os.path.join(env.get("LOCALAPPDATA", os.path.expanduser("~")), LEGACY_DATA_APP)
    elif system == "Darwin":
        base = os.path.join(os.path.expanduser("~"), "Library", "Application Support", LEGACY_DATA_APP)
    else:
        xdg = env.get("XDG_DATA_HOME", "")
        base = os.path.join(xdg if xdg.startswith("/") else os.path.expanduser("~/.local/share"), LEGACY_DATA_APP)
    return os.path.join(base, "SA")


def _read(path):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read().strip()
    except OSError:
        return ""


def legacy_build(root=ROOT):
    """The build folder of the layout before the data home: .sa-build-dir's folder, or build/ in the source folder."""
    chosen = _read(os.path.join(root, ".sa-build-dir"))
    return os.path.abspath(chosen) if chosen else os.path.join(root, "build")


def legacy_present(root=ROOT):
    """Is the source folder set up the old way (a game, settings or a CMake tree in its build folder)?"""
    if os.path.isfile(os.path.join(root, ".sa-build-dir")):
        return True
    build = os.path.join(root, "build")
    return any(os.path.exists(os.path.join(build, m)) for m in
               ("sa.ini", "build_info.json", "sa", "sa.exe", os.path.join("release", "CMakeCache.txt")))


def is_home(path):
    return bool(path) and os.path.isfile(os.path.join(path, MARKER))


# what a path may hold for the AppImage's build: its compiler flags name folders of the data home (--sysroot=...), and
# CMake, make and FFmpeg's configure split those at a space or stop at a quote. Letters of any language are fine
_PLAIN_PATH = re.compile(r"[\w./+@%,=~-]+")


def build_home(home, env=None):
    """[sa] The data home `home` under a name the AppImage's build can use: `home` itself, or a link to it, always the same
    one for the same folder. RecompLauncher's default folder is "~/Games/Recomp Library", so this is the usual case there."""
    import hashlib
    env = os.environ if env is None else env
    home = os.path.abspath(home)
    if _PLAIN_PATH.fullmatch(home):
        return home
    xdg = env.get("XDG_DATA_HOME", "")
    places = [p for p in (xdg if xdg.startswith("/") else "", os.path.expanduser("~/.local/share")) if p]
    places = [os.path.join(p, LINUX_APP_DIR + "-links") for p in places]
    places.append("/var/tmp/%s-links-%d" % (LINUX_APP_DIR, os.getuid()))  # a user folder with a space in its own name
    for place in places:
        if not _PLAIN_PATH.fullmatch(place):
            continue
        try:
            os.makedirs(place, mode=0o700, exist_ok=True)
            if os.path.islink(place) or os.stat(place).st_uid != os.getuid():  # /var/tmp is everybody's
                continue
            for old in os.listdir(place):  # links to folders that are gone (the game was moved or removed)
                if os.path.islink(os.path.join(place, old)) and not os.path.exists(os.path.join(place, old)):
                    os.remove(os.path.join(place, old))
            link = os.path.join(place, hashlib.sha1(home.encode("utf-8", "surrogateescape")).hexdigest()[:10])
            os.makedirs(home, exist_ok=True)
            if not (os.path.islink(link) and os.readlink(link) == home):
                if os.path.lexists(link):
                    os.remove(link)
                os.symlink(home, link)
            return link
        except OSError:
            continue
    return home


def resolve(env=None, root=ROOT):
    """{"mode", "home", "build", "data", "generated", "android", "disc", "source", "why"}: see the module's text.
    mode: env, setting, home (the default place, set up), legacy (the source folder's build/), new (default, not yet
    set up). home is the data home (in legacy mode: where it would be)."""
    env = os.environ if env is None else env
    default = default_home(env)
    pointer = _read(os.path.join(default, LOCATION))
    if env.get("SA_HOME"):
        mode, home, why = "env", os.path.abspath(os.path.expanduser(env["SA_HOME"])), "SA_HOME"
    elif pointer:
        mode, home, why = "setting", os.path.abspath(os.path.expanduser(pointer)), "the data home setting (%s)" % os.path.join(default, LOCATION)
    elif is_home(default):
        mode, home, why = "home", default, "the default place"
    elif legacy_present(root):
        mode, home, why = "legacy", default, "the source folder's build/ (set up before the data home)"
    elif os.path.exists(os.path.join(root, ".git")):
        # a git checkout run by hand (developers, README's manual build): build/ as always. The launcher passes SA_HOME.
        mode, home, why = "legacy", default, "a git checkout (build/; the launcher uses the data home)"
    else:
        mode, home, why = "new", default, "the default place (new)"
    if env.get("SA_BUNDLED_TOOLS") and mode != "legacy":
        home = build_home(home, env)
    out = {"mode": mode, "home": home, "default": default, "why": why, "root": root, "marker": is_home(home)}
    if mode == "legacy":
        out["build"] = legacy_build(root)
        out["data"] = env.get("SA_DATA_DIR") or legacy_data_dir(env)
        out["generated"] = _legacy_generated(root)
        out["android"] = os.path.join(root, "build", "android")
    else:
        out["build"] = home
        out["data"] = env.get("SA_DATA_DIR") or os.path.join(home, "data")
        out["generated"] = os.path.join(home, "generated-sa")
        out["android"] = os.path.join(home, "android")
    if env.get("SA_BUILD_DIR"):
        out["build"] = os.path.abspath(env["SA_BUILD_DIR"])
    out["disc"] = os.path.join(home, "disc")
    out["source"] = os.path.join(home, "source")
    out["ini"] = os.path.join(out["build"], "sa.ini")
    return out


def _legacy_generated(root):
    sa_gen, gen = os.path.join(root, "generated-sa"), os.path.join(root, "generated")
    if os.path.isdir(os.path.join(sa_gen, "ee")) and not os.path.isdir(os.path.join(gen, "ee")):
        return sa_gen
    return gen


PATHS = resolve()


def home_mode(paths=None):
    return (paths or PATHS)["mode"] != "legacy"


# ---- setting up, moving, the disc -------------------------------------------------------------------------------
def init_home(home, extra=None):
    """Make the data home (folder and marker). Changes nothing that is there."""
    os.makedirs(home, exist_ok=True)
    marker = os.path.join(home, MARKER)
    if not os.path.isfile(marker):
        info = {"format": 1, "created": int(time.time()), "note": "GTA San Andreas Recompiled: your data home. "
                "Saves are in data/mc0 and data/mc1; mods in data/mods."}
        info.update(extra or {})
        with open(marker, "w", encoding="utf-8") as f:
            json.dump(info, f, indent=1)
    return marker


def inside_git_tree(path):
    """The git work tree `path` is in (None when it is in none): a disc or saves there could end up committed."""
    path = os.path.abspath(path)
    while True:
        if os.path.exists(os.path.join(path, ".git")):
            return path
        parent = os.path.dirname(path)
        if parent == path:
            return None
        path = parent


def set_location(path, env=None):
    default = default_home(env)
    path = os.path.abspath(os.path.expanduser(path))
    os.makedirs(default, exist_ok=True)
    if os.path.normcase(path) == os.path.normcase(default):
        reset_location(env)
        return default
    with open(os.path.join(default, LOCATION), "w", encoding="utf-8") as f:
        f.write(path + "\n")
    return path


def reset_location(env=None):
    pointer = os.path.join(default_home(env), LOCATION)
    if os.path.isfile(pointer):
        os.remove(pointer)


def writable_retry(func, path, _):
    """rmtree's error handler: read-only files (git packs of fetched dependencies) are made writable and retried."""
    import stat
    os.chmod(path, stat.S_IWRITE)
    func(path)


def rmtree_readonly(path):
    """shutil.rmtree that also removes read-only files (git's pack files; Windows refuses those) through writable_retry.
    android_deps.py and deps.py clear fetched trees with it."""
    shutil.rmtree(path, onerror=writable_retry)


def path_size(path):
    """Bytes in a file, or in every file under a folder (unreadable ones skipped)."""
    if os.path.isfile(path):
        return os.path.getsize(path)
    total = 0
    for d, _, names in os.walk(path):
        for n in names:
            try:
                total += os.path.getsize(os.path.join(d, n))
            except OSError:
                pass
    return total


def free_bytes(path):
    probe = os.path.abspath(path)
    while not os.path.exists(probe) and os.path.dirname(probe) != probe:
        probe = os.path.dirname(probe)
    return shutil.disk_usage(probe).free


def migration_plan(paths=None, env=None, root=ROOT, to=None):
    """[(source, destination, bytes)] that `migrate` would copy, the target, and why it can't (or "")."""
    paths = paths or resolve(env, root)
    target = os.path.abspath(to) if to else (paths["home"] if paths["mode"] in ("legacy", "new") else paths["home"])
    old_build = legacy_build(root)
    old_data = (env or os.environ).get("SA_DATA_DIR") or legacy_data_dir(env)
    items = []

    def add(src, dst):
        if os.path.exists(src) and os.path.normcase(os.path.abspath(src)) != os.path.normcase(os.path.abspath(dst)):
            items.append((src, dst, path_size(src)))

    for name in SETTINGS_FILES + GAME_FILES:
        add(os.path.join(old_build, name), os.path.join(target, name))
    for name in USER_DIRS:
        add(os.path.join(old_build, name), os.path.join(target, name))
    add(_legacy_generated(root), os.path.join(target, "generated-sa"))
    add(old_data, os.path.join(target, "data"))
    for name in ("GTASARecompiled-pack.sapack", "GTASARecompiled-debug.apk"):
        add(os.path.join(root, "build", "android", "out", name), os.path.join(target, "android", "out", name))
    need = sum(b for _, _, b in items)
    problem = ""
    if inside_git_tree(target):
        problem = "%s is inside a git work tree (%s): choose a folder outside it" % (target, inside_git_tree(target))
    elif free_bytes(target) < need + GB // 2:
        problem = "%.1f GB free on that drive; the copy needs %.1f GB (+0.5 GB room)" % (free_bytes(target) / GB, need / GB)
    return {"target": target, "items": items, "bytes": need, "free": free_bytes(target), "problem": problem}


def _copy_tree_no_overwrite(src, dst, skipped):
    if os.path.isfile(src):
        if os.path.exists(dst):
            skipped.append(dst)
            return
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(src, dst)
        return
    for d, dirs, names in os.walk(src):
        rel = os.path.relpath(d, src)
        out = os.path.normpath(os.path.join(dst, rel))
        os.makedirs(out, exist_ok=True)
        for n in names:
            s, t = os.path.join(d, n), os.path.join(out, n)
            if os.path.lexists(t):
                skipped.append(t)
                continue
            if os.path.islink(s):
                continue
            shutil.copy2(s, t)


def migrate(dry_run=False, to=None, env=None, root=ROOT, log=print):
    plan = migration_plan(env=env, root=root, to=to)
    target = plan["target"]
    log("[home] copy into %s: %d item(s), %.2f GB; %.1f GB free there" % (
        target, len(plan["items"]), plan["bytes"] / GB, plan["free"] / GB))
    for src, dst, size in plan["items"]:
        log("[home]   %s -> %s (%.1f MB)" % (src, dst, size / (1 << 20)))
    if plan["problem"]:
        return dict(plan, ok=False, copied=[], skipped=[])
    if dry_run:
        log("[home] dry run: nothing copied")
        return dict(plan, ok=True, copied=[], skipped=[], dry_run=True)
    skipped, copied = [], []
    for src, dst, _ in plan["items"]:
        _copy_tree_no_overwrite(src, dst, skipped)
        copied.append(dst)
    init_home(target, {"copied_from": {"build": legacy_build(root), "data": legacy_data_dir(env)}, "copied": int(time.time())})
    default = default_home(env)
    if os.path.normcase(target) != os.path.normcase(default):
        set_location(target, env)
    for path in skipped[:20]:
        log("[home]   kept the one already there: " + path)
    log("[home] done: the data home is %s. Nothing was deleted: the old folders are as they were." % target)
    return dict(plan, ok=True, copied=copied, skipped=skipped)


def copy_disc(iso, dry_run=False, env=None, root=ROOT, log=print):
    """Copy the disc image into <home>/disc (only when asked). Returns the copy's path."""
    paths = resolve(env, root)
    dest_dir = paths["disc"]
    dest = os.path.join(dest_dir, os.path.basename(iso))
    size = os.path.getsize(iso)
    free = free_bytes(dest_dir)
    log("[home] copy %s (%.1f GB) to %s; %.1f GB free there" % (iso, size / GB, dest, free / GB))
    if inside_git_tree(dest_dir):
        return {"ok": False, "problem": "the data home is inside a git work tree: a disc there could be committed", "path": dest}
    if os.path.isfile(dest) and os.path.getsize(dest) == size:
        return {"ok": True, "path": dest, "copied": False, "note": "already there"}
    if free < size + GB // 2:
        return {"ok": False, "problem": "%.1f GB free; the disc needs %.1f GB" % (free / GB, size / GB), "path": dest}
    if dry_run:
        return {"ok": True, "path": dest, "copied": False, "dry_run": True}
    os.makedirs(dest_dir, exist_ok=True)
    part = dest + ".part"
    shutil.copyfile(iso, part)
    os.replace(part, dest)
    return {"ok": True, "path": dest, "copied": True}


# what may not sit in a source folder (it is gitignored, but it is the player's: the data home is the place)
def repo_game_files(root=ROOT, limit=20):
    found = []
    skip = {".git", "node_modules"}
    for d, dirs, names in os.walk(root):
        rel = os.path.relpath(d, root)
        top = rel.split(os.sep)[0]
        dirs[:] = [x for x in dirs if x not in skip and not (rel == "." and x.startswith("wt_"))
                   and not (rel == "build" and x.startswith("wt_"))]
        if rel == ".":
            for x in list(dirs):
                if x.startswith("generated") and os.path.isdir(os.path.join(d, x, "ee")):
                    found.append(os.path.join(d, x))
            dirs[:] = [x for x in dirs if not x.startswith("generated")]
        # build trees: only their top (elf/, iso/) - not every CMake file
        if top == "build" and rel.count(os.sep) >= 2:
            dirs[:] = []
        for n in names:
            low = n.lower()
            if low.endswith((".iso", ".chd", ".cso")) or n.upper().startswith(("SLUS_", "SLES_", "SCUS_")):
                found.append(os.path.join(d, n))
        if len(found) >= limit:
            break
    return found[:limit]


def sync_source(src, dest=None, log=print):
    """Copy the source tree the launcher carries into <home>/source when it differs (VERSION and file list)."""
    dest = dest or PATHS["source"]
    if os.environ.get("SA_SYNC_INCREMENTAL") == "1":  # the AppImage (tools/package_appimage.py): see _sync_incremental
        return _sync_incremental(src, dest, log)
    stamp_src = _source_stamp(src)
    if _read(os.path.join(dest, ".sa-source-stamp")) == stamp_src:
        log("[home] source in %s is current" % dest)
        return dest
    try:  # the old source's times, before they are gone: the next build then compiles only what is different
        import source_times
        source_times.remember(dest, PATHS["build"])
    except Exception as e:  # the copy below must happen whatever is wrong with an old build
        log("[home] the old source's times are not known (%s): everything is compiled once" % e)
    for d, dirs, names in os.walk(src):
        dirs[:] = [x for x in dirs if x not in ("__pycache__", ".git")]
        rel = os.path.relpath(d, src)
        os.makedirs(os.path.join(dest, rel), exist_ok=True)
        for n in names:
            shutil.copy2(os.path.join(d, n), os.path.join(dest, rel, n))
    with open(os.path.join(dest, ".sa-source-stamp"), "w", encoding="utf-8") as f:
        f.write(stamp_src)
    log("[home] source copied to %s" % dest)
    return dest


def _same_file(a, b):
    """Same size and same bytes (the AppImage's files all carry one date, so a date says nothing there)."""
    if os.path.getsize(a) != os.path.getsize(b):
        return False
    with open(a, "rb") as x, open(b, "rb") as y:
        while True:
            bx, by = x.read(1 << 20), y.read(1 << 20)
            if bx != by:
                return False
            if not bx:
                return True


def _sync_incremental(src, dest, log):
    """[sa] The AppImage's source into <home>/source: only files whose bytes differ are written, and written with today's
    date - Ninja rebuilds exactly what an update changed (a file keeping the AppImage's fixed date would look older than the
    objects built from its old version) - and files an earlier sync wrote and the new version no longer has are removed.
    Everything else in `dest` (a __pycache__, a launcher built there) is left alone. SA_SYNC_INCREMENTAL=1 turns it on; macOS and Windows do not use it.
    The launcher's Update button replaces the source in `dest`, so the same image writes it only once (its stamp), and an image
    of an older version never goes over a newer source."""
    stamp = os.path.join(dest, ".sa-source-stamp")
    wanted_stamp = _read(os.path.join(src, "VERSION")) + "\n" + _read(os.path.join(src, ".sa-appimage-id"))
    os.makedirs(dest, exist_ok=True)
    have_version = _read(os.path.join(dest, "VERSION")).strip()
    image_version = _read(os.path.join(src, "VERSION")).strip()
    if have_version and _read(stamp) == wanted_stamp:
        if have_version != image_version:
            _list_updated(src, dest)
        log("[home] source in %s is current" % dest)
        return dest
    if _version_numbers(have_version) > _version_numbers(image_version):
        log("[home] source in %s is version %s, newer than this AppImage (%s): kept" % (dest, have_version, image_version))
        return dest
    have, changed = set(), 0
    for d, dirs, names in os.walk(src):
        dirs[:] = [x for x in dirs if x not in ("__pycache__", ".git")]
        rel = os.path.relpath(d, src)
        os.makedirs(os.path.join(dest, rel), exist_ok=True)
        for n in names:
            a, b = os.path.join(d, n), os.path.normpath(os.path.join(dest, rel, n))
            have.add(os.path.normpath(os.path.join(rel, n)))
            if os.path.isfile(b) and not os.path.islink(b) and _same_file(a, b):
                continue
            if os.path.lexists(b):
                os.remove(b)
            shutil.copyfile(a, b)
            shutil.copymode(a, b)
            changed += 1
    # what an earlier sync wrote and this version no longer has (a launcher built in `dest` is not in the list: it stays)
    listing, removed = os.path.join(dest, ".sa-source-files"), 0
    for old in _read(listing).split("\n"):
        if old and os.path.normpath(old) not in have and os.path.isfile(os.path.join(dest, old)):
            os.remove(os.path.join(dest, old))
            removed += 1
    with open(listing, "w", encoding="utf-8") as f:
        f.write("\n".join(sorted(have)))
    with open(stamp, "w", encoding="utf-8") as f:
        f.write(wanted_stamp)
    log("[home] source in %s: %d files written, %d removed" % (dest, changed, removed) if changed or removed
        else "[home] source in %s is current" % dest)
    return dest


def _version_numbers(text):
    """"0.1.12" as (0, 1, 12, 1); a preview of it ("0.1.12-preview1") just below that; () when it is not a version."""
    number, _, preview = text.strip().partition("-")
    try:
        return tuple(int(x) for x in number.split(".")) + (0 if preview else 1,)
    except ValueError:
        return ()


def _list_updated(src, dest):
    """Files an update added to the source folders join the list of what a later image may remove."""
    listing = os.path.join(dest, ".sa-source-files")
    have = set(x for x in _read(listing).split("\n") if x)
    for top in os.listdir(src):
        if top == "deps" or not os.path.isdir(os.path.join(src, top)):
            continue
        for d, dirs, names in os.walk(os.path.join(dest, top)):
            dirs[:] = [x for x in dirs if x != "__pycache__"]
            have.update(os.path.normpath(os.path.relpath(os.path.join(d, n), dest)) for n in names)
    with open(listing, "w", encoding="utf-8") as f:
        f.write("\n".join(sorted(have)))


def _source_stamp(src):
    import hashlib
    h = hashlib.sha1(_read(os.path.join(src, "VERSION")).encode())
    for d, dirs, names in sorted(os.walk(src)):
        dirs[:] = sorted(x for x in dirs if x not in ("__pycache__", ".git"))
        for n in sorted(names):
            p = os.path.join(d, n)
            h.update(("%s %d %d\n" % (os.path.relpath(p, src), os.path.getsize(p), int(os.path.getmtime(p)))).encode())
    return h.hexdigest()


_event = progress.event


def main(argv=None):
    progress.utf8_output()
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--json", action="store_true")
    sub = ap.add_subparsers(dest="cmd")
    s = sub.add_parser("set")
    s.add_argument("path")
    sub.add_parser("reset")
    m = sub.add_parser("migrate")
    m.add_argument("--dry-run", action="store_true")
    m.add_argument("--to", help="another folder than the data home the resolver names")
    c = sub.add_parser("copy-disc")
    c.add_argument("iso")
    c.add_argument("--dry-run", action="store_true")
    r = sub.add_parser("repo-check")
    r.add_argument("--json", action="store_true")
    sub.add_parser("build-home")
    y = sub.add_parser("sync-source")
    y.add_argument("src")
    a = ap.parse_args(argv)
    if a.cmd == "set":
        if inside_git_tree(a.path):
            sys.exit("sa_paths: %s is inside a git work tree; choose a folder outside it" % a.path)
        path = set_location(a.path)
        init_home(path)
        print("[home] the data home is %s from now on (nothing was moved: `migrate` copies your data)" % path)
        _event(result="ok", home=path)
    elif a.cmd == "reset":
        reset_location()
        print("[home] the data home is the default place again: " + default_home())
        _event(result="ok", home=default_home())
    elif a.cmd == "migrate":
        result = migrate(a.dry_run, a.to)
        _event(result="ok" if result["ok"] else "refused", target=result["target"], bytes=result["bytes"],
               free=result["free"], problem=result["problem"], copied=len(result["copied"]), skipped=len(result["skipped"]))
        if not result["ok"]:
            if os.environ.get("SA_PROGRESS") == "json":
                print("@sa " + json.dumps({"error": "home_refused", "message": result["problem"]}), flush=True)
            print("sa_paths: can't copy: " + result["problem"], file=sys.stderr)
            sys.exit(1)
    elif a.cmd == "copy-disc":
        result = copy_disc(a.iso, a.dry_run)
        _event(result="ok" if result["ok"] else "refused", **{k: v for k, v in result.items() if k != "ok"})
        print(json.dumps(result))
        sys.exit(0 if result["ok"] else 1)
    elif a.cmd == "repo-check":
        found = repo_game_files()
        if a.json:
            print(json.dumps({"root": ROOT, "files": found}))
        else:
            for f in found:
                print("game file inside the source folder: " + f)
            print("%d found (kept out of git by .gitignore; the data home is their place)" % len(found))
    elif a.cmd == "build-home":
        print(build_home(PATHS["home"]))
    elif a.cmd == "sync-source":
        sync_source(a.src)
    else:
        paths = dict(PATHS, legacy_present=legacy_present(), repo_game_files=len(repo_game_files(limit=5)))
        if a.json:
            print(json.dumps(paths))
        else:
            for k in ("mode", "why", "home", "build", "ini", "data", "generated", "android", "disc"):
                print("%-10s %s" % (k, paths[k]))


if __name__ == "__main__":
    main()
