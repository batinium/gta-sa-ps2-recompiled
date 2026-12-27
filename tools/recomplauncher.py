#!/usr/bin/env python3
"""The two steps RecompLauncher runs (recomplauncher.json, https://github.com/elripalda/RecompLauncher), through
recomplauncher.cmd / recomplauncher.sh. Both are windowless and never ask anything. For the game RECOMP_GAME names, else the only one
here, else San Andreas (tools/games.py); its recomplauncher.json says which.

    python3 tools/recomplauncher.py prepare [--game=ISO]    build the game from the disc (tools/prepare.py), printing
                                                            `progress 0.4 Text` lines
        --vulkan, --dlss    Windows, the ticks of recomplauncher.json's prepare.options: the Vulkan renderer, and NVIDIA
                            DLSS (with Vulkan; downloads NVIDIA's Streamline SDK, whose licence the tick accepts). Only for a
                            game whose description has "ticks" in "recomplauncher"
    python3 tools/recomplauncher.py play [--game=ISO]       our launcher's window, one press of Play from the built game, until both
                                                            are closed. The launcher owns the auto-start preference and
                                                            keeps its window open if setup is incomplete.
    python3 tools/recomplauncher.py env --shell|--batch     the variables that put our own launcher into the same folders
                                                            (recomplauncher.sh / .cmd without an argument: Easy Setup off)

prepare and play note the data folder in recomplauncher-data.txt in the source folder. With it our launcher uses the same
folders also when it is opened by hand (start-windows.bat, start.sh: `env`; the launcher itself: launcher/model/recomp_link.h).

ISO: --game, else RECOMP_ISO, else SA_ISO: an .iso or the same disc compressed as a .chd. Everything is written under
RECOMPLAUNCHER_DATA (or --data). A game with a data home (San Andreas) keeps it in the folder `h` (tools/sa_paths.py, SA_HOME):
the game, sa.ini, logs, the recompiled code and data/ (saves, mods). A game without one (Bully) has its data folder there (its
saves, settings, mods, screenshots) and its build folder in `b` inside it. The names are one letter because a Windows build
folder has to be short.
"""
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
HOME_NAME = "h"   # a game with a data home: the home
BUILD_NAME = "b"  # a game without one: its build folder inside its data folder
READY = "recomplauncher-ready.txt"  # prepare.done in recomplauncher.json: there only after a finished build
EXIT_NOT_BUILT = 64                 # exit_codes in recomplauncher.json
WINDOW_SECONDS = 60                 # as long our launcher has to show its window; then Play reports a launch error
LINK = "recomplauncher-data.txt"    # launcher/model/recomp_link.h kFile
WINDOWS = os.name == "nt"
# where each stage of tools/prepare.py and tools/build.py sits on the 0..1 line (a download keeps the one before it)
STAGES = {"streamline_download": (0.002, 0.009), "streamline_verify": (0.009, 0.0095), "streamline_unpack": (0.0095, 0.01), "home": (0.01, 0.02), "tools": (0.03, 0.04), "build": (0.04, 0.05), "disc": (0.05, 0.06),
          "recompiler": (0.06, 0.16), "translate": (0.16, 0.24), "vu1": (0.24, 0.25), "overlays": (0.25, 0.27),
          "configure": (0.27, 0.30), "compile": (0.30, 0.90), "link": (0.90, 0.99)}
sys.path.insert(0, HERE)  # python -I leaves the script's folder out
import games  # noqa: E402

GAME = games.load()  # RECOMP_GAME, else the only game here, else San Andreas


def say(fraction, text):
    print("progress %.3f %s" % (fraction, text), flush=True)


class Progress:
    """The `@sa {...}` lines of the build tools (tools/progress.py) as RecompLauncher's progress lines."""

    def __init__(self):
        self.at, self.lo, self.hi, self.title = 0.0, 0.0, 0.02, "Starting"
        self.error = None  # (code, message) of the last error event
        self.current = False

    def line(self, line):
        if line.startswith("@sa "):
            try:
                e = json.loads(line[4:])
            except ValueError:
                return
            if "stage" in e:
                # prepare.py's own "disc" comes before the recompile's: the line never goes back
                self.lo, self.hi = STAGES.get(e["stage"], (self.at, self.at))
                self.title = e.get("title") or self.title
                self.step(self.lo, self.title)
            elif e.get("total"):
                part = min(1.0, float(e.get("progress", 0)) / float(e["total"]))
                self.step(self.lo + (self.hi - self.lo) * part, self.title)
            elif "error" in e:
                # prepare.py ends with a plain "build_failed": the build's own, closer reason stays
                if not (self.error and e.get("error") == "build_failed"):
                    self.error = (e.get("error"), e.get("message") or "")
            return
        if line == "[prepare] the game is built and current":
            self.current = True
        if not line.startswith("progress "):
            print(line, flush=True)

    def step(self, to, text):
        to = max(self.at, to)
        if to - self.at >= 0.002 or text != getattr(self, "said", None):
            self.at, self.said = to, text
            say(to, text)


