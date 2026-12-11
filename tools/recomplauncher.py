#!/usr/bin/env python3
"""The two steps RecompLauncher runs (recomplauncher.json, https://github.com/elripalda/RecompLauncher), through
recomplauncher.cmd / recomplauncher.sh. Both are windowless and never ask anything.

    python3 tools/recomplauncher.py prepare [--game=ISO]    build the game from the disc (tools/prepare.py), printing
                                                            `progress 0.4 Text` lines
    python3 tools/recomplauncher.py play [--game=ISO]       start the built game and wait for it

ISO: --game, else SA_ISO. Everything is written under RECOMPLAUNCHER_DATA (or --data), in its folder `h`, which is the
data home (tools/sa_paths.py, SA_HOME): the game, sa.ini, logs, the recompiled code and data/ (saves, mods). The name is
one letter because a Windows build folder has to be short.
"""
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
HOME_NAME = "h"
READY = "recomplauncher-ready.txt"  # prepare.done in recomplauncher.json: there only after a finished build
EXIT_NOT_BUILT = 64                 # exit_codes in recomplauncher.json
WINDOWS = os.name == "nt"
# where each stage of tools/prepare.py and tools/build.py sits on the 0..1 line (a download keeps the one before it)
STAGES = {"home": (0.01, 0.02), "tools": (0.03, 0.04), "build": (0.04, 0.05), "disc": (0.05, 0.06),
          "recompiler": (0.06, 0.16), "translate": (0.16, 0.24), "vu1": (0.24, 0.25), "overlays": (0.25, 0.27),
          "configure": (0.27, 0.30), "compile": (0.30, 0.90), "link": (0.90, 0.99)}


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


def steamos():
    """SteamOS (a Steam Deck): a read-only system without a compiler, so the build tools cannot be installed the usual way."""
    try:
        with open("/etc/os-release", encoding="utf-8", errors="replace") as f:
            text = f.read()
    except OSError:
        return False
    return any(line.strip().replace('"', "") in ("ID=steamos", "ID_LIKE=steamos") for line in text.splitlines())


def reason(code, message, home):
    """The last line the player reads: what to do, without the project launcher's buttons."""
    log = os.path.join(home, "build.log")
    again = "then press Set Up again"
    if code == "missing_packages" and steamos():
        return ("SteamOS has no compiler or CMake, so the game cannot be built on it as it is. Build it on another "
                "computer, or inside a distrobox container that has them (docs/LINUX.md). Build log: %s" % log)
    if code == "missing_packages":
        return ("Build tools are missing. Install the packages listed above (python3 tools/build.py --check-deps shows "
                "them), %s." % again)
    if code == "no_clt":
        return "Apple's Command Line Tools are missing: run xcode-select --install in Terminal, %s." % again
    if code == "path_too_long":
        return ("The game's folder path is too long for a Windows build. Move it to a library with a short path, such "
                "as C:\\Games, %s." % again)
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


def prepare(iso, home, env):
    import shutil
    import sa_disc
    say(0.0, "Checking your disc")
    if not iso or not os.path.isfile(iso):
        print("wrong-input game The disc image was not found.", flush=True)
        return 2
    disc = sa_disc.check(iso)
    if not disc.get("ok"):
        print("wrong-input game " + " ".join(str(disc.get("message")).split()), flush=True)
        return 2
    ready = os.path.join(home, READY)
    os.makedirs(home, exist_ok=True)
    if os.path.isfile(ready):  # gone until this run has finished: a cancelled build never looks finished
        os.remove(ready)
    if not os.path.isdir(os.path.join(ROOT, "deps")) and not shutil.which("git"):
        print("Git is needed to download the libraries the build uses. Install it from https://git-scm.com, then press "
              "Set Up again.", flush=True)
        return 1
    progress = Progress()
    code = run_build([sys.executable, "-I", os.path.join(HERE, "prepare.py"), os.path.abspath(iso), "--progress", "json"],
                     env, progress)
    if code != 0:
        error, message = progress.error or ("error", "")
        print(reason(error, message, home), flush=True)
        return 1
    with open(ready, "w", encoding="utf-8") as f:
        f.write("built\n")
    say(1.0, "Already built" if progress.current else "Ready to play")
    return 0


def play(iso, home, env):
    exe = os.path.join(home, "sa.exe" if WINDOWS else "sa")
    if not os.path.isfile(exe):
        print("The game isn't built yet: press Set Up again.", flush=True)
        return EXIT_NOT_BUILT
    argv = [exe] + ([os.path.abspath(iso)] if iso else [])  # without it the game reads iso= in sa.ini
    sys.stdout.flush()
    try:
        if WINDOWS:
            return subprocess.call(argv, cwd=home, env=env)
        if not os.access(exe, os.X_OK):  # a copy or an unpacker that dropped the executable bit
            os.chmod(exe, os.stat(exe).st_mode | 0o111)
        os.chdir(home)
        os.execve(exe, argv, env)  # the launcher's "stop" then reaches the game itself
    except OSError as e:
        print("The game is built but could not be started (%s: %s). Its log folder: %s"
              % (exe, e.strerror or e, os.path.join(home, "logs")), flush=True)
        return 1


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    step, options = (argv[0] if argv else ""), {}
    for arg in argv[1:]:
        key, sep, value = arg.partition("=")
        if key not in ("--game", "--data") or not sep:
            sys.exit(__doc__)
        options[key] = value
    if step not in ("prepare", "play"):
        sys.exit(__doc__)
    data = options.get("--data") or os.environ.get("RECOMPLAUNCHER_DATA")
    if not data:
        print("recomplauncher: no data folder (RECOMPLAUNCHER_DATA or --data=DIR)", flush=True)
        return 1
    home = os.path.join(os.path.abspath(data), HOME_NAME)
    env = dict(os.environ, SA_HOME=home)
    for name in ("SA_BUILD_DIR", "SA_DATA_DIR", "SA_EXE"):  # a developer's overrides would write outside {data}
        env.pop(name, None)
    env.setdefault("SA_NO_SLOT", "1")  # a player's build never waits in the developers' queue (tools/slots.py)
    # RecompLauncher's TMPDIR is inside the game's folder. FFmpeg's configure (built from source on macOS) fails on a
    # space in it, so there the system's temp folder serves
    if not WINDOWS and " " in env.get("TMPDIR", ""):
        del env["TMPDIR"]
    iso = options.get("--game") or os.environ.get("SA_ISO")
    return (prepare if step == "prepare" else play)(iso, home, env)


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):  # RecompLauncher reads UTF-8, whatever the console's code page
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    sys.path.insert(0, HERE)  # python -I leaves the script's folder out
    sys.exit(main())
