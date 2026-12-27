#!/usr/bin/env python3
"""The games of this source, each described in tools/games/<game>.json: names, version file, public repository, launcher, release
files, and the lists the checks need. The start scripts, the package tools and the checks read it, so there is one of each for every game.

    python3 tools/games.py                          the games here and what each one's release files are called
    python3 tools/games.py --shell | --batch        the values start.sh and start-windows.bat need, as lines they can run
        --game NAME                                 which game; without it the only one here, else San Andreas
                                                    (the variable RECOMP_GAME is the same for every tool)

A public repository has one description, its own game's. Every package tool makes one game's files: nothing here, and no tool that reads
this, releases two games, pushes, tags or uploads.

The fields of a description:
    id, name, product            "sa", "San Andreas", the full name in texts and menus
    repository, version_file     owner/name on GitHub; the file with the version (a public repository also has it as VERSION)
    assets                       how every release file's name starts
    tools                        the game's own tools: a script that is not there is the shared one in tools/
    report_title                 the first words of setup-report.txt (tools/setup_report.py)
    longest_folder               Windows: a source folder with a longer path gets a warning (260 characters is the limit of a build)
    disc_module, disc_title      the script that knows its disc, and that disc's name (tools/rip_disc.py)
    build_folder                 the names in its build folder (tools/build_dir.py, tools/clean.py)
    data_folder                  a game without a data home: its folder in the system's place for a program's data, and the variable
                                 that names another one (data_dir below)
    settings, plays_in_data      the game's settings file when it is not build_folder's; its settings, captures and pictures are in the
                                 data folder, not next to the program (tools/report.py)
    mods                         false: the game has no mods (tools/report.py)
    report_short, report_name    what a report calls it (default: product)
    card                         how its folders on the memory card start (tools/backup.py)
    launcher, launcher_command   the launcher's program; the script and arguments that build it
    discs                        the discs it needs, for texts
    icon, comment, folder        the AppImage: its picture, its one-line text, the name of its folders and of its data folder
    data_home                    true: the player's data home is one folder (tools/sa_paths.py) and the source is a copy in it. false:
                                 the launcher and the game work in the source folder itself
    packages                     "bundle": {system: name} (tools/package_bundle.py), "tar": the plain source for RecompLauncher on Linux,
                                 "source": the plain source zip that updates itself, "same_as": the other names of
                                 those same bytes, "out": where it is written, "appimage": the AppImage's name ({arch}: x64, arm64)
    never                        ends of file names that must not be used: an installed older version would take such a file
    release_json                 its packages carry RELEASE.json, which its own updater reads
    needed                       files a package must have
    recomplauncher               where RecompLauncher's own file, recomplauncher.json, works: "packages", "appimage"; "ticks": its setup step
                                 takes the Vulkan and NVIDIA DLSS ticks (tools/recomplauncher.py, sa.ini); "titles": several games
                                 under one data folder, each in a folder of it
    phone                        the Android app (android/app, tools/android.py, tools/app_ids.py; {} for none). apk: its release file. id: the
                                 application id. label: the name on the phone. name: the short name. files: how the debug APK's and the
                                 pack's file names start, and the iPhone app's program. pack: the ending of a game pack. settings: the
                                 game's settings file in the app's folder. env: what its own environment switches start with. icon_art:
                                 the script that draws its icon (without: San Andreas'). key: the release key's folder, alias, owner and
                                 the environment names of a key the caller brings. features: what the app has besides the disc, the
                                 pack, the saves and Play: mods, achievements, phone_build (the pack can be made on the phone),
                                 moved_tables (the converter moves the game's tables: tools/table_layout.py), phone_feel (aiming by turning
                                 the phone, the phone's vibration: src/android/feel.h). Optional: ios_id: the iPhone app's id when it is
                                 another one. titles: one app for several games on discs of their own, each with its own pack: "ids" and
                                 the CMake "setting" that names one. version_code: "times" the version and the file of the "build_number"
                                 added to it (without: major * 10000 + minor * 100 + patch). pack_build, with
                                 phone_build: what the phone needs of this game (tools/device_pack.py): "scripts" (its own and those of
                                 tools/ it loads by name), more "files", the pack's "entry" file, "includes" (folders with headers of
                                 its own) and, with titles, the "title_variable" its tools read. java, assets: the folders of its own Java
                                 (GamePart) and of its files for the app. cmake: settings of its native build
    catalogue                    Mods > Catalogue (tools/mod_packs.py, docs/MOD_CATALOGUE.md): "packs" and "mods", its folders of recipes;
                                 "header", the launcher's copy of them; "site", the list "Refresh catalogue" fetches (a file of the public
                                 repository; null: the list is built in only); "index", the page that names every entry. Without it the game has no catalogue
    privacy                      its privacy page (a public repository has it as docs/PRIVACY.md)
    checks                       its own lists. platform_dirs, platform_allow: tools/check_platform_rules.py. privacy_sources, gradle: the
                                 files whose hosts the privacy page names, privacy_links: links in them that nothing fetches
                                 (tools/privacy_hosts_check.py). clones_alone: tools/check_duplicates.py
"""
import argparse
import importlib.util
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FOLDER = os.path.join("tools", "games")