def reason(code, message, home):
    """The last line the player reads: what to do, without the project launcher's buttons."""
    log = os.path.join(home, "build.log")
    again = "then press Set Up again"
    sys.path.insert(0, HERE)
    import toolchain
    if code == "missing_packages" and toolchain.steamos():
        return ("SteamOS has no compiler or CMake, so the game cannot be built on it as it is. Use the AppImage "
                "version of the game, which carries them (tried in Linux containers, not yet on a Deck itself), or build it "
                "on another computer, or inside a distrobox container that has them (%s). Build log: %s" % (toolchain.guide_address("LINUX.md"), log))
    if code == "missing_packages":
        return ("Build tools are missing. Install the packages listed above (python3 tools/build.py --check-deps shows "
                "them), %s." % again)
    if code == "no_clt":
        return "Apple's Command Line Tools are missing: run xcode-select --install in Terminal, %s." % again
    if code == "path_too_long":
        return ("The game's folder path is too long for a Windows build. Move it to a library with a short path, such "
                "as C:\\Games, %s." % again)
    if code == "path_sign":
        return ("The game's folder has a sign in its path (& ^ or ;) at which Windows' build tools stop. Move it to a library "
                "without it, such as C:\\Games, %s." % again)
    if code == "download_failed":
        return "A download the build needs failed. Check the internet connection, %s." % again
    if code == "disk_full":
        return "The drive is full. Free at least 10 GB, %s." % again
    if code == "out_of_memory":
        return "The build ran out of memory. Close other programs, %s." % again
    if "fail" in (code or ""):
        return "The build did not finish. Its log: %s" % log
    return "%s (build log: %s)" % ((message or "The build did not finish").rstrip("."), log)


def run_build(cmd, env, progress):
    proc = subprocess.Popen(cmd, cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            stdin=subprocess.DEVNULL, text=True, encoding="utf-8", errors="replace")
    for line in proc.stdout:
        progress.line(line.rstrip("\r\n"))
    return proc.wait()