class Game(dict):
    """One description; game.version() and game.asset("macOS.zip") on top of its fields."""

    def version(self, root=ROOT):
        """Its version, "" when the file is not there."""
        try:
            with open(os.path.join(root, *self["version_file"].split("/")), encoding="utf-8") as f:
                return f.readline().strip()
        except OSError:
            return ""

    def asset(self, end, version=None):
        """The name of a release file; stops at one that an installed older version would take for its own."""
        name = "%s-%s-%s" % (self["assets"], version or self.version(), end)
        if end != self["packages"].get("source", {}).get("name") and name.endswith(tuple(self["never"])):
            sys.exit("package: %s would be taken by installed older versions (\"never\" in tools/games/%s.json)" % (name, self["id"]))
        return name

    def tool(self, name, root=ROOT):
        """The game's own script of that name, else the shared one (from the source's root, with /)."""
        own = self["tools"] + "/" + name
        return own if os.path.isfile(os.path.join(root, *own.split("/"))) else "tools/" + name


def ids(root=ROOT):
    """The games described in this source, San Andreas first."""
    try:
        found = [f[:-5] for f in os.listdir(os.path.join(root, FOLDER)) if f.endswith(".json")]
    except OSError:
        found = []
    return sorted(found, key=lambda g: (g != "sa", g))


def load(game=None, root=ROOT):
    """The description of `game`; None: the one RECOMP_GAME names, the only one here, else San Andreas."""
    here = ids(root)
    game = game or os.environ.get("RECOMP_GAME") or (here[0] if here else "sa")
    if game not in here:
        sys.exit("unknown game %r: this source has %s" % (game, ", ".join(here) or "no tools/games/*.json"))
    with open(os.path.join(root, FOLDER, game + ".json"), encoding="utf-8") as f:
        return Game(json.load(f))


def use_tools(game=None):
    """For a shared script that serves every game: from now on `import toolchain` (and any other tool) gives the game's own one when it
    has one. Call it before the imports. Returns the description."""
    game = load(game)
    for folder in (os.path.join(ROOT, "tools"), os.path.join(ROOT, *game["tools"].split("/"))):
        if os.path.isfile(os.path.join(folder, "toolchain.py")):
            sys.path.insert(0, folder)
    return game