def set_ini(path, values):
    """`values` into sa.ini, every other line kept. A new file (none, or only iso=) also gets the game's first-install mark, as
    the launcher's own choices do (src/settings/profiles.cpp needsDefaultsMark), or the game would take it for an old one."""
    lines = []
    if os.path.isfile(path):
        with open(path, encoding="utf-8", errors="replace") as f:
            lines = f.read().splitlines()

    def key(line):
        return line.partition("=")[0].strip().lower() if "=" in line else ""
    values = dict(values)
    if all(key(ln) in ("", "iso") for ln in lines):
        with open(os.path.join(ROOT, "src", "settings", "profiles.h"), encoding="utf-8") as f:
            values["defaults.version"] = re.search(r"kDefaultsVersion = (\d+)", f.read()).group(1)
    lines = [ln for ln in lines if key(ln) not in values] + ["%s=%s" % kv for kv in values.items()]
    with open(path + ".tmp", "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    os.replace(path + ".tmp", path)


def graphics_plan(vulkan, dlss, built, chosen):
    """What the ticks mean for this build: (sa.ini values to write, build Vulkan in, build DLSS in).
    built: build_info.json of the finished game, None before the first; chosen: sa.ini's display.renderer.
    A tick is also the choice to start with, but only when its part is new in the game: pressing Set Up again (an update)
    never undoes what the player picked in the game since. A part the game has stays in it without the tick."""
    had_vulkan, had_dlss = bool((built or {}).get("rhi_vulkan")), bool((built or {}).get("streamline"))
    values = {}
    if dlss and not had_dlss:
        values = {"display.renderer": "1", "display.upscaler": "10"}
    elif (vulkan or dlss) and not had_vulkan:
        values = {"display.renderer": "1"}
    elif not (vulkan or dlss) and built is None and chosen == "1":  # ticked, stopped before it was built, now without
        values = {"display.renderer": "0", "display.upscaler": "0"}
    renderer = values.get("display.renderer", chosen)
    return values, vulkan or dlss or had_vulkan or renderer == "1", dlss or had_dlss


def streamline_sdk(home, env, progress, fetch):
    """NVIDIA's Streamline SDK in the data folder (an update replaces the source folder, so not there), downloaded when
    `fetch`: its path, or None."""
    import deps
    base = os.path.join(home, "deps-nvidia")
    sdk = os.path.join(base, "streamline")

    def ready():  # version.txt is written last
        try:
            with open(os.path.join(sdk, "version.txt"), encoding="utf-8") as f:
                version = f.read().split()[0]
        except (OSError, IndexError):
            return False
        return version == deps.STREAMLINE["version"] and all(
            os.path.isfile(os.path.join(sdk, "bin", "x64", name)) for name in deps.STREAMLINE_GAME_DLLS)
    if not ready() and fetch:
        if run_build([sys.executable, "-I", "-X", "utf8", os.path.join(HERE, "deps.py"), "streamline", base], env, progress) == 0:
            shutil.rmtree(os.path.join(base, "download"), ignore_errors=True)  # 263 MB, unpacked now
    return sdk if ready() else None


def graphics_env(home, env, progress, vulkan, dlss):
    """The build's environment and sa.ini for the ticks (Windows). False when DLSS was asked for and could not be fetched."""
    import toolchain
    try:
        with open(os.path.join(home, "build_info.json"), encoding="utf-8") as f:
            built = json.load(f)
    except (OSError, ValueError):
        built = None
    ini = os.path.join(home, "sa.ini")
    values, with_vulkan, with_dlss = graphics_plan(vulkan, dlss, built, toolchain.ini_value(ini, "display.renderer"))
    if with_dlss:
        sdk = streamline_sdk(home, env, progress, fetch=dlss)
        if not sdk and dlss:
            return False
        env["SA_STREAMLINE"] = "1" if sdk else "0"  # files deleted by the player and not ticked again: built without
        if sdk:
            env["SA_STREAMLINE_DIR"] = sdk
    if with_vulkan:
        env["SA_RHI_VULKAN"] = "1"
    if values:
        set_ini(ini, values)
    return True


def disc_module():
    """The game's disc check (tools/games/<game>.json disc_module): .iso and .chd alike."""
    import importlib
    games.use_tools(GAME["id"])
    return importlib.import_module(GAME["disc_module"])


def prepare(iso, home, env, vulkan=False, dlss=False, build=None):
    """`home`: where the done file goes; `build`: the build folder (the home for a game with a data home)."""
    build = build or home
    ready = os.path.join(home, READY)
    if os.path.isfile(ready):  # a rejected disc or cancelled repair must not leave setup marked complete
        os.remove(ready)
    say(0.0, "Checking your disc")
    if not iso or not os.path.isfile(iso):
        print("wrong-input game The disc image (.iso or .chd) was not found.", flush=True)
        return 2
    disc = disc_module().check(iso)
    if not disc.get("ok"):
        print("wrong-input game " + " ".join(str(disc.get("message")).split()), flush=True)
        return 2
    os.makedirs(build, exist_ok=True)
    progress = Progress()
    env["SA_PROGRESS"] = "json"
    env["RECOMP_GAME"] = GAME["id"]
    if WINDOWS and "ticks" in GAME["recomplauncher"] and not graphics_env(home, env, progress, vulkan, dlss):
        print("NVIDIA's DLSS files could not be downloaded (%s). Press Set Up again, or untick NVIDIA DLSS."
              % ((progress.error or ("", ""))[1] or "no reason given"), flush=True)
        return 1
    code = run_build([sys.executable, "-I", "-X", "utf8", os.path.join(HERE, "prepare.py"), os.path.abspath(iso), "--progress", "json"],
                     env, progress)
    if code != 0:
        error, message = progress.error or ("error", "")
        print(reason(error, message, build), flush=True)
        return 1
    if not os.environ.get("SA_OWN_LAUNCHER"):  # (the AppImage carries it)
        say(max(progress.at, 0.99), "Building the launcher")
        if run_build([sys.executable, "-I", "-X", "utf8", os.path.join(ROOT, *GAME["launcher_command"][0].split("/"))] +
                     GAME["launcher_command"][1:], env, Progress()) != 0:
            print("The launcher could not be built. Press Set Up again to repair it.", flush=True)
            return 1
    if not own_launcher():
        print("The launcher is missing. Press Set Up again to repair it.", flush=True)
        return 1
    with open(ready, "w", encoding="utf-8") as f:
        f.write("built\n")
    say(1.0, "Already built" if progress.current else "Ready to play")
    return 0


def wanted_revision():
    """The fix in the converted code every player should have: the game's own recompile.py says it when it has one (as
    tools/doctor.py asks), else tools/pack_content.py."""
    import pack_content
    own = os.path.join(ROOT, *GAME["tools"].split("/"), "recompile.py")
    if GAME["tools"] == "tools" or not os.path.isfile(own):
        return pack_content.made_with()
    games.use_tools(GAME["id"])
    import recompile
    return getattr(recompile, "revision", pack_content.made_with)()


def fix_missing(build):
    """The built game (build_info.json in `build`) was converted before a fix every player should have."""
    try:
        with open(os.path.join(build, "build_info.json"), encoding="utf-8") as f:
            return int(json.load(f).get("generated_revision") or 0) < wanted_revision()
    except (OSError, ValueError, AttributeError):
        return False


def own_launcher():
    """Our launcher's program, None when it was not built (an install from before it was)."""
    path = os.environ.get("SA_OWN_LAUNCHER") or os.path.join(ROOT, GAME["launcher"] + (".exe" if WINDOWS else ""))
    inside = os.path.join(path + ".app", "Contents", "MacOS", GAME["launcher"])
    path = inside if sys.platform == "darwin" and os.path.isfile(inside) else path
    return path if os.path.isfile(path) else None


def open_launcher(exe, iso, build, env):
    """Our launcher with one press of Play to go: its exit code once it and the game are closed. None: no window came up (no display,
    an older launcher that does not know the option) or it broke before a game was started."""
    note = os.path.join(build, "run", "recomplauncher-window.txt")  # recomp_play.h noteWindow()
    os.makedirs(os.path.dirname(note), exist_ok=True)

    def noted():
        try:
            with open(note, encoding="utf-8") as f:
                return f.read().split()
        except OSError:
            return []
    try:
        if os.path.exists(note):
            os.remove(note)
        proc = subprocess.Popen([exe, "--play-window"] + (["--iso=" + os.path.abspath(iso)] if iso else []), cwd=ROOT,
                                env=dict(env, RECOMPLAUNCHER="1", SA_PLAY_NOTE=note))
    except OSError:
        return None
    asked = []

    def stop(*_):  # a stop asked of this process is for the launcher, which closes the game first
        asked.append(1)
        proc.terminate()
    if not WINDOWS:
        for number in (signal.SIGTERM, signal.SIGHUP):
            signal.signal(number, stop)
    try:
        until = time.monotonic() + WINDOW_SECONDS
        while proc.poll() is None and "open" not in noted():
            if time.monotonic() > until:
                proc.kill()
                proc.wait()
                return 0 if asked else None
            time.sleep(0.05)
        code = proc.wait()
    finally:
        if not WINDOWS:
            for number in (signal.SIGTERM, signal.SIGHUP):
                signal.signal(number, signal.SIG_DFL)
    said = noted()
    if asked or code == EXIT_NOT_BUILT:
        return 0 if asked else code
    broke = code < 0 or code >= 0xC0000000
    if "open" not in said or (broke and "played" not in said):
        return None
    return 128 - code if code < 0 else code


def play(iso, home, env, build=None, data=None):
    """`home`: where the done file is; `build`: the build folder with the game (the home for a game with a data home)."""
    build = build or home
    exe = os.path.join(build, GAME["build_folder"]["program"] + (".exe" if WINDOWS else ""))
    if not os.path.isfile(exe):
        print("The game isn't built yet: press Set Up again.", flush=True)
        return EXIT_NOT_BUILT
    if fix_missing(build):  # it plays, but RecompLauncher shows Set Up again: without its "done" file the game counts as not prepared
        print("This version fixes the game's converted code: press Set Up once to get it. Until then the old build plays.", flush=True)
        try:
            os.remove(os.path.join(home, READY))
        except OSError:
            pass
    launcher = own_launcher()
    if not launcher:
        print("The launcher is missing: press Set Up again.", flush=True)
        return EXIT_NOT_BUILT
    sys.stdout.flush()
    code = open_launcher(launcher, iso, build, env)
    if code is not None:
        return code
    print("The launcher could not open. Open it again or press Set Up to repair it.", flush=True)
    return 1


def data_places(data):
    """(home, build, the variables that name them) for RecompLauncher's data folder `data`. home: where the done file goes."""
    data = os.path.abspath(data)
    if GAME["data_home"]:
        home = os.path.join(data, HOME_NAME)
        given = os.environ.get("SA_HOME", "")  # the AppImage's AppRun names the same folder through a link without a space
        if given and os.path.isdir(home) and os.path.realpath(given) == os.path.realpath(home):
            home = os.path.abspath(given)
        return home, home, {"SA_HOME": home}
    build = os.path.join(data, BUILD_NAME)
    return data, build, {GAME["build_folder"]["variable"]: build, GAME["data_folder"]["variable"]: data}


def note_data(data, root=ROOT):
    """RecompLauncher's data folder, noted in the source folder. Relative when it is inside it: a portable install moves."""
    data = os.path.abspath(data)
    if os.path.normcase(data).startswith(os.path.normcase(os.path.join(root, ""))):
        data = os.path.relpath(data, root).replace(os.sep, "/")
    try:
        with open(os.path.join(root, LINK), "w", encoding="utf-8", newline="\n") as f:
            f.write(data + "\n")
    except (OSError, UnicodeError):  # a folder that cannot be written: RecompLauncher's own steps work without it
        pass


def noted_data(root=ROOT):
    """The data folder `note_data` wrote, when it is still there."""
    try:
        with open(os.path.join(root, LINK), encoding="utf-8") as f:
            line = f.read().strip()
    except (OSError, UnicodeError):
        return None
    path = os.path.normpath(os.path.join(root, line))
    return path if line and os.path.isdir(path) else None


def linked_env(data):
    """The variables for our launcher opened without RecompLauncher, whose data folder is `data`. A folder somebody chose
    by a variable stays chosen (launcher/model/recomp_link.h linkedVars is the same rule)."""
    chosen = ("RECOMPLAUNCHER_DATA", "SA_HOME", "SA_DATA_DIR", "SA_BUILD_DIR",
              GAME["build_folder"]["variable"], (GAME.get("data_folder") or {}).get("variable"))
    if any(name and os.environ.get(name) for name in chosen):
        return {}
    if "titles" in GAME["recomplauncher"]:  # several games: their tools read this one, and build in the source folder
        names = {"RECOMPLAUNCHER_DATA": data}
    else:
        _, build, names = data_places(data)
        if GAME["data_home"] and not os.path.isdir(build):
            return {}
    return dict(names, RECOMPLAUNCHER="1")  # it installs the releases: no update of our own


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    step, options, ticks = (argv[0] if argv else ""), {}, set()
    for arg in argv[1:]:
        if arg in ("--vulkan", "--dlss") and step == "prepare":
            ticks.add(arg)
            continue
        if arg in ("--shell", "--batch") and step == "env":
            options["how"] = arg
            continue
        key, sep, value = arg.partition("=")
        if key not in ("--game", "--data") or not sep:
            sys.exit(__doc__)
        options[key] = value
    if step not in ("prepare", "play", "env"):
        sys.exit(__doc__)
    data = options.get("--data") or os.environ.get("RECOMPLAUNCHER_DATA")
    linked = None if data or step != "env" else noted_data()
    if not data and not linked:
        if step == "env":  # never set up by RecompLauncher: our launcher as it always is
            return 0
        print("recomplauncher: no data folder (RECOMPLAUNCHER_DATA or --data=DIR)", flush=True)
        return 1
    if step == "env":
        names = linked_env(linked) if linked else data_places(data)[2]
        for key, value in sorted(names.items()):
            print("%s=%s" % (key, value) if options.get("how") == "--batch" else "export %s='%s'" % (key, value.replace("'", "'\\''")))
        return 0
    home, build, names = data_places(data)
    note_data(data)
    env = dict(os.environ, **names)
    # a developer's overrides would write outside {data}
    for name in ("SA_BUILD_DIR", "SA_DATA_DIR", "SA_EXE", GAME["phone"].get("env", "SA") + "_EXE"):
        if name not in names:
            env.pop(name, None)
    env.setdefault("SA_NO_SLOT", "1")  # a player's build never waits in the developers' queue (tools/slots.py)
    # RecompLauncher's TMPDIR is inside the game's folder. FFmpeg's configure (built from source on macOS) fails on a
    # space in it, so there the system's temp folder serves
    if not WINDOWS and " " in env.get("TMPDIR", ""):
        del env["TMPDIR"]
    os.environ.update(names)  # the game's own tools read them when this imports them (its toolchain)
    iso = options.get("--game") or os.environ.get("RECOMP_ISO") or os.environ.get("SA_ISO")
    if step == "prepare":
        return prepare(iso, home, env, "--vulkan" in ticks, "--dlss" in ticks, build=build)
    code = play(iso, home, env, build=build, data=os.path.abspath(data))
    return code - (1 << 32) if code > 0x7FFFFFFF else code  # Windows: a crash's code (0xC0000005) as sys.exit takes it


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):  # RecompLauncher reads UTF-8, whatever the console's code page
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    sys.exit(main())