def of_script(name=None, *, city_pack=False):
    """The first thing a shared phone script does: which game it works for (`name`, --game, RECOMP_GAME, else as load() says). A game with
    a toolchain of its own also gets its own tools and folders from here on (sa_paths.PATHS). For an app with
    several titles also whose (title_of_script). Returns the description."""
    import progress
    given = progress.game_from_argv()
    if os.environ.get("RECOMP_GAME") and given not in ids():  # a game's own tool runs us, and its --game names one of its titles
        given = None
    game = load(name or given)
    if game["tools"] != "tools":
        os.environ["RECOMP_GAME"] = game["id"]
        use_tools(game["id"])
        # The host recompiler binds its build, ELF and scratch paths at import time.
        # Both cities still use the same Android app folder.
        if city_pack and game["phone"].get("titles"):
            title_of_script(game)
            city = os.environ.get("RECOMP_TITLE") or game["phone"]["titles"]["ids"][0]
            os.environ[game["phone"]["pack_build"]["title_variable"]] = city
            use_tools(game["id"])  # disc detection can put the shared tools first
        import toolchain  # noqa: F401  it puts the game's folders in sa_paths.PATHS
    if not city_pack or game["tools"] == "tools":
        title_of_script(game)
    return game


def title_of_script(game, argv=None):
    """For a phone script of an app with several titles ("phone" titles): RECOMP_TITLE for tools/app_ids.py, from --title or else from the
    disc on the command line (--iso, --recompile-if-needed)."""
    if not game["phone"].get("titles"):
        return
    given = {}
    args = sys.argv[1:] if argv is None else argv
    for i, arg in enumerate(args):
        name, eq, value = arg.partition("=")
        if name in ("--title", "--iso", "--recompile-if-needed"):
            given[name] = value if eq else args[i + 1] if i + 1 < len(args) else ""
    title, disc = given.get("--title"), given.get("--iso") or given.get("--recompile-if-needed")
    if not title and disc and os.path.isfile(disc):
        import importlib
        title = importlib.import_module(game["disc_module"]).check(disc, tuple(game["phone"]["titles"]["ids"])).get("game")
    if title:
        os.environ["RECOMP_TITLE"] = title


def android_command(words, name=None):
    """A command of the Android build for a message: "python3 tools/android.py keygen --auto", with the game's name when it needs one."""
    game = load(name)
    tool = game.tool("android.py")
    own = " --game " + game["id"] if tool == "tools/android.py" and game["tools"] != "tools" else ""
    return "python3 %s %s%s" % (tool, words, own)


def hand_to_own_script(script, args=None):
    """The first thing tools/<script> does when it is run: in another game's source than San Andreas' it is that game's own script that
    does the work, with the same arguments, so a launcher built before the scripts moved, or a person, can go on calling the shared name.
    Comes back only for San Andreas. The child has RECOMP_SHARED_CALL=1 in its environment, and everything it starts inherits that: a build
    that asks here for something else (the launcher) is served; the same command inside itself, or a fourth call deep, is a loop."""
    args = sys.argv[1:] if args is None else args
    given = next((a.split("=", 1)[1] for a in args if a.startswith("--game=")), None)
    if "--game" in args and args.index("--game") + 1 < len(args):
        given = args[args.index("--game") + 1]
    game = load(given if given in ids() else None)
    own = game.tool(script)
    if game["id"] == "sa" or own == "tools/" + script:
        return
    if script == "build.py" and "--launcher" in args:
        # The game's launcher command has a different spelling, but accepts the same bundle options.
        options = [flag for flag in ("--bundle-source", "--no-docs") if flag in args]
        own, args = game["launcher_command"][0], game["launcher_command"][1:] + options
        os.chdir(ROOT)
    elif "--game" in args[:-1] and args[args.index("--game") + 1] == game["id"]:  # said, but its script does one game only
        at = args.index("--game")
        args = args[:at] + args[at + 2:]
    else:
        args = [a for a in args if a != "--game=" + game["id"]]
    import zlib
    call = "%08x" % zlib.crc32("\0".join([ROOT, own] + args).encode("utf-8", "surrogateescape"))
    outer = os.environ.get("RECOMP_SHARED_CALLS", "").split()  # the calls this one runs inside of
    if call in outer or len(outer) >= 3:
        sys.exit("error: %s and tools/%s call each other without end" % (own, script))
    os.environ["RECOMP_SHARED_CALLS"] = " ".join(outer + [call])
    os.environ["RECOMP_SHARED_CALL"] = "1"
    cmd = [sys.executable, "-I", "-X", "utf8", os.path.join(ROOT, *own.split("/"))] + args
    sys.stdout.flush()
    sys.stderr.flush()
    if os.name != "nt":
        os.execv(sys.executable, cmd)  # this very process goes on as the other script: its output, signals and end are the caller's
    import subprocess
    child = subprocess.Popen(cmd)
    while True:
        try:
            sys.exit(child.wait())
        except KeyboardInterrupt:  # the child had it too, and says how it ends
            pass


class _OwnToolsFirst:
    """`import backup` gives the game's own backup.py although a shared tool has put tools/ in front of sys.path."""

    def __init__(self, folder):
        self.folder = folder

    def find_spec(self, name, path=None, _target=None):
        own = os.path.join(self.folder, name + ".py")
        return importlib.util.spec_from_file_location(name, own) if path is None and os.path.isfile(own) else None


def read_pointer(path):
    """The folder a pointer file names (the build folder or the data folder chosen elsewhere), None without one."""
    try:
        with open(path, encoding="utf-8") as f:
            line = f.read().strip()
        return os.path.abspath(line) if line else None
    except OSError:
        return None


LONGEST_BUILD_FOLDER = 79  # Windows: the deepest file of a build is about 180 characters below it, 260 is the limit (tools/build.py check_path_room)


def short_build_folder(game, pointer, default, windows=os.name == "nt"):
    """Windows, a game that is built in its source folder: "Extract all" in Downloads makes a path in which nothing can be built. The build
    folder is then one in the player's own program data, named in `pointer` as if it had been chosen in Setup, where the launcher reads
    it too. Nothing changes when a folder was chosen, when there is a build already, or when the path is short enough."""
    if not windows or len(default) <= LONGEST_BUILD_FOLDER or os.environ.get(game["build_folder"]["variable"]) or read_pointer(pointer) or \
            os.path.exists(os.path.join(default, "release", "CMakeCache.txt")):
        return
    import zlib
    name = "%s-%04x" % (game["build_folder"]["name"], zlib.crc32(os.path.normcase(ROOT).encode("utf-8")) & 0xFFFF)  # each source its own
    folder = os.path.join(os.environ.get("LOCALAPPDATA") or os.path.join(os.path.expanduser("~"), "AppData", "Local"), name)
    if len(folder) > LONGEST_BUILD_FOLDER:
        return
    try:
        with open(pointer, "w", encoding="utf-8") as f:
            f.write(folder + "\n")
    except OSError:  # a folder that cannot be written: the doctor says so
        pass


def shared_module(name, as_name=None):
    """tools/<name>.py as a module of its own, for a game's tool of the same name."""
    as_name = as_name or "shared_" + name
    spec = importlib.util.spec_from_file_location(as_name, os.path.join(ROOT, "tools", name + ".py"))
    module = importlib.util.module_from_spec(spec)
    if as_name == name:
        sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def load_toolchain(own_tools, build):
    """tools/toolchain.py for a game with a toolchain.py of its own in `own_tools`: built in `build`, and what `import toolchain` gives
    from now on, here and in the shared tools. The game changes the names in it that are its own."""
    sys.meta_path.insert(0, _OwnToolsFirst(own_tools))
    for folder in (own_tools, os.path.join(ROOT, "tools")):
        if folder not in sys.path:
            sys.path.append(folder)
    os.environ["SA_BUILD_DIR"] = os.path.abspath(build)
    return shared_module("toolchain", "toolchain")


def system_data_folder(name):
    """`name` in the system's place for a program's data (src/util/sa_home.h userDataFolder is the same rule)."""
    if sys.platform == "win32":
        return os.path.join(os.environ.get("LOCALAPPDATA", os.path.expanduser("~")), name)
    if sys.platform == "darwin":
        return os.path.join(os.path.expanduser("~/Library/Application Support"), name)
    xdg = os.environ.get("XDG_DATA_HOME", "")
    return os.path.join(xdg if xdg.startswith("/") else os.path.expanduser("~/.local/share"), name)


def data_base(game, managed=True):
    """Where a game without a data home keeps its saves: RecompLauncher's folder when that started it (not with managed=False), the one the
    player chose (location.txt in the usual one), else the usual one. Its own variable is not looked at here (saves_folder)."""
    if managed and game["recomplauncher"] and os.environ.get("RECOMPLAUNCHER_DATA"):
        return os.environ["RECOMPLAUNCHER_DATA"]
    usual = system_data_folder(game["data_folder"]["name"])
    return read_pointer(os.path.join(usual, "location.txt")) or usual


def saves_folder(game, title=""):
    """The folder with the saves as the game itself picks it: its variable, else data_base, with a folder for each `title` of a game that
    has several (GTA Stories: VCS, LCS)."""
    return os.environ.get(game["data_folder"]["variable"]) or os.path.join(data_base(game), title).rstrip("/\\")


def only_game(game=None, root=ROOT):
    """The game a package is made of. A package holds one game's source, so it is made in a tree with that one alone: its public clone,
    or an export."""
    here = ids(root)
    if len(here) > 1:
        sys.exit("package: this tree has several games (%s) and a package holds one. Make it in the game's public repository, or in an "
                 "export of it" % ", ".join(here))
    return load(game, root)


def package_options(doc, out):
    """The command line every package tool has: --game, --ref, --out (`out`: what its default is, for the help)."""
    ap = argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", help="only checked: the tree holds one game")
    ap.add_argument("--ref", default="HEAD", help="the commit or tag to package")
    ap.add_argument("--out", help="the folder the files go to (default: %s)" % out)
    return ap


def check_list(key, default=None, root=ROOT):
    """checks.<key> of every game here, put together (lists are joined, mappings merged)."""
    out = type(default)() if default is not None else []
    for g in ids(root):
        value = load(g, root).get("checks", {}).get(key)
        if value:
            out.update(value) if isinstance(out, dict) else out.extend(v for v in value if v not in out)
    return out


def asset_names(game, version):
    """Every release file of the game that these tools make, phone apps left out."""
    p = game["packages"]
    out = [game.asset(n, version) for n in list(p.get("bundle", {}).values()) + p.get("tar", [])]
    if p.get("source"):
        out += [game.asset(n, version) for n in [p["source"]["name"]] + p["source"]["same_as"]]
    if p.get("appimage"):
        out += [game.asset(p["appimage"].format(arch=a), version) for a in ("x64", "arm64")]
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game")
    how = ap.add_mutually_exclusive_group()
    for flag in ("--shell", "--batch"):
        how.add_argument(flag, action="store_true")
    a = ap.parse_args(argv)
    if a.shell or a.batch:
        game = load(a.game)
        values = [("GAME_ID", game["id"]), ("GAME_LAUNCHER", game["launcher"]), ("GAME_REPOSITORY", game["repository"]),
                  ("GAME_SCRIPT", game["launcher_command"][0]), ("GAME_ARGS", " ".join(game["launcher_command"][1:]))]
        values += [("GAME_" + name.upper(), game.tool(name + ".py")) for name in ("doctor", "setup_report")]
        values += [("GAME_UPDATE", game.tool("update.py") if os.path.isfile(os.path.join(ROOT, *game.tool("update.py").split("/"))) else "")]
        values += [("GAME_LONG_FOLDER", "1" if len(ROOT) > game["longest_folder"] else "")]
        for key, value in values:
            print("%s='%s'" % (key, value) if a.shell else "%s=%s" % (key, value.replace("/", "\\") if "/" in value and key != "GAME_REPOSITORY" else value))
    else:
        for g in [a.game] if a.game else ids():
            game = load(g)
            print("%s: %s %s, github.com/%s" % (g, game["product"], game.version() or "(no version)", game["repository"]))
            for name in asset_names(game, game.version()):
                print("    " + name)
    return 0


if __name__ == "__main__":
    sys.exit(main())
