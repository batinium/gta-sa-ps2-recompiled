"""Shared helpers for the build scripts (tools/build.py, recompile.py, run.py, ...). Standard library only.

- Windows: builds with llvm-mingw's clang + Ninja (downloaded into build/build-tools; no Visual Studio). With
  SA_TOOLCHAIN=msvc: the newest Visual Studio with the C++ x64 toolset (vswhere), its vcvars64 environment (cached in
  build/msvc_env.json) and clang-cl. Standalone CMake / Ninja / LLVM / JDK from scoop are preferred when installed.
- Linux: the newest LLVM 19+ (Debian / Ubuntu's /usr/lib/llvm-<N>/bin, apt.llvm.org, or the distro's own clang on
  PATH) goes first on PATH, so clang, clang++, ld.lld and llvm-profdata are one version; CMake and Ninja from PATH.
  `check_linux_deps()` lists the packages the build needs (docs/LINUX.md).
"""
import glob
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# The build folder: build/ in the repository, or one chosen elsewhere (another drive...) - SA_BUILD_DIR for one run,
# or kept in .sa-build-dir (tools/build_dir.py). The built game, its sa.ini, the CMake trees and the logs live there;
# the source and generated code stay here. The test tools keep their output in build/.
DEFAULT_BUILD = os.path.join(ROOT, "build")
BUILD_POINTER = os.path.join(ROOT, ".sa-build-dir")


def read_build_pointer():
    try:
        with open(BUILD_POINTER, encoding="utf-8") as f:
            value = f.read().strip()
        return os.path.abspath(value) if value else None
    except OSError:
        return None


GAMES = ("sa",)
GAME = (os.environ.get("SA_TOOLS_GAME") or "sa").strip().lower()
if GAME not in GAMES:
    sys.exit("[build] unknown game %r (SA_TOOLS_GAME): %s" % (GAME, ", ".join(GAMES)))
# The data home (tools/sa_paths.py): the per-user folder outside the source that holds the build, the settings, the
# saves and the recompiled code. A source folder set up before it (a build/ with a game in it, or .sa-build-dir) keeps
# using build/ until the player copies their data over (sa_paths.py migrate / the launcher's "Move my data").
import progress  # noqa: E402
import sa_paths  # noqa: E402
PATHS = sa_paths.PATHS
HOME_MODE = sa_paths.home_mode(PATHS)
_BASE_BUILD = PATHS["build"] if HOME_MODE else (read_build_pointer() or DEFAULT_BUILD)
BUILD = os.path.abspath(os.environ.get("SA_BUILD_DIR") or _BASE_BUILD)
BUILD_DIR = os.path.join(BUILD, "release")


def guide_address(name):
    """Where to read docs/NAME: here, or in San Andreas' repository (a game's public source does not have its pages)."""
    return "docs/" + name if os.path.isfile(os.path.join(ROOT, "docs", name)) else "https://github.com/batinium/gta-sa-ps2-recompiled/blob/main/docs/" + name


def show(path):
    """A path for messages: relative to the repository when it is inside it, else absolute (the build folder can be on
    another drive, where os.path.relpath fails)."""
    path = os.path.abspath(path)
    try:
        rel = os.path.relpath(path, ROOT)
    except ValueError:
        return path
    return path if rel.startswith("..") else rel
IS_WINDOWS = platform.system() == "Windows"
# macOS: Apple Silicon only, Apple's clang and linker from the Command Line Tools (docs/MACOS.md)
IS_MACOS = platform.system() == "Darwin"
# FreeBSD: the base system's clang (19+ since 14.3) or one from pkg; the rest from pkg (docs/FREEBSD.md)
IS_FREEBSD = platform.system() == "FreeBSD"

# our progress lines and the tools' output interleave in order even when stdout is a pipe, in UTF-8
progress.utf8_output()
ISO_GLOB = "*San Andreas*.iso"  # or the same disc compressed: .chd (tools/chd.py)
GAME_TITLE = "San Andreas"
ISO_ENV = "SA_ISO"


def exe(path):
    """`path` with the platform's executable suffix."""
    return path + ".exe" if IS_WINDOWS else path


GHIDRA_VERSION = "12.1.4"  # the analysed EE project and the ghidra-emotionengine-reloaded extension are for this one


def ghidra_home(env_var="GHIDRA_HOME"):
    """The Ghidra install the analysis tools use: `env_var`, else scoop's GHIDRA_VERSION, else scoop's current. Scoop
    moves `current` to newer releases (12.2 wants JDK 25, so the headless tools stopped starting, 2026-10-31)."""
    if os.environ.get(env_var):
        return os.environ[env_var]
    apps = os.path.join(os.path.expanduser("~"), "scoop", "apps", "ghidra")
    pinned = sorted(d for d in (os.listdir(apps) if os.path.isdir(apps) else []) if d.startswith(GHIDRA_VERSION))
    return os.path.join(apps, pinned[-1] if pinned else "current")


def game_exe(build_dir):
    """sa.exe of a build tree: the main one (build/release) puts it at the top of build/ (CMakeLists.txt), others
    (build/pgo-gen) in their own runtime folder."""
    if os.path.normcase(os.path.abspath(build_dir)) == os.path.normcase(os.path.abspath(BUILD_DIR)):
        return exe(os.path.join(BUILD, "sa"))
    return exe(os.path.join(build_dir, "third_party", "PS2Recomp", "ps2xRuntime", "sa"))


# where sa.exe was built before it moved to build/ (2026-10-29): build.py takes the player's sa.ini from there
OLD_GAME_DIR = os.path.join(BUILD_DIR, "third_party", "PS2Recomp", "ps2xRuntime")


# SA_EXE=<path>: run another build (tools/run.py and everything on top of it), e.g. the instrumented PGO build
SA_EXE = os.environ.get("SA_EXE") or game_exe(BUILD_DIR)
RECOMP_EXE = exe(os.path.join(BUILD_DIR, "third_party", "PS2Recomp", "ps2xRecomp", "ps2_recomp"))
# SA_EXEC_LINKER (tools/device_pack.py inside the Android app): programs the app unpacked can only be started through the
# system's linker, Python itself too; -I would ignore the PYTHONHOME it needs there. -X utf8: files, names and pipes are UTF-8 in every
# tool whatever the computer's code page (a Windows user named in Cyrillic); PYTHONUTF8 does it for tools started without -I
os.environ.setdefault("PYTHONUTF8", "1")
PY = [os.environ["SA_EXEC_LINKER"], sys.executable] if os.environ.get("SA_EXEC_LINKER") else [sys.executable, "-I", "-X", "utf8"]


def tool(name):
    return os.path.join(ROOT, "tools", name)


# ---- progress events --------------------------------------------------------------------------------------------
# With --progress json (build.py) or SA_PROGRESS=json the tools also print machine-readable lines, `@sa {...}`.
from progress import EVENT_PREFIX, json_progress, event  # noqa: E402,F401  the home of the @sa lines (tools/progress.py)


def set_json_progress():
    os.environ["SA_PROGRESS"] = "json"


def stage(stage_id, title):
    """A new step of a long run, for the launcher (the tools print their own `[tag] ...` line for people)."""
    event(stage=stage_id, title=title)


def fail(message, code="error", log=None):
    """Stops with `error: message`. `code` names the failure for the launcher (its table of messages and fixes)."""
    event(error=code, message=message, log=show(log).replace(os.sep, "/") if log else None)
    sys.exit("error: " + message)


def remember_error(code):
    """build/last-error.txt: the message a tool stopped with (a SystemExit carrying text), for the start scripts' report
    (tools/setup_report.py) when no log holds it. Called by tools/build.py when it ends, never by fail() itself: a check
    that catches fail() (doctor) has not failed."""
    if not isinstance(code, str):
        return
    try:
        os.makedirs(BUILD, exist_ok=True)
        with open(os.path.join(BUILD, "last-error.txt"), "w", encoding="utf-8") as f:
            f.write("%s\n(%s)\n" % (code, time.strftime("%Y-%m-%d %H:%M")))
    except OSError:
        pass


def ini_value(path, key):
    """`key=value` from an ini-style file (sa.ini), None when absent."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                k, sep, value = line.partition("=")
                if sep and k.strip().lower() == key and value.strip():
                    return value.strip().strip('"')
    except OSError:
        pass
    return None


# sa.ini next to sa.exe (the player's settings and iso=), and the repository root's (older setups)
GAME_INI = os.path.join(BUILD, "sa.ini")
ROOT_INI = os.path.join(ROOT, "sa.ini")


def requested_iso(given=None):
    """Validate a command-line or environment disc override without searching for a disc."""
    chosen = given or os.environ.get(ISO_ENV)
    return find_iso(chosen) if chosen else None


def find_iso(given=None, required=True):
    """The disc image: `given`, SA_ISO, iso=... in build/sa.ini (the one sa.exe reads) or the repository root's
    sa.ini, or a '*San Andreas*.iso' (then .chd) in the repository root."""
    if given:
        import filehash
        if not os.path.isfile(filehash.path_or_fd(given)):
            fail("disc image not found: " + given, "disc_not_found")
        return os.path.abspath(given)
    if os.environ.get(ISO_ENV):
        return find_iso(os.environ[ISO_ENV])
    for ini in (GAME_INI, ROOT_INI):
        value = ini_value(ini, "iso")
        if value and os.path.isfile(value):
            return os.path.abspath(value)
    found = [f for ext in (".iso", ".chd") for where in (os.path.join(PATHS["disc"], "*.iso"), os.path.join(ROOT, ISO_GLOB))
             for f in sorted(glob.glob(where.replace(".iso", ext)))]
    if found:
        return found[0]
    if not required:
        return None  # a build using existing generated code does not need a disc
    fail("no disc image: pass your %s (USA) .iso, set %s, or put the .iso in the repository root" % (GAME_TITLE, ISO_ENV),
         "no_disc")


# ---- the source's identity --------------------------------------------------------------------------------------
def source_version():
    """VERSION (a release's number) and the git commit when this is a clone: {"version": "0.1.0", "commit": "abc..."}
    ("" for what isn't there). Read from the files, so it works without git installed."""
    version = ""
    try:
        with open(os.path.join(ROOT, "VERSION"), encoding="utf-8") as f:
            version = f.read().strip()
    except OSError:
        pass
    return {"version": version, "commit": git_commit()}


# What goes into the game binary (CMakeLists.txt, src/, game/, third_party/) plus the two scripts that choose compiler
# flags. Docs, tests, the launcher, the other tools, README files and git data are not in it: changing them never
# makes the game out of date. src/android and src/ios belong to the phone builds only (the desktop game does not
# compile them; the Android pack has its own record, tools/android.py).
RACES_SOURCE = "examples/mods/multiplayer-race"  # the example mod that is built into the game (CMakeLists.txt, race_data.cpp)
MODES_SOURCE = "modes"  # the other multiplayer modes and what they share, the same way (modes_data.cpp)
GAME_INPUT_PATHS = ["CMakeLists.txt", "VERSION", "src", "game", "third_party", "tools/build.py", "tools/toolchain.py", RACES_SOURCE, MODES_SOURCE]
GAME_INPUT_SKIP_DIRS = ("src/android", "src/ios")
_INPUT_SKIP_NAMES = {"__pycache__", ".git", ".DS_Store"}
_INPUT_SKIP_EXT = (".md", ".pyc", ".orig", ".rej")


def game_input_files(root=None):
    """The files game_inputs_hash() covers: relative paths with '/', sorted."""
    root = root or ROOT
    out = []
    for rel in GAME_INPUT_PATHS:
        path = os.path.join(root, rel)
        if os.path.isfile(path):
            out.append(rel)
            continue
        for d, dirs, names in os.walk(path):
            drel = os.path.relpath(d, root).replace(os.sep, "/")
            dirs[:] = [x for x in dirs if x not in _INPUT_SKIP_NAMES and (drel + "/" + x) not in GAME_INPUT_SKIP_DIRS]
            for n in names:
                if n in _INPUT_SKIP_NAMES or n.lower().endswith(_INPUT_SKIP_EXT) or n in ("LICENSE", "README"):
                    continue
                out.append(drel + "/" + n)
    return sorted(out)


def game_inputs_hash(root=None, cache=True):
    """sha256 over the sorted relative paths and contents (line endings normalised) of game_input_files(): the
    identity of what the game is built from, the same in a clone and in a tarball. Each file's digest is cached in
    build/inputs_hash_<folder>.json by (mtime, size), so a warm call only stats the files."""
    import hashlib
    root = root or ROOT
    cache_path = os.path.join(BUILD, "inputs_hash_%s.json" % hashlib.sha1(os.path.abspath(root).encode()).hexdigest()[:8])
    old = {}
    if cache:
        try:
            with open(cache_path, encoding="utf-8") as f:
                old = json.load(f)
        except (OSError, ValueError):
            old = {}
    if old.get("root") != os.path.abspath(root):
        old = {}
    entries, new, changed = old.get("files", {}), {}, False
    total = hashlib.sha256()
    for rel in game_input_files(root):
        path = os.path.join(root, rel)
        try:
            st = os.stat(path)
        except OSError:
            continue
        key = [st.st_mtime_ns, st.st_size]
        hit = entries.get(rel)
        if hit and hit[:2] == key:
            digest = hit[2]
        else:
            changed = True
            with open(path, "rb") as f:
                digest = hashlib.sha256(f.read().replace(b"\r\n", b"\n")).hexdigest()
        new[rel] = key + [digest]
        total.update(rel.encode() + b"\0" + digest.encode() + b"\n")
    if cache and (changed or len(new) != len(entries)):
        try:
            os.makedirs(BUILD, exist_ok=True)
            tmp = cache_path + ".%d.tmp" % os.getpid()
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump({"root": os.path.abspath(root), "files": new}, f)
            os.replace(tmp, cache_path)
        except OSError:
            pass
    return total.hexdigest()


def newest_game_input(root=None):
    """(mtime, relative path) of the newest file in game_input_files()."""
    root = root or ROOT
    newest, which = 0.0, ""
    for rel in game_input_files(root):
        try:
            t = os.path.getmtime(os.path.join(root, rel))
        except OSError:
            continue
        if t > newest:
            newest, which = t, rel
    return newest, which


def git_commit():
    git = os.path.join(ROOT, ".git")
    if os.path.isfile(git):  # a worktree: "gitdir: <path>"
        with open(git, encoding="utf-8") as f:
            git = f.read().partition(":")[2].strip()
    try:
        with open(os.path.join(git, "HEAD"), encoding="utf-8") as f:
            head = f.read().strip()
    except OSError:
        return ""
    if not head.startswith("ref:"):
        return head
    ref = head[4:].strip()
    common = git
    try:  # a worktree keeps its refs in the main repository (commondir)
        with open(os.path.join(git, "commondir"), encoding="utf-8") as f:
            common = os.path.normpath(os.path.join(git, f.read().strip()))
    except OSError:
        pass
    for base in (git, common):
        try:
            with open(os.path.join(base, ref), encoding="utf-8") as f:
                return f.read().strip()
        except OSError:
            pass
        try:
            with open(os.path.join(base, "packed-refs"), encoding="utf-8") as f:
                for line in f:
                    parts = line.split()
                    if len(parts) == 2 and parts[1] == ref:
                        return parts[0]
        except OSError:
            pass
    return ""


def test_window(env, visible=False):
    """Test runs are hidden by default (the user's choice, 2026-10-24): no window on the desktop, physical input
    ignored, driven through the control channel (tools/gamectl.py). Sound stays on (PS2X_AUDIO=1; the user mutes the
    game in Windows). visible=True: a run started by hand (run.py without --hidden), the player's own game in a
    window. SA_TEST_VISIBLE=1 only shows a test run's window (the Mac's test runs, the user's choice): the run is
    still a test - the player's sa.ini is never rewritten (SA_KEEP_SETTINGS) and the timing is pinned as below.
    Before 2026-11-14 a shown test run was treated as a run by hand: controls_check's volume levels, bindings and
    "Reset all settings" landed in the player's sa.ini, and the checks ran at the player's frame rate."""
    if visible:
        env.pop("PS2X_HIDDEN", None)
        # players start in full screen (2026-11-13); a shown test run stays a window at its own size
        env.setdefault("SA_FULLSCREEN", "0")
        return env
    if os.environ.get("SA_TEST_VISIBLE") == "1":
        env.pop("PS2X_HIDDEN", None)
        env.setdefault("SA_FULLSCREEN", "0")
        env["SA_KEEP_SETTINGS"] = "1"  # settings changed by the test last for this run only, as in a hidden run
    else:
        env["PS2X_HIDDEN"] = "1"
    env.setdefault("PS2X_AUDIO", "1")
    # the timing the regression baselines and checks were made with: original, 30 fps. Players' default is 60 with
    # frame-rate independent timing (2026-10-30); a test that wants another sets SA_TIMING / SA_FPS itself, and one
    # that tests the setting (controls_check: the presets) passes SA_TIMING="" - set, so not pinned, and empty, so
    # the game ignores it and the setting stays unlocked
    env.setdefault("SA_TIMING", "0")
    env.setdefault("SA_FPS", "30")
    return env


def tail(path, lines=20):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return "".join(f.readlines()[-lines:])
    except OSError:
        return ""


def read_png(path):
    """An 8-bit RGB / RGBA PNG (the game's screenshots) without Pillow: (width, height, rows of RGB bytes)."""
    import struct
    import zlib
    import pngio
    data = open(path, "rb").read()
    idat, width, height, colour = b"", 0, 0, 2
    for kind, chunk in pngio.chunks(data):
        if kind == b"IHDR":
            width, height, _, colour = struct.unpack(">IIBB", chunk[:10])
        elif kind == b"IDAT":
            idat += chunk
    raw = zlib.decompress(idat)
    bpp = 4 if colour == 6 else 3
    stride = width * bpp
    rows, prev, i = [], bytearray(stride), 0
    for _ in range(height):
        kind, line = raw[i], bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        pngio.unfilter_row(kind, line, prev, bpp)
        rows.append(bytes(line) if bpp == 3 else bytes(v for k, v in enumerate(line) if k % 4 != 3))
        prev = line
    return width, height, rows


# ---- progress ---------------------------------------------------------------------------------------------------
def _duration(seconds):
    seconds = int(seconds)
    return "%dh%02dm" % (seconds // 3600, seconds // 60 % 60) if seconds >= 3600 else "%dm%02ds" % (seconds // 60, seconds % 60)


class Progress:
    """One status line for a long step: `[build] 1234/10512 11%  3m12s, ~24m left  compiling`.

    On a terminal the line is redrawn in place every second (a timer keeps it moving while the tool is quiet, e.g.
    a ThinLTO link); when stdout is a pipe or a file it prints a line at every 5% and at least once a minute.
    Steps without a count (CMake configure, the recompiler) show the elapsed time only. Use as a context manager.
    """

    def __init__(self, label):
        self.label = label
        self.done = self.total = 0
        self.note = ""
        self.start = time.time()
        self.tty = sys.stdout.isatty()
        self.lock = threading.Lock()
        self.shown = ""  # what the in-place line holds (a terminal)
        self.last_print = self.start
        self.last_pct = -5
        self.stop = threading.Event()
        self.timer = threading.Thread(target=self._tick, daemon=True)
        self.poll = None  # called every second from the timer (cmake_build: has the game's link started?)
        self.step_eta = True  # False: the note says what is left (a link); Ninja's count says nothing about it
        self.events = True  # False: someone else sends the launcher's progress events (the link's own)
        self.moved = self.start  # when the step count last changed

    def __enter__(self):
        self.timer.start()
        return self

    def __exit__(self, kind, value, trace):
        self.stop.set()
        self.timer.join()
        with self.lock:
            self._clear()

    def _text(self):
        elapsed = time.time() - self.start
        if self.total:
            text = "%s %d/%d %d%%  %s" % (self.label, self.done, self.total, 100 * self.done // self.total, _duration(elapsed))
            if 0 < self.done < self.total and elapsed > 10 and self.step_eta:
                if time.time() - self.moved > 45:  # steps done vs left is wrong while one big file compiles
                    text += ", on one large file for %s" % _duration(time.time() - self.moved)
                else:
                    text += ", ~%s left" % _duration(elapsed * (self.total - self.done) / self.done)
        else:
            text = "%s %s" % (self.label, _duration(elapsed))
        return text + ("  " + self.note if self.note else "")

    def _clear(self):
        if self.tty and self.shown:
            sys.stdout.write("\r" + " " * len(self.shown) + "\r")
            sys.stdout.flush()
            self.shown = ""

    def _draw(self, force=False):
        now = time.time()
        if self.tty:
            text = self._text()
            width = shutil.get_terminal_size((120, 20)).columns - 1
            text = text[:width]
            sys.stdout.write("\r" + text + " " * max(0, len(self.shown) - len(text)))
            sys.stdout.flush()
            self.shown = text
            return
        pct = 100 * self.done // self.total if self.total else -1
        if force or pct >= self.last_pct + 5 or now - self.last_print >= 60:
            print(self._text())
            self.last_print = now
            if pct >= 0:
                self.last_pct = pct - pct % 5

    def _tick(self):
        while not self.stop.wait(1.0):
            if self.poll:
                self.poll()
            with self.lock:
                self._draw()

    def update(self, done=None, total=None, note=None):
        with self.lock:
            if done is not None:
                if done != self.done:
                    self.moved = time.time()
                self.done = done
            if total is not None:
                self.total = total
            if note is not None:
                self.note = note
            self._draw()
            self._event()

    def _event(self):
        """A progress event for the launcher, at most 4 a second (Ninja steps come by the hundred)."""
        now = time.time()
        if not json_progress() or not self.events or (now - getattr(self, "_last_event", 0) < 0.25 and self.done < self.total):
            return
        self._last_event = now
        elapsed = now - self.start
        eta = int(elapsed * (self.total - self.done) / self.done) if 0 < self.done < self.total and elapsed > 10 and now - self.moved <= 45 else None
        event(progress=self.done, total=self.total, eta=eta, note=self.note)

    def message(self, text):
        """A line printed above the status line (errors, link steps)."""
        with self.lock:
            self._clear()
            print(text, end="" if text.endswith("\n") else "\n")
            self._draw()

    def summary(self):
        return "%s %s" % (self.label, _duration(time.time() - self.start)) + (" (%d steps)" % self.total if self.total else "")


def run_with_progress(cmd, log, label, cwd=ROOT, env=None):
    """Runs `cmd` with its output to `log` under an elapsed-time line; returns the exit code. A failure ends the log
    with how the program ended (describe_exit): a crash leaves nothing else there."""
    cmd = resolve(cmd, env)
    os.makedirs(os.path.dirname(os.path.abspath(log)), exist_ok=True)  # a fresh checkout has no build/ yet
    with open(log, "w", encoding="utf-8") as f, Progress(label) as progress:
        try:
            code = subprocess.run(cmd, cwd=cwd, env=env, stdout=f, stderr=subprocess.STDOUT).returncode
        except OSError as e:
            fail("could not start %s: %s" % (cmd[0], e), "no_cmake" if _is_cmake(cmd) else "error")
        if code != 0:
            f.write("\n[%s] %s ended after %s: %s\n" % (os.path.basename(sys.argv[0]) or "tools",
                                                       os.path.basename(cmd[0]), _duration(time.time() - progress.start),
                                                       describe_exit(code)))
    print(progress.summary())
    return code


# ---- the CPU ----------------------------------------------------------------------------------------------------
# The game and the recompiler are built for the CPU of the PC that builds them (PS2X_CPU, ReleaseMode.cmake): AVX2 by
# default (Haswell / Zen and newer: AVX2, FMA, BMI), AVX before that (Sandy / Ivy Bridge, AMD's Bulldozer family),
# SSE4 (SSE4.2 and POPCNT: x86-64-v2) for CPUs without AVX - first-generation Core i, and the Pentium / Celeron / Atom
# chips that lacked AVX until 2020. A binary built for a newer CPU dies on its first unknown instruction before it
# prints anything (a report from a Xeon E5-2687W, 2026-10-30: "recompiling fails in 1 second", empty log).
CPU_LEVELS = ("AVX2", "AVX", "SSE4", "ARM64")
CPU_TEXT = {"AVX2": "AVX2 (Haswell / Zen and newer)", "AVX": "AVX (Sandy Bridge class, no AVX2)",
            "SSE4": "SSE4.2 (no AVX)", "ARM64": "Apple Silicon (arm64)" if IS_MACOS else "64-bit ARM (ARMv8.0 and newer)"}


def linux_arm64():
    """A 64-bit ARM Linux (Raspberry Pi 4 / 5, ARM handhelds). A 32-bit system on a 64-bit kernel also says aarch64: its
    Python is a 32-bit one, and neither the tools nor the game run there."""
    return platform.system() == "Linux" and platform.machine().lower() in ("aarch64", "arm64") and sys.maxsize > 2 ** 32


def linux_triplet():
    """The name Debian and Ubuntu give this computer's library folders (/usr/lib/<triplet>), also the AppImage's sysroot."""
    return "aarch64-linux-gnu" if linux_arm64() else "x86_64-linux-gnu"


def cpu_features():
    """What this CPU and OS run: a set of "sse4.2", "avx", "avx2" (AVX2 also means FMA and BMI2 here), or None when
    it can't be told (not x86-64, or a Windows that doesn't know the feature flags)."""
    machine = platform.machine().lower()
    if machine not in ("amd64", "x86_64", "x64"):
        return None
    if IS_WINDOWS:
        import ctypes
        present = ctypes.windll.kernel32.IsProcessorFeaturePresent
        # PF_SSSE3 36, PF_SSE4_1 37, PF_SSE4_2 38, PF_AVX 39, PF_AVX2 40 (they also say whether the OS saves the
        # AVX registers); a Windows from before they were added says no to all of them
        flags = {36: "ssse3", 37: "sse4.1", 38: "sse4.2", 39: "avx", 40: "avx2"}
        found = {name for pf, name in flags.items() if present(pf)}
        return found or None
    if IS_FREEBSD:
        return _freebsd_cpu_features()
    try:
        with open("/proc/cpuinfo", encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("flags"):
                    flags = set(line.partition(":")[2].split())
                    found = {n for n in ("sse4_2", "avx") if n in flags}
                    found = {n.replace("_", ".") for n in found}
                    if {"avx2", "fma", "bmi1", "bmi2"} <= flags:
                        found.add("avx2")
                    return found
    except OSError:
        pass
    return None


def _freebsd_cpu_features(path="/var/run/dmesg.boot"):
    """cpu_features from the boot messages' "Features...=0x...<A,B,C>" lines (no /proc/cpuinfo on FreeBSD)."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            lists = re.findall(r"^\s+[\w ]*Features\d?=0x[0-9a-f]+<([^>]*)>", f.read(), re.M)
    except OSError:
        return None
    flags = {name for names in lists for name in names.split(",")}
    if not flags:
        return None
    found = {name for flag, name in (("SSE4.2", "sse4.2"), ("AVX", "avx")) if flag in flags}
    if {"AVX2", "FMA", "BMI1", "BMI2"} <= flags:
        found.add("avx2")
    return found


def cpu_level():
    """The PS2X_CPU this PC builds for: "AVX2", "AVX" or "SSE4"; None for a CPU without SSE4.2 (not supported).
    SA_CPU=AVX2|AVX|SSE4 chooses (e.g. to build and test an older CPU's build on a newer one). When the features can't
    be read the default stays (AVX2)."""
    if IS_MACOS:  # Apple Silicon only (an Intel Mac: check_cpu stops)
        return "ARM64" if platform.machine().lower() in ("arm64", "aarch64") else None
    if not IS_WINDOWS and platform.machine().lower().startswith(("arm", "aarch64")):
        return "ARM64" if linux_arm64() else None  # (a 32-bit ARM system: check_cpu stops)
    forced = os.environ.get("SA_CPU", "").strip().upper()
    if forced:
        if forced not in CPU_LEVELS:
            fail("SA_CPU=%s: one of %s" % (forced, ", ".join(CPU_LEVELS)))
        return forced
    found = cpu_features()
    if found is None:
        return "AVX2"
    if "avx2" in found:
        return "AVX2"
    if "avx" in found:
        return "AVX"
    if "sse4.2" in found:
        return "SSE4"
    return None


def cpu_name():
    """The CPU's name for messages ("" when unknown)."""
    if IS_MACOS or IS_FREEBSD:
        key = "machdep.cpu.brand_string" if IS_MACOS else "hw.model"
        try:
            return subprocess.run(["sysctl", "-n", key], capture_output=True, text=True, errors="replace",
                                  timeout=10).stdout.strip()
        except (OSError, subprocess.SubprocessError):
            return ""
    if IS_WINDOWS:
        try:
            import winreg
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as key:
                return " ".join(str(winreg.QueryValueEx(key, "ProcessorNameString")[0]).split())
        except OSError:
            return ""
    try:
        with open("/proc/cpuinfo", encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("model name"):
                    return " ".join(line.partition(":")[2].split())
    except OSError:
        pass
    try:  # ARM's cpuinfo has no name; the board's is here ("Raspberry Pi 5 Model B Rev 1.0")
        with open("/proc/device-tree/model", encoding="utf-8", errors="replace") as f:
            return " ".join(f.read().replace("\0", " ").split())
    except OSError:
        return ""


def total_ram():
    """Physical RAM in bytes, 0 when unknown."""
    if IS_WINDOWS:
        import ctypes
        class MemoryStatus(ctypes.Structure):
            _fields_ = [("length", ctypes.c_uint32), ("load", ctypes.c_uint32), ("total", ctypes.c_uint64),
                        ("avail", ctypes.c_uint64), ("page_total", ctypes.c_uint64), ("page_avail", ctypes.c_uint64),
                        ("virt_total", ctypes.c_uint64), ("virt_avail", ctypes.c_uint64), ("ext", ctypes.c_uint64)]
        status = MemoryStatus()
        status.length = ctypes.sizeof(status)
        ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
        return status.total
    try:
        return os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES")
    except (ValueError, OSError, AttributeError):
        return 0


def cpu_unsupported_text():
    """Why this computer can't run the game (cpu_level() is None), for a message."""
    name = cpu_name() or "unknown"
    if platform.machine().lower().startswith(("arm", "aarch64")):
        return "this is a 32-bit ARM system (%s): the game needs a 64-bit one (on a Raspberry Pi, the 64-bit Raspberry Pi OS)" % name
    return "this PC's processor (%s) has no SSE4.2: the game needs a CPU from 2008 or later (Intel Core i / AMD Bulldozer or newer)" % name


def check_cpu():
    """The CPU level, or stop: a CPU without SSE4.2, or a 32-bit ARM system, can't run the game (code cpu_unsupported)."""
    level = cpu_level()
    if level is None and IS_MACOS:
        fail("this Mac's processor (%s) is an Intel one: the macOS build is for Apple Silicon only (M1 or newer)"
             % (cpu_name() or "unknown"), "cpu_unsupported")
    if level is None:
        fail(cpu_unsupported_text(), "cpu_unsupported")
    return level


def cached_value(build_dir, key):
    """A value from build_dir's CMakeCache.txt (None when absent)."""
    try:
        with open(os.path.join(build_dir, "CMakeCache.txt"), encoding="utf-8", errors="replace") as f:
            for line in f:
                k, sep, value = line.partition("=")
                if sep and k.split(":")[0] == key:
                    return value.strip()
    except OSError:
        pass
    return None


# ---- how a program ended ----------------------------------------------------------------------------------------
# Windows exit codes of a crash (NTSTATUS): the program had no chance to print anything, so the log is empty and the
# code is all there is.
CRASH_CODES = {
    0xC000001D: ("illegal instruction", "the program uses an instruction this CPU doesn't have: built for a newer CPU?"),
    0xC0000005: ("access violation", "the program crashed"),
    0xC0000135: ("a DLL was not found", "a library the program needs is missing (Visual C++ runtime?)"),
    0xC0000139: ("an entry point was not found", "a library the program needs is too old (update the Visual C++ runtime)"),
    0xC000007B: ("bad image", "a library the program loads is damaged or for another architecture"),
    0xC00000FD: ("stack overflow", "the program crashed"),
    0xC0000409: ("stack buffer overrun / fast fail", "the program stopped itself (abort or a failed check)"),
    0xC0000142: ("DLL initialisation failed", "a library could not start (often an antivirus or a missing runtime)"),
    0xC0000017: ("out of memory", "not enough memory"),
}


def on_android():
    """True in a program the Android app runs on the phone (the on-phone pack build): the app's environment has ANDROID_ROOT."""
    return "ANDROID_ROOT" in os.environ or hasattr(sys, "getandroidapilevel")


def describe_exit(code):
    """A line saying how a program ended: "exit code 1", or "exit code 0xC000001D (illegal instruction: ...)"."""
    if code is None:
        return "no exit code"
    if code < 0:  # POSIX: killed by a signal
        import signal
        try:
            name = signal.Signals(-code).name
        except ValueError:
            name = "signal %d" % -code
        hint = {"SIGILL": "this phone's processor lacks an instruction the program uses: update the app" if on_android()
                else "an instruction this CPU doesn't have: built for a newer CPU?", "SIGSEGV": "the program crashed",
                "SIGKILL": "killed (out of memory?)", "SIGABRT": "the program stopped itself"}.get(name, "")
        return "killed by %s%s" % (name, " (%s)" % hint if hint else "")
    status = code & 0xFFFFFFFF
    if status in CRASH_CODES:
        what, hint = CRASH_CODES[status]
        return "exit code 0x%08X (%s: %s)" % (status, what, hint)
    if status >= 0xC0000000:
        return "exit code 0x%08X (a crash)" % status
    return "exit code %d" % code


def exit_failure(code):
    """The launcher's name for a program's crash, or None for an ordinary failure."""
    status = (code or 0) & 0xFFFFFFFF
    if status == 0xC000001D or code == -4:  # STATUS_ILLEGAL_INSTRUCTION / SIGILL
        return "illegal_instruction"
    if status in (0xC0000135, 0xC0000139):
        return "missing_dll"
    return None


# ---- compiler environment ---------------------------------------------------------------------------------------
def _scoop_paths():
    home = os.path.expanduser("~")
    paths = [os.path.join(home, "scoop", "shims"), os.path.join(home, "scoop", "apps", "llvm", "current", "bin")]
    jdk = os.path.join(home, "scoop", "apps", "temurin21-jdk", "current")
    if os.path.isdir(jdk):
        paths.append(os.path.join(jdk, "bin"))
    return [p for p in paths if os.path.isdir(p)], jdk if os.path.isdir(jdk) else None


def _vs_root():
    vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Microsoft Visual Studio", "Installer",
                           "vswhere.exe")
    if not os.path.isfile(vswhere):
        fail("vswhere.exe not found: install Visual Studio 2022 or newer with the C++ workload", "no_vs")
    out = subprocess.run([vswhere, "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                          "-property", "installationPath"], capture_output=True, text=True, errors="replace").stdout.strip()
    if not out:
        fail("no Visual Studio with the C++ x64 toolset found", "no_cpp_tools")
    return out.splitlines()[0]


MIN_CLANG = 19  # PS2_GUEST_CC's preserve_none (ps2_guest_cc.h)


def clang_version(clang):
    """The major version of a clang binary, 0 when it doesn't run."""
    try:
        out = subprocess.run([clang, "--version"], capture_output=True, text=True, errors="replace", timeout=30).stdout
    except (OSError, subprocess.SubprocessError):
        return 0
    m = re.search(r"clang version (\d+)", out)
    return int(m.group(1)) if m else 0


# ---- the AppImage's toolchain (tools/package_appimage.py, docs/LINUX.md "AppImage") --------------------------------------
# A Linux computer without a compiler (the Steam Deck) builds the game with the tools the AppImage carries: clang, lld, a
# sysroot (glibc 2.35 and libstdc++ 12), CMake, Ninja, make, pkgconf, Python. AppRun puts them behind a link in the
# data home (SA_BUNDLED_TOOLS=<home>/appimage-tools) that always names the folder of the AppImage running now: the
# build trees record that link, never the folder the AppImage was unpacked or mounted in (it can change on every start),
# so a new place costs no rebuild. Without SA_BUNDLED_TOOLS nothing here is used. [sa]
BUNDLED_GCC = "12"


def bundled_tools():
    """The AppImage's tool folder (SA_BUNDLED_TOOLS) when it is there, else None. Linux only."""
    root = (os.environ.get("SA_BUNDLED_TOOLS") or "").strip()
    if root and platform.system() == "Linux" and os.path.isfile(os.path.join(root, "llvm", "bin", "clang")):
        return root
    return None


def bundled_flags(root):
    """The compiler's flags for the bundled sysroot: the C library and libstdc++ come from it (any computer's own headers
    are never looked at); -no-canonical-prefixes keeps the compiler's own folders (its headers, ld.lld) under the link."""
    sysroot = os.path.join(root, "sysroot")
    gcc = os.path.join(sysroot, "usr", "lib", "gcc", linux_triplet(), BUNDLED_GCC)
    return "--sysroot=%s --gcc-install-dir=%s -no-canonical-prefixes" % (sysroot, gcc)


def bundled_env(env, root):
    """`env` for the bundled tools: their folders first on PATH, pkg-config looking only into the sysroot, and nothing of the
    parent's library environment (Steam sets LD_LIBRARY_PATH / LD_PRELOAD for games; the tools find their libraries by RUNPATH)."""
    env["PATH"] = os.pathsep.join([os.path.join(root, d) for d in ("llvm/bin", "bin", "cmake/bin", "python/bin")]
                                  + [env.get("PATH", "")])
    sysroot = os.path.join(root, "sysroot")
    env["PKG_CONFIG_LIBDIR"] = os.pathsep.join([os.path.join(sysroot, "usr", "lib", linux_triplet(), "pkgconfig"),
                                                os.path.join(sysroot, "usr", "share", "pkgconfig")])
    env["PKG_CONFIG_SYSROOT_DIR"] = sysroot
    env.pop("PKG_CONFIG_PATH", None)
    for name in ("LD_LIBRARY_PATH", "LD_PRELOAD", "PYTHONHOME", "PYTHONPATH", "PYTHONSTARTUP"):
        env.pop(name, None)
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    return env


def bundled_defines(root):
    """CMake's side of the bundled toolchain (the game, the launcher and the shader tools): the compiler and archiver by
    their link paths, the sysroot's flags, and no RPATH - what is built finds the computer's own libraries and holds no
    path into the AppImage (a mount such as /tmp/.mount_xxx is gone at the next start)."""
    llvm = os.path.join(root, "llvm", "bin")
    flags = bundled_flags(root)
    defines = ["-DCMAKE_C_COMPILER=" + os.path.join(llvm, "clang"), "-DCMAKE_CXX_COMPILER=" + os.path.join(llvm, "clang++"),
               "-DCMAKE_AR=" + os.path.join(llvm, "llvm-ar"), "-DCMAKE_RANLIB=" + os.path.join(llvm, "llvm-ranlib"),
               "-DCMAKE_NM=" + os.path.join(llvm, "llvm-nm"), "-DCMAKE_OBJCOPY=" + os.path.join(llvm, "llvm-objcopy"),
               "-DCMAKE_STRIP=" + os.path.join(llvm, "llvm-strip"),
               # CMake asks the compiler for these and gets the real path of the mounted image (a folder that is gone later)
               "-DCMAKE_C_COMPILER_AR=" + os.path.join(llvm, "llvm-ar"), "-DCMAKE_CXX_COMPILER_AR=" + os.path.join(llvm, "llvm-ar"),
               "-DCMAKE_C_COMPILER_RANLIB=" + os.path.join(llvm, "llvm-ranlib"),
               "-DCMAKE_CXX_COMPILER_RANLIB=" + os.path.join(llvm, "llvm-ranlib"),
               "-DCMAKE_C_FLAGS=" + flags, "-DCMAKE_CXX_FLAGS=" + flags, "-DCMAKE_SKIP_RPATH=ON",
               "-DCMAKE_CXX_SCAN_FOR_MODULES=OFF",  # no C++ modules: the scan rules would hold clang's real resource-dir path
               "-DCMAKE_LINKER_TYPE=LLD",  # the bundled lld, never the computer's GNU ld (the launcher and the shader tools)
               "-DCMAKE_SYSROOT=" + os.path.join(root, "sysroot"), "-DCMAKE_FIND_ROOT_PATH=" + os.path.join(root, "sysroot"),
               "-DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER",
               # SDL takes the computer's liburing.h when the sysroot has none, then fails to compile it. The second define
               # replaces the path an earlier configure cached, which SDL still reads with SDL_LIBURING off.
               "-DSDL_LIBURING=OFF", "-DHAVE_LIBURING_H=OFF"]
    return defines


def bundled_sdl_hint(root):
    """The newer wayland-protocols the sysroot carries (the launcher's staging protocols)."""
    return os.path.join(root, "sysroot", "usr", "share", "wayland-protocols")


def _linux_llvm_bin(env):
    """The bin folder of the newest LLVM >= MIN_CLANG: /usr/lib/llvm-<N>/bin (Debian / Ubuntu),
    /usr/local/llvm<N>/bin (FreeBSD) or clang on PATH."""
    root = bundled_tools()
    if root:
        return os.path.join(root, "llvm", "bin")
    found = []
    for d in glob.glob("/usr/local/llvm*/bin") if IS_FREEBSD else glob.glob("/usr/lib/llvm-*/bin") + glob.glob("/usr/lib64/llvm*/bin"):
        clang = os.path.join(d, "clang")
        if os.path.isfile(clang):
            found.append((clang_version(clang), d))
    on_path = _which("clang", env)
    if on_path:
        found.append((clang_version(on_path), os.path.dirname(os.path.realpath(on_path))))
    found = [f for f in found if f[0] >= MIN_CLANG]
    return max(found)[1] if found else None


# Windows builds with llvm-mingw (github.com/mstorsjo/llvm-mingw), one zip with clang, lld, libc++,
# compiler-rt, llvm-windres and mingw-w64's Windows headers and import libraries (D3D11, DirectWrite, dbghelp...) - no
# Visual Studio. Pinned and SHA-256 checked (GitHub's asset digest), unpacked into
# build/build-tools the first time a build needs it; SA_LLVM_MINGW=<folder> takes another copy. The default since its
# ThinLTO build is as fast as clang-cl's (PERFORMANCE.md 29); SA_TOOLCHAIN=msvc keeps Visual Studio's for comparison.
LLVM_MINGW_DOWNLOADS = {
    "windows": ("https://github.com/mstorsjo/llvm-mingw/releases/download/20261020/llvm-mingw-20261020-ucrt-x86_64.zip",
                "fd5462b7f5d93b2ff981fcd3f9c7e427e47f3203c64ea91c27bcc444eebd74cd", "llvm-mingw-20261020-ucrt-x86_64"),
}


WINDOWS_TOOLCHAIN_DEFAULT = "mingw"  # llvm-mingw; "msvc": Visual Studio's clang-cl (PERFORMANCE.md 29)


def windows_toolchain():
    """The Windows compiler: "mingw" (llvm-mingw) or "msvc" (Visual Studio's clang-cl); SA_TOOLCHAIN chooses."""
    value = (os.environ.get("SA_TOOLCHAIN") or WINDOWS_TOOLCHAIN_DEFAULT).strip().lower()
    if value not in ("mingw", "msvc"):
        fail("SA_TOOLCHAIN=%s: mingw (llvm-mingw, the default) or msvc (Visual Studio)" % value, "bad_toolchain")
    return value


def _clang_probe(path):
    version = clang_version(path)
    return (version,) if version else None


def llvm_mingw_bin(download=True):
    """The bin folder of llvm-mingw: SA_LLVM_MINGW's (checked), else the one in build/build-tools, else (download=True)
    downloaded there. None when there is none and download=False (doctor: nothing is fetched)."""
    given = os.environ.get("SA_LLVM_MINGW")
    if given:
        clang = os.path.join(given, "bin", "clang.exe")
        version = clang_version(clang) if os.path.isfile(clang) else 0
        if version < MIN_CLANG:
            fail("SA_LLVM_MINGW=%s is not an llvm-mingw with clang %d or newer (%s)" % (
                given, MIN_CLANG, "clang %d" % version if version else "no bin\\clang.exe that runs"), "no_clang")
        return os.path.join(given, "bin")
    url, sha256, folder = LLVM_MINGW_DOWNLOADS["windows"]
    bin_dir = os.path.join(TOOLS_DIR, folder, "bin")
    if (_clang_probe(os.path.join(bin_dir, "clang.exe")) or (0,)) >= (MIN_CLANG,):
        return bin_dir
    if not download:
        return None
    clang = _download_tool("llvm-mingw", LLVM_MINGW_DOWNLOADS, _clang_probe, (MIN_CLANG,), ["clang"],
                           hint="unpack an llvm-mingw (github.com/mstorsjo/llvm-mingw, ucrt-x86_64) and set "
                                "SA_LLVM_MINGW to its folder", code="no_clang",
                           need="llvm-mingw (clang %d or newer)" % MIN_CLANG)
    print("[toolchain] llvm-mingw: " + os.path.dirname(os.path.dirname(clang)))
    return os.path.dirname(clang)


def build_env():
    """Environment for CMake / Ninja / the compiler."""
    env = dict(os.environ)
    if IS_MACOS:
        return env  # Apple's clang through xcrun (compiler_defines); Homebrew's LLVM is never taken
    if not IS_WINDOWS:
        root = bundled_tools()
        if root:
            return bundled_env(env, root)
        llvm = _linux_llvm_bin(env)
        if llvm:
            env["PATH"] = os.pathsep.join([llvm, env.get("PATH", "")])
        return env
    if windows_toolchain() == "mingw":
        # first on PATH, as Linux's LLVM: clang, ld.lld, llvm-profdata, llvm-windres are one version
        front, jdk = _scoop_paths()
        env["PATH"] = os.pathsep.join([llvm_mingw_bin()] + front + [env.get("PATH", "")])
        if jdk:
            env["JAVA_HOME"] = jdk
        return env
    cache = os.path.join(BUILD, "msvc_env.json")
    vs = _vs_root()
    loaded = None
    if os.path.isfile(cache):
        try:
            with open(cache, encoding="utf-8") as f:
                data = json.load(f)
            if data.get("vs") == vs:
                loaded = data["env"]
        except (OSError, ValueError, KeyError):
            loaded = None
    if loaded is None:
        vcvars = os.path.join(vs, "VC", "Auxiliary", "Build", "vcvars64.bat")
        # one string: CreateProcess passes it to cmd as written (cmd's own quoting rules, no list escaping)
        # /u: `set` writes UTF-16, so PATH and TEMP of a user named in any alphabet arrive whole
        result = subprocess.run(f'cmd /u /s /c ""{vcvars}" >nul 2>nul && set"', capture_output=True, encoding="utf-16-le", errors="replace")
        if result.returncode != 0:
            fail("vcvars64.bat failed", "vcvars_failed")
        loaded = {}
        for line in result.stdout.splitlines():
            key, sep, value = line.partition("=")
            if sep and key:
                loaded[key] = value
        os.makedirs(BUILD, exist_ok=True)
        with open(cache, "w", encoding="utf-8") as f:
            json.dump({"vs": vs, "env": loaded}, f)
        print(f"[toolchain] Visual Studio: {vs}")
    env = {k.upper(): v for k, v in loaded.items()}
    front, jdk = _scoop_paths()
    back = [os.path.join(vs, "Common7", "IDE", "CommonExtensions", "Microsoft", "CMake", p) for p in ("CMake\\bin", "Ninja")]
    env["PATH"] = os.pathsep.join(front + [env.get("PATH", "")] + [p for p in back if os.path.isdir(p)])
    if jdk:
        env["JAVA_HOME"] = jdk
    clang = _which("clang-cl", env)
    if not clang:
        fail('clang-cl not found: in the Visual Studio Installer, Modify, tick "C++ Clang tools for Windows"', "no_clang")
    if clang_version(clang) < MIN_CLANG:
        fail("clang-cl %d or newer needed (found %d at %s): update Visual Studio (Visual Studio Installer, Update)"
             % (MIN_CLANG, clang_version(clang), clang), "old_clang")
    return env


def _which(name, env):
    return shutil.which(name, path=env.get("PATH"))


def resolve(cmd, env):
    """`cmd` with a bare program name replaced by its full path: cmake is build_tools' choice, anything else is looked
    up on `env`'s PATH. On Windows a child's program is looked up on the PATH of this process, not the one passed as
    env= (CreateProcess): a cmake that only build_env's Visual Studio folders hold (Build Tools without a standalone
    CMake) was found by the checks and then failed to start with FileNotFoundError."""
    if env is None or os.path.dirname(cmd[0]):
        return cmd
    if cmd[0] == "cmake":
        return [build_tools(env)["cmake"]] + list(cmd[1:])
    found = _which(cmd[0], env)
    return [found] + list(cmd[1:]) if found else cmd


def _is_cmake(cmd):
    return os.path.splitext(os.path.basename(cmd[0]))[0].lower() == "cmake"


# ---- CMake and Ninja --------------------------------------------------------------------------------------------
# Players have CMake from anywhere - Visual Studio (each version bundles its own; VS 2019's 3.20 is too old), Kitware's
# installer (with or without "add to PATH"), winget, scoop, Chocolatey, pip, CLion, Qt, the Android SDK, MSYS2, a
# distribution's package - or not at all. build_tools() takes the first CMake >= MIN_CMAKE and Ninja >= MIN_NINJA that
# run, from env's PATH first and then from the places those leave them, and downloads the projects' own builds (pinned,
# SHA-256 checked) into build/build-tools when none will do. The build runs them by full path (resolve,
# compiler_defines' CMAKE_MAKE_PROGRAM), never by name. SA_CMAKE / SA_NINJA choose them by hand.
# cmake_minimum_required in CMakeLists.txt and launcher/. On Windows 3.23: CMAKE_IGNORE_PREFIX_PATH (foreign_prefixes) needs it
MIN_CMAKE = (3, 23) if IS_WINDOWS else (3, 21)
MIN_NINJA = (1, 10)
TOOLS_DIR = os.path.join(BUILD, "build-tools")
# platform: (url, sha256, the folder it is unpacked to). The versions the dev machine builds with (2026-10-31); the
# CMake hashes are Kitware's (cmake-4.4.5-SHA-256.txt), Ninja publishes none: hashed when pinned.
CMAKE_DOWNLOADS = {
    "windows": ("https://github.com/Kitware/CMake/releases/download/v4.4.5/cmake-4.4.5-windows-x86_64.zip",
                "326c826486d46a23cf9d5a1c9ee3a567d427bdd02c4a34071937a2a675cff004", "cmake-4.4.5-windows-x86_64"),
    "linux-x86_64": ("https://github.com/Kitware/CMake/releases/download/v4.4.5/cmake-4.4.5-linux-x86_64.tar.gz",
                     "ed85135c5a5135b45e50423cb406dea04ca3338da0b8ef3c9ede963559680be0", "cmake-4.4.5-linux-x86_64"),
    "linux-aarch64": ("https://github.com/Kitware/CMake/releases/download/v4.4.5/cmake-4.4.5-linux-aarch64.tar.gz",
                      "301d5063ab259577c1b57ce5490b1aab9ea5c56dc4c822f73499553dab94925f", "cmake-4.4.5-linux-aarch64"),
    # the program is in CMake.app/Contents/bin (TOOL_BIN_DIRS)
    "macos": ("https://github.com/Kitware/CMake/releases/download/v4.4.5/cmake-4.4.5-macos-universal.tar.gz",
              "679e77a96b9ef9484cc6c1445255fc4f84206b48a65420efbedf16bdab55fbff", "cmake-4.4.5-macos-universal"),
}
NINJA_DOWNLOADS = {
    "windows": ("https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip",
                "07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65", "ninja-1.13.2"),
    "linux-x86_64": ("https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-linux.zip",
                     "5749cbc4e668273514150a80e387a957f933c6ed3f5f11e03fb30955e2bbead6", "ninja-1.13.2"),
    "linux-aarch64": ("https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-linux-aarch64.zip",
                      "fd2cacc8050a7f12a16a2e48f9e06fca5c14fc4c2bee2babb67b58be17a607fc", "ninja-1.13.2"),
    "macos": ("https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-mac.zip",
              "c99048673aa765960a99cf10c6ddb9f1fad506099ff0a0e137ad8960a88f321b", "ninja-1.13.2"),
}
# where a downloaded tool's program is, inside its folder (macOS' CMake is an app bundle)
TOOL_BIN_DIRS = ("bin", os.path.join("CMake.app", "Contents", "bin"), "")
_PROBED = {}  # (tool, path) -> version tuple or None: each candidate runs once per process


def download_platform():
    """The key of CMAKE_DOWNLOADS / NINJA_DOWNLOADS for this machine, None when there is no build for it. Windows
    always takes the x64 builds (Windows on Arm runs them emulated)."""
    if IS_WINDOWS:
        return "windows"
    if IS_MACOS:
        return "macos"  # universal builds
    if platform.system() == "Linux":
        machine = platform.machine().lower()
        if machine in ("x86_64", "amd64"):
            return "linux-x86_64"
        if machine in ("aarch64", "arm64"):
            return "linux-aarch64"
    return None


def _posix_runtime(path):
    """An MSYS2 / Cygwin program (msys-2.0.dll / cygwin1.dll beside it): it takes POSIX paths, not a Windows build's."""
    folder = os.path.dirname(path)
    return IS_WINDOWS and any(os.path.isfile(os.path.join(folder, dll)) for dll in ("msys-2.0.dll", "cygwin1.dll"))


def _probe(tool, path, run):
    key = (tool, os.path.normcase(os.path.abspath(path)))
    if key not in _PROBED:
        _PROBED[key] = None
        if not _posix_runtime(path):
            try:
                _PROBED[key] = run(path)
            except (OSError, subprocess.SubprocessError, ValueError, KeyError, TypeError):
                pass
    return _PROBED[key]


def cmake_version(path):
    """(major, minor, patch) of a CMake that runs and makes Ninja builds, else None."""
    def run(path):
        caps = json.loads(subprocess.run([path, "-E", "capabilities"], capture_output=True, text=True, errors="replace",
                                         timeout=60).stdout)
        if not any(g.get("name") == "Ninja" for g in caps.get("generators", [])):
            return None
        v = caps["version"]
        return int(v["major"]), int(v["minor"]), int(v["patch"])
    return _probe("cmake", path, run)


def ninja_version(path):
    """(major, minor, patch) of a Ninja that runs, else None."""
    def run(path):
        out = subprocess.run([path, "--version"], capture_output=True, text=True, errors="replace", timeout=60).stdout
        m = re.match(r"(\d+)\.(\d+)(?:\.(\d+))?", out.strip())
        return (int(m.group(1)), int(m.group(2)), int(m.group(3) or 0)) if m else None
    return _probe("ninja", path, run)


def _numbers(path):
    return [int(n) for n in re.findall(r"\d+", path)]


def _newest(pattern):
    """The folders matching `pattern`, the highest version number first."""
    return sorted(glob.glob(pattern), key=_numbers, reverse=True)


def _visual_studios():
    """Every Visual Studio / Build Tools folder: vswhere's (any product, prereleases, custom places) and the default
    places (when the installer's vswhere is gone)."""
    found = []
    vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Microsoft Visual Studio",
                           "Installer", "vswhere.exe")
    if os.path.isfile(vswhere):
        try:
            out = subprocess.run([vswhere, "-all", "-products", "*", "-prerelease", "-property", "installationPath"],
                                 capture_output=True, text=True, errors="replace", timeout=60).stdout
            found += [line.strip() for line in out.splitlines() if line.strip()]
        except (OSError, subprocess.SubprocessError):
            pass
    for var in ("ProgramW6432", "ProgramFiles", "ProgramFiles(x86)"):
        if os.environ.get(var):
            found += _newest(os.path.join(os.environ[var], "Microsoft Visual Studio", "*", "*"))
    return found


def _tool_dirs(env):
    """Where CMake and Ninja may be, in order: env's PATH (what the player chose comes first), then the places
    installers leave them without (always) adding them to PATH, pip's, and last build_tools' own downloads."""
    home = os.path.expanduser("~")
    local, roaming = os.environ.get("LOCALAPPDATA", ""), os.environ.get("APPDATA", "")
    dirs = [p.strip().strip('"') for p in env.get("PATH", "").split(os.pathsep)]
    if IS_WINDOWS:
        for vs in _visual_studios():
            bundled = os.path.join(vs, "Common7", "IDE", "CommonExtensions", "Microsoft", "CMake")
            dirs += [os.path.join(bundled, "CMake", "bin"), os.path.join(bundled, "Ninja")]
        clions = []
        for var in ("ProgramW6432", "ProgramFiles", "ProgramFiles(x86)"):
            if os.environ.get(var):
                dirs.append(os.path.join(os.environ[var], "CMake", "bin"))  # Kitware's installer, winget's
                clions += _newest(os.path.join(os.environ[var], "JetBrains", "CLion*"))
        dirs += [os.path.join(local, "Programs", "CMake", "bin"), os.path.join(local, "Microsoft", "WinGet", "Links")]
        dirs += _newest(os.path.join(local, "Microsoft", "WinGet", "Packages", "*CMake*", "*", "bin"))
        dirs += _newest(os.path.join(local, "Microsoft", "WinGet", "Packages", "Ninja-build.Ninja*"))
        dirs.append(os.path.join(os.environ.get("ChocolateyInstall") or r"C:\ProgramData\chocolatey", "bin"))
        dirs.append(os.path.join(os.environ.get("SCOOP") or os.path.join(home, "scoop"), "shims"))
        clions += _newest(os.path.join(local, "Programs", "CLion*"))
        clions += _newest(os.path.join(local, "JetBrains", "Toolbox", "apps", "CLion", "*", "*"))
        for clion in clions:
            dirs += [os.path.join(clion, "bin", "cmake", "win", "x64", "bin"), os.path.join(clion, "bin", "ninja", "win", "x64")]
        dirs += [r"C:\Qt\Tools\CMake_64\bin", r"C:\Qt\Tools\Ninja"]
        dirs += _newest(os.path.join(local, "Android", "Sdk", "cmake", "*", "bin"))
        dirs += [os.path.join(r"C:\msys64", env_name, "bin") for env_name in ("ucrt64", "clang64", "mingw64")]
        dirs += _newest(os.path.join(local, "Programs", "Python", "Python3*", "Scripts"))  # pip's cmake / ninja
        dirs += _newest(os.path.join(roaming, "Python", "Python3*", "Scripts"))
    elif IS_MACOS:
        dirs += ["/opt/homebrew/bin", "/usr/local/bin", "/Applications/CMake.app/Contents/bin",
                 os.path.join(home, "Applications", "CMake.app", "Contents", "bin")]
    else:
        dirs += ["/usr/local/bin", "/usr/bin", "/snap/bin", os.path.join(home, ".local", "bin")]
        dirs += _newest("/opt/cmake*/bin") + _newest(os.path.join(home, "Android", "Sdk", "cmake", "*", "bin"))
        dirs += _newest(os.path.join(home, ".local", "share", "JetBrains", "Toolbox", "apps", "clion*", "bin", "cmake",
                                     "linux", "*", "bin"))
        dirs += _newest(os.path.join(home, ".local", "share", "JetBrains", "Toolbox", "apps", "clion*", "bin", "ninja",
                                     "linux", "*"))
    import sysconfig
    for scheme in (None, os.name + "_user"):  # pip's cmake / ninja packages for this Python
        try:
            dirs.append(sysconfig.get_path("scripts", scheme) if scheme else sysconfig.get_path("scripts"))
        except KeyError:
            pass
    key = download_platform()
    for downloads in (CMAKE_DOWNLOADS, NINJA_DOWNLOADS):
        if key in downloads:
            dirs += [os.path.join(TOOLS_DIR, downloads[key][2], sub) for sub in TOOL_BIN_DIRS]
    unique, seen = [], set()
    for d in dirs:
        norm = os.path.normcase(os.path.abspath(d)) if d else ""
        if norm and norm not in seen and os.path.isdir(d):
            seen.add(norm)
            unique.append(d)
    return unique


def _find_tool(names, probe, minimum, dirs):
    """(path, version, [(path, version) skipped]) of the first program called one of `names` in `dirs` that runs and
    is at least `minimum`."""
    skipped = []
    for d in dirs:
        for name in names:
            path = shutil.which(name, path=d)
            if not path:
                continue
            version = probe(path)
            if version and version >= minimum:
                return path, version, skipped
            skipped.append((path, version))
    return None, None, skipped


def _version_text(version):
    return ".".join(str(n) for n in version)


CMAKE_HINT = "install it (https://cmake.org/download, or your system's cmake / ninja package)"


def long_path(path):
    """Windows: `path` as an extended-length path (\\\\?\\C:\\..., \\\\?\\UNC\\server\\...), which file calls take past
    the 260-character MAX_PATH whatever the LongPathsEnabled policy says. Elsewhere `path` itself."""
    if not IS_WINDOWS:
        return path
    path = os.path.abspath(path)
    if path.startswith("\\\\?\\"):
        return path
    return "\\\\?\\UNC\\" + path[2:] if path.startswith("\\\\") else "\\\\?\\" + path


def _sha256_file(path):
    import filehash
    return filehash.file_hash(path)


def _download_archive(title, url, sha256, archive, need, hint, code):
    """url -> archive, SHA-256 checked. Fails with the launcher's code; the text names the Manual setup page so a
    blocked download (antivirus, proxy, certificate) has a way out that needs no network."""
    import hashlib
    import http.client
    import fetch_url
    print("[toolchain] no %s found: downloading %s" % (need, url))
    manual = ("; if an antivirus or proxy blocks it, download %s in a browser and put it in %s (launcher: Manual setup, "
              "docs/OFFLINE_SETUP.md)" % (url.rsplit("/", 1)[1], TOOLS_DIR))
    try:
        os.makedirs(TOOLS_DIR, exist_ok=True)
        digest = hashlib.sha256()
        with fetch_url.open_url(url) as r, open(archive + ".part", "wb") as f, \
                Progress("[toolchain] " + title) as progress:
            total = int(r.headers.get("Content-Length") or 0)
            done = 0
            while True:
                block = r.read(1 << 20)
                if not block:
                    break
                f.write(block)
                digest.update(block)
                done += len(block)
                progress.update(done >> 20, total >> 20, "MB")
    except (OSError, http.client.HTTPException) as e:
        fail("%s not found, and downloading it failed (%s). Check the internet connection, or %s%s" % (need, e, hint, manual),
             "download_failed" if code != "no_cmake" else code)
    if digest.hexdigest() != sha256:
        os.remove(archive + ".part")
        fail("the %s download is not the file it should be (SHA-256 %s, expected %s): try again; a proxy or antivirus "
             "may have changed it%s" % (title, digest.hexdigest(), sha256, manual), "download_failed")
    os.replace(archive + ".part", archive)


def _download_tool(title, downloads, probe, minimum, names, hint=CMAKE_HINT, code="no_cmake", need=None):
    """Unpacks this platform's build from `downloads` into TOOLS_DIR (once) and returns its program; fails (`code`,
    with `hint` on what to do instead) when there is none for this machine or it can't be fetched."""
    import tarfile
    import zipfile
    key = download_platform()
    need = need or "%s %s or newer" % (title, _version_text(minimum))
    if key not in downloads:
        fail("%s not found and there is no build of it to download for this machine: %s" % (need, hint), code)
    url, sha256, folder = downloads[key]
    target = os.path.join(TOOLS_DIR, folder)
    archive = os.path.join(TOOLS_DIR, url.rsplit("/", 1)[1])
    unpacked = target + ".unpack"
    import bundled  # what the package carries (tools/bundled.py); a clone carries nothing
    item = bundled.tool_item(url)
    if item:
        stage("unpack_" + title.lower(), "Unpacking " + title)
        print("[toolchain] %s: unpacking the package's copy (bundled/%s.tar.xz)" % (title, item["id"]))
        os.makedirs(TOOLS_DIR, exist_ok=True)
        if bundled.unpack_tool(item, long_path(target)):
            path = _tool_program(target, names, probe, minimum)
            if path:
                return path
    packaged = bundled.file_item(url.rsplit("/", 1)[1], sha256)
    if packaged:
        archive = packaged
        stage("unpack_" + title.lower(), "Unpacking " + title)
    else:
        stage("download_" + title.lower(), "Downloading " + title)
    # [sa] OFFLINE: the archive was saved here by hand (the launcher's Manual setup page, docs/OFFLINE_SETUP.md): used when its
    # SHA-256 is the pinned one, no network at all. A file that does not match is left alone and the download below runs.
    if os.path.isfile(archive) and _sha256_file(archive) == sha256:
        print("[toolchain] %s: using %s (SHA-256 checked)" % (title, archive))
    else:
        if os.path.isfile(archive):
            print("[toolchain] %s: %s is not the pinned file (SHA-256 differs): ignored" % (title, archive))
        _download_archive(title, url, sha256, archive, need, hint, code)
    # unpacked into <folder>.unpack\<folder>\...: llvm-mingw's deepest files then pass Windows' 260-character limit
    # below a folder longer than ~86 characters (Quiver's are 105) and the build stopped at a FileNotFoundError with
    # nothing in its logs (issue 69). The \\?\ form has no such limit; the unpacked tree's own paths are shorter.
    unpacked, target = long_path(unpacked), long_path(target)
    shutil.rmtree(unpacked, ignore_errors=True)
    if archive.endswith(".zip"):
        with zipfile.ZipFile(archive) as z:
            z.extractall(unpacked)
    else:
        with tarfile.open(archive) as t:
            if hasattr(tarfile, "data_filter"):
                t.extractall(unpacked, filter="data")  # py-ok: behind hasattr
            else:
                t.extractall(unpacked)
    if not packaged:
        os.remove(archive)
    inner = os.listdir(unpacked)  # CMake's archives hold one folder, Ninja's the program alone
    shutil.rmtree(target, ignore_errors=True)
    source = os.path.join(unpacked, inner[0]) if len(inner) == 1 and os.path.isdir(os.path.join(unpacked, inner[0])) \
        else unpacked
    for attempt in range(6):  # programs just written can be held open for a moment (a virus scanner)
        try:
            os.replace(source, target)
            break
        except PermissionError:
            time.sleep(0.5 * (attempt + 1))
    else:
        shutil.copytree(source, target)
    shutil.rmtree(unpacked, ignore_errors=True)
    # the plain form again: the program goes on PATH and into CMake
    path = _tool_program(os.path.join(TOOLS_DIR, folder), names, probe, minimum)
    if not path:
        fail("the downloaded %s (%s) does not run" % (title, os.path.join(TOOLS_DIR, folder)), code)
    return path


def _tool_program(target, names, probe, minimum):
    """The program of a tool unpacked into `target` that runs and is new enough, None when there is none."""
    for d in [os.path.join(target, sub) for sub in TOOL_BIN_DIRS]:
        for name in names:
            path = os.path.join(d, exe(name))
            if os.path.isfile(path):
                if not IS_WINDOWS:
                    os.chmod(path, 0o755)  # zip keeps no file modes
                if (probe(path) or ()) >= minimum:
                    return path
    return None


def build_tools(env, download=True):
    """The CMake and Ninja the build runs, {"cmake": path, "ninja": path, "cmake_version": (...), ...}: SA_CMAKE /
    SA_NINJA when set (checked), else the first good one _tool_dirs holds, else (download=True) a download. Also kept
    in env's SA_CMAKE / SA_NINJA, so later calls and child tools take the same. With download=False a missing one is
    None (doctor, --check-deps: nothing is fetched)."""
    found = {}
    for tool, title, names, probe, minimum, downloads in (
            ("cmake", "CMake", ["cmake"], cmake_version, MIN_CMAKE, CMAKE_DOWNLOADS),
            ("ninja", "Ninja", ["ninja", "ninja-build"], ninja_version, MIN_NINJA, NINJA_DOWNLOADS)):
        var = "SA_" + tool.upper()
        given = env.get(var)
        if given:
            version = probe(given) if os.path.isfile(given) else None
            if not version or version < minimum:
                fail("%s=%s is not a %s %s or newer that runs (%s)" % (var, given, title, _version_text(minimum),
                     "version " + _version_text(version) if version else "not found or doesn't start"), "no_cmake")
            found[tool], found[tool + "_version"] = given, version
            continue
        path, version, skipped = _find_tool(names, probe, minimum, _tool_dirs(env))
        if not download:  # a check (doctor --json, --check-deps): silent, nothing kept
            found[tool], found[tool + "_version"] = path, version
            continue
        for old, old_version in skipped:
            print("[toolchain] skipped %s %s: %s" % (title, old, "version %s, %s needed" % (
                _version_text(old_version), _version_text(minimum)) if old_version else "doesn't run"))
        if not path:
            path = _download_tool(title, downloads, probe, minimum, names)
            version = probe(path)
        print("[toolchain] %s %s: %s" % (title, _version_text(version), path))
        env[var] = path
        found[tool], found[tool + "_version"] = path, version
    return found


def stale_tools(build_dir):
    """True when the CMake or Ninja a build tree was set up with is gone (uninstalled, Visual Studio moved, another
    build folder): it can neither build nor set itself up again, so it is configured afresh with today's."""
    try:
        with open(os.path.join(build_dir, "CMakeCache.txt"), encoding="utf-8", errors="replace") as f:
            for line in f:
                key, sep, value = line.partition("=")
                if sep and key.split(":")[0] in ("CMAKE_COMMAND", "CMAKE_MAKE_PROGRAM") and value.strip():
                    if not os.path.isfile(value.strip()):
                        return True
    except OSError:
        pass
    return False


# ---- file dates -------------------------------------------------------------------------------------------------
# Files dated after the clock (a zip extracted in a time zone behind the packager's - zip times carry no zone - or a
# clock set back) are newer than anything a build writes: Ninja re-runs CMake for ever ("manifest 'build.ninja' still
# dirty after 100 tries") and doctor.py sees newer sources than the game after every build. The build sets them to now.
FUTURE_SLACK = 60  # seconds: a file written a moment ago on a drive with its own clock (network, FAT) is no problem
_NO_DATE_CHECK = {".git", "build", "generated", "generated-sa", "python", "bundled"}  # ours (written by this machine), or no build input


def future_files(root=ROOT):
    """[(path, seconds ahead)] for the files under `root` dated after now (build folder, generated/, .git and the
    bundled Python not looked at)."""
    now = time.time()
    skip = {os.path.normcase(os.path.abspath(BUILD))}
    found, todo = [], [root]
    while todo:
        try:
            entries = list(os.scandir(todo.pop()))
        except OSError:
            continue
        for e in entries:
            try:
                if e.is_dir(follow_symlinks=False):
                    if not (e.name in _NO_DATE_CHECK and os.path.dirname(e.path) == root) and \
                            os.path.normcase(e.path) not in skip:
                        todo.append(e.path)
                elif e.is_file(follow_symlinks=False):
                    t = e.stat().st_mtime
                    if t > now + FUTURE_SLACK:
                        found.append((e.path, t - now))
            except OSError:
                continue
    return found


def fix_future_files(root=ROOT):
    """Sets the files future_files finds to now, with one line saying so. The number of files that stay in the
    future (could not be changed)."""
    found = future_files(root)
    if not found:
        return 0
    left = 0
    for path, _ in found:
        try:
            os.utime(path, None)
        except OSError:
            left += 1
    path, ahead = max(found, key=lambda f: f[1])
    print("[build] %d %s dated in the future (up to %s ahead, %s): set to now. A zip extracted in a time zone "
          "behind the one it was made in does this; so does a clock set back"
          % (len(found), "file was" if len(found) == 1 else "files were", _ahead(ahead), show(path)))
    if left:
        print("[build] %d of them could not be changed (read-only?): the build may loop - check the PC's clock" % left)
    return left


def _ahead(seconds):
    return "%.1f h" % (seconds / 3600) if seconds >= 3600 else "%d min" % max(1, seconds // 60)


# ---- CMake ------------------------------------------------------------------------------------------------------
def configure(env, force=False, build_dir=BUILD_DIR, defines=None, afresh=False):
    """CMake configure of `build_dir` (first time, when forced, or with `defines`: {"PS2X_LTO": "THIN", ...}). The
    CPU baseline follows this PC (cpu_level): a tree set up for another CPU - or from before PS2X_CPU, i.e. AVX2 - is
    configured again for this one, which rebuilds everything. A tree that was set up before and now fails is set up
    once more without its cache (`afresh`: straight away)."""
    import bundled
    kept = own_settings(build_dir, ROOT)
    if not drop_foreign_cache(build_dir, ROOT):
        kept = foreign_paths_dropped(build_dir, env)
        if kept is None:
            kept = drop_other_compiler(build_dir, env)
    if kept is not None:  # the cache went, and the caller passes only what it lacked
        defines = dict(kept, **(defines or {}))
    force = kept is not None or stale_tools(build_dir) or python_changed(build_dir) or bundled.outdated(build_dir, LIBS_DIR) or force
    if afresh:
        force, defines = True, dict(reset_cache(build_dir), **(defines or {}))

    def current(key):  # what the tree is set up with, or will be
        return (defines or {}).get(key) or cached_value(build_dir, key)
    level = check_cpu()
    configured = is_set_up(build_dir)
    old_cache = os.path.isfile(os.path.join(build_dir, "CMakeCache.txt"))  # a set-up stopped half way has one too
    cached = cached_value(build_dir, "PS2X_CPU") or "AVX2"  # CMakeLists.txt's default
    if not configured or cached != level:
        if configured and not afresh:
            print("[build] %s was built for %s CPUs; this PC's is %s: building it again for this one"
                  % (show(build_dir), CPU_TEXT.get(cached, cached), CPU_TEXT[level]))
        defines = dict(defines or {}, PS2X_CPU=level)
    # SA_SANITIZE=address: the host code built with AddressSanitizer (CMakeLists.txt; memory-bug hunting only, default
    # off). Use it with its own SA_BUILD_DIR (e.g. build/asan) so the played build is never instrumented. A tree that
    # was set up with it and is built without the variable is set back to a plain build.
    sanitize = os.environ.get("SA_SANITIZE", "").strip().lower()
    if sanitize not in ("", "address"):
        fail("SA_SANITIZE=%s: address (or empty: off)" % sanitize, "bad_sanitize")
    if sanitize != (current("SA_SANITIZE") or ""):
        defines = dict(defines or {}, SA_SANITIZE=sanitize)
    # SA_PARDRAW_BUILD=0: without the scratchpad per thread that Faster frames needs (CMakeLists.txt; on by default, phones never)
    pardraw = "OFF" if os.environ.get("SA_PARDRAW_BUILD", "").strip() == "0" else "ON"
    if pardraw != (current("SA_PARDRAW_BUILD") or "ON"):
        defines = dict(defines or {}, SA_PARDRAW_BUILD=pardraw)
    # SA_RHI_VULKAN=1 / 0: the Vulkan renderer built in / left out where it is not the default (Windows next to D3D11,
    # macOS through MoltenVK) to compare the backends (docs/BACKEND_PARITY.md); unset: the tree keeps what it has
    vulkan = {"1": "ON", "0": "OFF"}.get(os.environ.get("SA_RHI_VULKAN", "").strip())
    if vulkan and vulkan != cached_value(build_dir, "SA_RHI_VULKAN"):
        defines = dict(defines or {}, SA_RHI_VULKAN=vulkan)
    # [sa] SA_STREAMLINE=1 / 0: DLSS through NVIDIA Streamline built in / left out (Windows + Vulkan; the SDK from
    # `python tools/deps.py streamline`, docs/UPSCALING.md "DLSS"); unset: the tree keeps what it has (off by default)
    streamline = {"1": "ON", "0": "OFF"}.get(os.environ.get("SA_STREAMLINE", "").strip())
    if streamline and streamline != cached_value(build_dir, "SA_STREAMLINE"):
        defines = dict(defines or {}, SA_STREAMLINE=streamline)
    # SA_STREAMLINE_DIR: the unpacked SDK somewhere else than deps-nvidia/streamline (RecompLauncher: the player's data folder)
    sdk = os.environ.get("SA_STREAMLINE_DIR", "").strip()
    if sdk and os.path.normcase(os.path.abspath(sdk)) != os.path.normcase(os.path.abspath(cached_value(build_dir, "SA_STREAMLINE_DIR") or ".")):
        defines = dict(defines or {}, SA_STREAMLINE_DIR=os.path.abspath(sdk).replace(os.sep, "/"))
    if bundled_tools() and cached_value(build_dir, "SA_FFMPEG") != "bundled":  # the AppImage: FFmpeg built from its source
        defines = dict(defines or {}, SA_FFMPEG="bundled")
    if configured and not force and not defines:
        return
    cmd = ["cmake", "-S", ROOT, "-B", build_dir, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DPS2X_ENABLE_AGRESSIVE_LOGS=OFF"]
    cmd += ["-D%s=%s" % (k, v) for k, v in (defines or {}).items()]
    vulkan_on = (vulkan or current("SA_RHI_VULKAN") or "").upper() == "ON"
    cmd += compiler_defines(env) + ccache_defines() + deps_defines(vulkan=IS_WINDOWS and vulkan_on, build_dir=build_dir) + python_defines()
    if IS_MACOS or vulkan_on or bundled_tools():  # the Metal / Vulkan shaders' compilers (built once from pinned sources)
        import shader_tools
        cmd += shader_tools.cmake_defines(env)
    if os.path.normcase(os.path.abspath(build_dir)) == os.path.normcase(BUILD_DIR):
        cmd.append("-DSA_GAME_DIR=" + BUILD.replace(os.sep, "/"))  # sa.exe at the top of the build folder
    print("[build] configuring " + show(build_dir) + "".join(" %s=%s" % kv for kv in (defines or {}).items()))
    stage("configure", "Configuring the build (CMake)")
    log = os.path.join(BUILD, "configure.log")
    if run_with_progress(cmd, log, "[build] configure", env=env) != 0:
        show_failure(log)
        if old_cache and not afresh:
            print("[build] configuring " + show(build_dir) + " once more without its old CMake cache")
            return configure(env, True, build_dir, defines, afresh=True)
        fail("CMake configure failed (full log: %s)" % show(log), configure_failure(log), log)


def path_sign_message(source, build, windows=IS_WINDOWS):
    """A sign in a folder's name that no Windows build gets past, as a sentence for the player; "" when there is none. The game's
    link runs its steps inside a second cmd /C, which reads & and ^ of the build folder as its own (CMake writes that line; & and ^
    are allowed in a user name, and a short 8.3 name keeps them). CMake splits every path at a ;."""
    if not windows:
        return ""
    for path, signs, what, advice in (
            (build, "&^;", "data folder", "Choose another data folder in the launcher (Settings > Your data > Change folder), for example "
                                          "C:\\GTASA, or set SA_HOME=C:\\GTASA" if PATHS["mode"] != "legacy" else "Move the folder to a path without it"),
            (source, ";", "game's folder", "Move the folder to a path without it")):
        found = next((c for c in path if c in signs), "")
        if found:
            return "The %s has a %s in its path, and Windows' build tools stop at that sign: %s. %s" % (what, found, path, advice)
    return ""


def is_set_up(build_dir):
    """Did CMake finish with this tree? Stopped while it writes (the launcher closed during setup), it leaves a build.ninja without
    the rules that file names, and Ninja stops there until CMake runs again."""
    return all(os.path.isfile(os.path.join(build_dir, *name)) for name in (("CMakeCache.txt",), ("build.ninja",), ("CMakeFiles", "rules.ninja")))


def drop_foreign_cache(build_dir, source):
    """A build tree configured from another copy of the source (a build folder reused - tools/build_dir.py - or a
    moved source folder) makes CMake stop ("does not match the source used to generate cache"): its cache goes, and
    the tree is set up again (Ninja then rebuilds what changed). True when that happened."""
    cache = os.path.join(build_dir, "CMakeCache.txt")
    home = None
    try:
        with open(cache, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("CMAKE_HOME_DIRECTORY:"):
                    home = line.partition("=")[2].strip()
                    break
    except OSError:
        return False
    moved = drop_moved_downloads(build_dir)
    if not home or os.path.normcase(os.path.abspath(home)) == os.path.normcase(os.path.abspath(source)):
        if not moved:
            return False
        print("[build] %s was moved: setting it up again" % show(build_dir))
    else:
        print("[build] %s was set up from another source folder (%s): setting it up again" % (show(build_dir), home))
    drop_cache(build_dir)
    return True


def drop_moved_downloads(build_dir):
    """FetchContent's small projects (_deps/<name>-subbuild) keep a cache of their own, and CMake stops when it was made
    at another path (the source folder was renamed). Those caches go; the downloaded sources stay. The same for a library built from source inside
    the tree (FFmpeg). True when something went."""
    dropped = False
    for cache in glob.glob(os.path.join(glob.escape(build_dir), "_deps", "*-subbuild", "CMakeCache.txt")):
        here = os.path.dirname(cache)
        made = None
        with open(cache, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("CMAKE_CACHEFILE_DIR:"):
                    made = line.partition("=")[2].strip()
                    break
        if made and os.path.normcase(os.path.realpath(made)) != os.path.normcase(os.path.realpath(here)):
            drop_cache(here)
            dropped = True
    # ExternalProject's FFmpeg, built beside its source: its Makefile is one line, "include <source>/Makefile", which a new
    # configure keeps. Its build folder goes, with the marks of the steps after the download. (Windows: msys paths, not compared)
    for makefile in [] if IS_WINDOWS else glob.glob(os.path.join(glob.escape(build_dir), "ThirdParty", "*-prefix", "src", "*-build", "Makefile")):
        here = os.path.dirname(makefile)
        with open(makefile, encoding="utf-8", errors="replace") as f:
            made = re.match(r"include (/.*)/Makefile$", f.readline().rstrip("\n"))
        if made and os.path.realpath(made.group(1)) != os.path.realpath(here[:-len("-build")]):
            shutil.rmtree(here)
            os.makedirs(here)
            name = os.path.basename(here)[:-len("-build")]
            for step in ("configure", "build", "install", "done"):
                mark = os.path.join(here[:-len("-build")] + "-stamp", name + "-" + step)
                if os.path.exists(mark):
                    os.remove(mark)
            dropped = True
    return dropped


def drop_cache(build_dir):
    """The tree's CMake cache and CMakeFiles go, so it is set up anew; the objects stay."""
    os.remove(os.path.join(build_dir, "CMakeCache.txt"))
    shutil.rmtree(os.path.join(build_dir, "CMakeFiles"), ignore_errors=True)


def reset_cache(build_dir):
    """drop_cache for a set-up that failed. Returns the project's own settings the cache held, for the new set-up:
    build.py passes only what a cache lacks. PS2X_CPU is left out: configure() works it out again."""
    kept = own_settings(build_dir)
    try:
        drop_cache(build_dir)
    except OSError:
        pass
    return kept


def own_settings(build_dir, source=None, without=()):
    """The project's own settings in a tree's cache. `source`: where the source folder is now; paths of the one the tree
    was set up from are put right. Not what lies in a folder of `without` (the compiler that goes) or among the build tools:
    configure() names today's."""
    kept, home = {}, None
    try:
        with open(os.path.join(build_dir, "CMakeCache.txt"), encoding="utf-8", errors="replace") as f:
            for line in f:
                m = re.match(r"((?:SA_|VCS_|PS2X_LTO\b|PS2X_PGO\b)\w*):(?!INTERNAL|STATIC)\w+=(.*)", line.rstrip("\n"))
                if m:
                    kept[m.group(1)] = m.group(2)
                elif line.startswith("CMAKE_HOME_DIRECTORY:"):
                    home = line.partition("=")[2].strip()
    except OSError:
        return {}
    if source and home:
        now = source.replace(os.sep, "/")
        kept = {k: now + v[len(home):] if v == home or v.startswith(home + "/") else v for k, v in kept.items()}
    gone = tuple(p.replace("\\", "/").rstrip("/").lower() + "/" for p in without)

    def stays(value):
        parts = [part.strip().replace("\\", "/").lower() + "/" for part in value.split(";")]
        return not any(part.startswith(gone) or "/build-tools/" in part for part in parts)
    return {k: v for k, v in kept.items() if stays(v)}


def drop_other_compiler(build_dir, env):
    """Windows: a build tree set up with the other compiler (SA_TOOLCHAIN switched, or a newer llvm-mingw pinned) -
    CMake can't change the compiler of a tree, so its cache goes and the tree is set up again (a full rebuild).
    Returns the settings the tree had (own_settings) for the new set-up, None when the tree is kept."""
    cached = cached_value(build_dir, "CMAKE_CXX_COMPILER") if IS_WINDOWS else None
    if not cached:
        return None
    if windows_toolchain() == "msvc":
        same = os.path.splitext(os.path.basename(cached))[0].lower() == "clang-cl"
    else:
        want = _which("clang++", env)
        same = bool(want) and os.path.normcase(os.path.abspath(cached)) == os.path.normcase(os.path.abspath(want))
    if same:
        return None
    old = os.path.dirname(os.path.dirname(cached))  # its folder; "" for a bare name, and a drive says nothing
    kept = own_settings(build_dir, ROOT, [old] if len(old) > 3 else ())
    print("[build] %s was set up with another compiler (%s): setting it up again for %s - everything is rebuilt"
          % (show(build_dir), cached, "Visual Studio's clang-cl" if windows_toolchain() == "msvc" else "llvm-mingw"))
    drop_cache(build_dir)
    return kept


DEPS_DIR = os.path.join(ROOT, "deps")


# [sa] FetchContent names of the Vulkan renderer's sources (src/rhi: headers, volk, VMA; tools/shader_tools: glslang, SPIRV-Cross)
VULKAN_DEPS = ("VulkanHeaders", "volk", "VulkanMemoryAllocator", "glslang", "spirv_cross")


LIBS_DIR = os.path.join(BUILD, "libs")  # the libraries tools/bundled.py unpacked


def deps_defines(deps_dir=DEPS_DIR, vulkan=False, build_dir=None):
    """A release carries the sources CMake would download (deps/, made by tools/deps.py): each folder there replaces
    its FetchContent download (FETCHCONTENT_SOURCE_DIR_<NAME>), the FFmpeg archive its URL - no git, no internet.
    Nothing when deps/ is absent: a clone downloads as before. vulkan (Windows, where the Vulkan renderer is optional): a
    deps/ made without its libraries (`deps.py fetch --vulkan`) is not "complete" for this build, so the few it lacks
    download as in a clone instead of stopping the configure.
    What deps/ does not have comes from the package's bundled/ (tools/bundled.py; `build_dir`: the tree being set up)."""
    import bundled
    extra = bundled.library_defines(build_dir, LIBS_DIR, deps_dir, vulkan)
    if not os.path.isdir(deps_dir):
        return extra
    defines = extra
    for name in sorted(os.listdir(deps_dir)):
        path = os.path.join(deps_dir, name)
        if os.path.isdir(path):
            defines.append("-DFETCHCONTENT_SOURCE_DIR_%s=%s" % (name.upper(), path.replace(os.sep, "/")))
        elif name.startswith("ffmpeg-") and name.endswith(".zip"):
            defines.append("-DFFMPEG_PREBUILT_URL=" + path.replace(os.sep, "/"))
        elif name.startswith("ffmpeg-") and name.endswith(".tar.xz"):  # macOS: the source FFmpeg is built from
            defines.append("-DFFMPEG_SOURCE_URL=" + path.replace(os.sep, "/"))
    if os.path.isfile(os.path.join(deps_dir, "manifest.json")):  # complete (tools/deps.py fetch): never download, unless the source
        import deps  # was updated since and needs one more library
        have = all(os.path.isdir(os.path.join(deps_dir, n)) for n in (VULKAN_DEPS if vulkan else [])) and \
            all(os.path.isdir(os.path.join(deps_dir, d["name"])) for d in deps.declared(vulkan=vulkan)[0])
        defines.append("-DFETCHCONTENT_FULLY_DISCONNECTED=" + ("ON" if have else "OFF"))
    return defines


def python_defines():
    """The Python running this one for CMake's find_package(Python3): the build runs tools/hlsl_dxbc.py (and on Linux
    hlsl_spirv.py) to compile the shaders. Left to itself CMake looks for a Python of the PC's own, and a release runs
    on the one it carries (python/, python.org's embeddable CPython, not on PATH): with none installed - or a broken
    one - 0.2.1's configure stopped at "Could NOT find Python3" (issues 67-70, 73)."""
    return ["-DPython3_EXECUTABLE=" + sys.executable.replace(os.sep, "/")] if sys.executable else []


def python_changed(build_dir):
    """A configured tree whose CMake cache has another Python than this one (or none: set up before 0.2.1's shader
    step, or by a configure that failed to find one) - configured again so the build's shader step runs with this."""
    if not sys.executable or not os.path.isfile(os.path.join(build_dir, "build.ninja")):
        return False
    cached = cached_value(build_dir, "Python3_EXECUTABLE")
    same = bool(cached) and os.path.normcase(os.path.normpath(cached)) == os.path.normcase(os.path.normpath(sys.executable))
    if not same:
        print("[build] %s: CMake set up %s; using this one (%s)" % (
            show(build_dir), "with another Python (%s)" % cached if cached else "without a Python", sys.executable))
    return not same


def configure_failure(log):
    """The launcher's name for why a configure failed, read from its log."""
    text = tail(log, 200).lower()
    if "no space left" in text or "not enough space" in text:
        return "disk_full"
    if any(w in text for w in ("failed to clone", "could not resolve host", "unable to access", "download failed",
                               "couldn't connect", "timed out", "could not find git", "git_executable")):
        return "download_failed"
    if "clang-cl" in text:
        return "no_clang"
    return "configure_failed"


def ccache_defines():
    """-DCMAKE_C/CXX_COMPILER_LAUNCHER=<ccache> when ccache is installed (SA_CCACHE=0 turns it off). Several worktrees or
    checkouts then share compiled files: with base_dir set in ccache.conf the same source gives the same cache entry
    whatever folder it is built in. Nothing needs it; a PC without ccache builds as before. [sa]"""
    if os.environ.get("SA_CCACHE", "1") == "0":
        return []
    exe = shutil.which("ccache")
    if not exe:
        return []
    exe = exe.replace(os.sep, "/")
    return ["-DCMAKE_C_COMPILER_LAUNCHER=" + exe, "-DCMAKE_CXX_COMPILER_LAUNCHER=" + exe]


# Windows prefixes of other compilers and package managers. CMake searches its own install prefix and the parent of every
# PATH folder for headers and libraries (find_package(ZLIB), find_library ...): with MSYS2's CMake, or C:\msys64\mingw64\bin
# on PATH, llvm-mingw's clang then compiled against C:/msys64/mingw64/include (its zlib.h, libstdc++ / libc++ clashes:
# issue 11, "<cwchar> tried including <wchar.h> but didn't find libc++'s <wchar.h>"). Everything the build needs comes
# from deps/ or the compiler's own sysroot, so these are told to CMake as ignored (CMAKE_IGNORE_PREFIX_PATH).
FOREIGN_ROOTS = (
    ("SystemDrive", "msys64", "mingw64"), ("SystemDrive", "msys64", "ucrt64"), ("SystemDrive", "msys64", "clang64"),
    ("SystemDrive", "msys64", "clangarm64"), ("SystemDrive", "msys64", "mingw32"), ("SystemDrive", "msys64", "clang32"),
    ("SystemDrive", "msys64", "usr"), ("SystemDrive", "msys32", "mingw32"), ("SystemDrive", "msys32", "mingw64"),
    ("SystemDrive", "Strawberry", "c"), ("SystemDrive", "Strawberry", "perl"), ("SystemDrive", "MinGW"),
    ("SystemDrive", "mingw64"), ("SystemDrive", "mingw32"), ("SystemDrive", "cygwin64", "usr"),
    ("SystemDrive", "vcpkg", "installed"), ("ProgramFiles", "Git", "mingw64"), ("ProgramW6432", "Git", "mingw64"),
    ("USERPROFILE", "vcpkg", "installed"), ("USERPROFILE", "scoop", "apps", "mingw", "current"),
    ("USERPROFILE", "scoop", "apps", "gcc", "current"), ("USERPROFILE", "scoop", "apps", "perl", "current", "c"),
)


def foreign_prefixes(env, cmake=None, own=()):
    """The install prefixes CMake must not search while the build uses its own compiler: the places in FOREIGN_ROOTS
    that exist, VCPKG_ROOT's installed/, the prefix of `cmake` (a CMake of MSYS2 / Strawberry Perl brings its own), and
    the parent of every PATH folder that holds another gcc / clang. Never `own` (llvm-mingw's folder and the downloaded
    tools) or a folder inside one. Forward slashes, ready for -DCMAKE_IGNORE_PREFIX_PATH. Nothing is read but
    directories and file names."""
    def key(path):
        return os.path.normcase(os.path.abspath(path))
    mine = [key(o) for o in own if o]

    def inside_own(path):
        k = key(path)
        return any(k == m or k.startswith(m + os.sep) or m.startswith(k + os.sep) for m in mine)

    candidates = []
    for root in FOREIGN_ROOTS:
        base = env.get(root[0]) or ("C:" if root[0] == "SystemDrive" else "")
        if base:  # SystemDrive is "C:" (a bare drive letter)
            candidates.append(os.path.join(base + (os.sep if base.endswith(":") else ""), *root[1:]))
    if env.get("VCPKG_ROOT"):
        candidates.append(os.path.join(env["VCPKG_ROOT"], "installed"))
    if cmake:
        candidates.append(os.path.dirname(os.path.dirname(os.path.abspath(cmake))))
    for folder in env.get("PATH", "").split(os.pathsep):
        folder = folder.strip().strip('"')
        if folder and any(os.path.isfile(os.path.join(folder, name)) for name in ("gcc.exe", "g++.exe", "clang.exe", "cc.exe")):
            candidates.append(os.path.dirname(os.path.abspath(folder)))
    found, seen = [], set()
    for c in candidates:
        if c and key(c) not in seen and os.path.isdir(c) and not inside_own(c):
            seen.add(key(c))
            found.append(c.replace("\\", "/"))
    return found


def foreign_prefix_defines(env, cmake, own=()):
    """-DCMAKE_IGNORE_PREFIX_PATH / -DCMAKE_SYSTEM_IGNORE_PREFIX_PATH for foreign_prefixes (none: no argument)."""
    prefixes = foreign_prefixes(env, cmake, own)
    if not prefixes:
        return []
    print("[toolchain] CMake will not search (another compiler's or package manager's files): " + ", ".join(prefixes))
    value = ";".join(prefixes)
    return ["-DCMAKE_IGNORE_PREFIX_PATH=" + value, "-DCMAKE_SYSTEM_IGNORE_PREFIX_PATH=" + value]


def drop_foreign_paths(build_dir, prefixes):
    """A build tree set up before CMAKE_IGNORE_PREFIX_PATH (or before the other compiler was installed) keeps the headers
    and libraries it found in `prefixes`: CMake never looks again for what its cache holds, so an update unzipped over the
    old folder would still fail (issue 11). Such a cache goes and the tree is set up again. True when that happened."""
    roots = [p.replace("\\", "/").rstrip("/").lower() + "/" for p in prefixes]
    cache = os.path.join(build_dir, "CMakeCache.txt")
    if not roots or not os.path.isfile(cache):
        return False
    with open(cache, encoding="utf-8", errors="replace") as f:
        for line in f:
            name, sep, value = line.partition("=")
            if not sep or line[:1] in "#/" or name.startswith("CMAKE_"):  # CMake's own place and what it was told to ignore
                continue
            parts = [part.strip().replace("\\", "/").lower() + "/" for part in value.split(";")]
            # headers and libraries only: a Python or git out of such a folder is fine, and found there every time
            if any(part.startswith(r) and ("/include/" in part or "/lib/" in part) for part in parts for r in roots):
                print("[build] %s was set up with files of another compiler (%s): setting it up again" % (show(build_dir), value.strip()[:120]))
                break
        else:
            return False
    drop_cache(build_dir)
    return True


def foreign_paths_dropped(build_dir, env):
    """drop_foreign_paths for this computer's build: Windows with llvm-mingw only, where the prefixes are ignored. The settings the
    tree had (own_settings) for the new set-up, None when the tree is kept."""
    if not IS_WINDOWS or windows_toolchain() == "msvc":
        return None
    clang = _which("clang", env)
    own = ((os.path.dirname(os.path.dirname(clang)),) if clang else ()) + (TOOLS_DIR,)
    prefixes = foreign_prefixes(env, build_tools(env)["cmake"], own)
    kept = own_settings(build_dir, ROOT, prefixes)
    return kept if drop_foreign_paths(build_dir, prefixes) else None


def compiler_defines(env):
    """-DCMAKE_C(XX)_COMPILER for a fresh build tree: clang-cl on Windows, clang 19+ elsewhere (build_env put it first
    on PATH); and build_tools' Ninja (CMAKE_MAKE_PROGRAM: by name it would be looked up on PATH)."""
    ninja = ["-DCMAKE_MAKE_PROGRAM=" + build_tools(env)["ninja"].replace(os.sep, "/")]
    if IS_WINDOWS and windows_toolchain() == "msvc":
        return ["-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_CXX_COMPILER=clang-cl"] + ninja
    if IS_WINDOWS:  # llvm-mingw, by full path (build_env put its bin first on PATH)
        tools = {name: _which(name, env) for name in ("clang", "clang++", "llvm-windres")}
        if not all(tools.values()):
            fail("llvm-mingw's %s not found on the build's PATH" % ", ".join(n for n, p in tools.items() if not p),
                 "no_clang")
        # -static for every program of every tree (the game's, the launcher's, the IOP tests'): libc++ and libunwind
        # inside, no DLL of llvm-mingw's needed to run it
        return ["-DCMAKE_%s_COMPILER=%s" % (lang, tools[name].replace(os.sep, "/"))
                for lang, name in (("C", "clang"), ("CXX", "clang++"), ("RC", "llvm-windres"))] + \
               ["-DCMAKE_EXE_LINKER_FLAGS=-static"] + ninja + \
               foreign_prefix_defines(env, build_tools(env)["cmake"], (os.path.dirname(os.path.dirname(tools["clang"])), TOOLS_DIR))
    if IS_MACOS:
        return macos_compiler_defines() + ninja
    root = bundled_tools()
    if root:  # the AppImage's compiler, sysroot and archiver
        return bundled_defines(root) + ninja
    clang, clangxx = _which("clang", env), _which("clang++", env)
    if not clang or not clangxx or clang_version(clang) < MIN_CLANG:
        fail("clang %d or newer not found - install it (%s); python3 tools/build.py --check-deps "
             "names the packages" % (MIN_CLANG, guide_address("LINUX.md")))
    if not _which("ld.lld", env):
        fail("ld.lld %d not found (the LLVM linker, next to clang): python3 tools/build.py --check-deps names its package" % clang_version(clang))
    defines = ["-DCMAKE_C_COMPILER=" + clang, "-DCMAKE_CXX_COMPILER=" + clangxx] + ninja
    gcc = _gcc_with_libstdcxx(clangxx)
    if gcc:
        flag = "--gcc-install-dir=" + gcc
        defines += ["-DCMAKE_C_FLAGS=" + flag, "-DCMAKE_CXX_FLAGS=" + flag]
    return defines


def _gcc_with_libstdcxx(clangxx):
    """clang uses the newest GCC folder for libstdc++, even one without it: Ubuntu 24.04's clang-20 brings
    libgcc-14-dev but not libstdc++-14-dev, and links fail with "cannot find -lstdc++". The newest GCC folder that has
    libstdc++ then, or None when clang's own choice is fine."""
    try:
        out = subprocess.run([clangxx, "-v"], capture_output=True, text=True, errors="replace", timeout=30).stderr
    except (OSError, subprocess.SubprocessError):
        return None
    m = re.search(r"^Selected GCC installation: (.+)$", out, re.M)
    if not m or os.path.isfile(os.path.join(m.group(1).strip(), "libstdc++.so")):
        return None
    candidates = re.findall(r"^Found candidate GCC installation: (.+)$", out, re.M)
    usable = [c.strip() for c in candidates if os.path.isfile(os.path.join(c.strip(), "libstdc++.so"))]
    if not usable:
        return None
    best = max(usable, key=lambda d: [int(x) for x in re.findall(r"\d+", os.path.basename(d))] or [0])
    print("[toolchain] clang's GCC folder %s has no libstdc++; using %s (or install libstdc++-%s-dev)"
          % (m.group(1).strip(), best, os.path.basename(m.group(1).strip())))
    return best


# ---- macOS: the Command Line Tools ------------------------------------------------------------------------------
# Apple's clang, linker (ld64), make, git and python3 come with the Command Line Tools (or Xcode); nothing else is
# installed: CMake / Ninja are downloaded, FFmpeg and the shader tools are built from pinned sources (docs/MACOS.md).
# Apple clang 17 is LLVM 19 (preserve_none on arm64); CMakeLists.txt checks the attribute itself.
MIN_APPLE_CLANG = 17
CLT_INSTALL = ["xcode-select", "--install"]


def macos_developer_dir():
    """The active developer folder (Command Line Tools or Xcode), None when there is none: without one /usr/bin/clang,
    git and python3 are stubs that open Apple's installer."""
    try:
        r = subprocess.run(["xcode-select", "-p"], capture_output=True, text=True, errors="replace", timeout=30)
    except (OSError, subprocess.SubprocessError):
        return None
    path = r.stdout.strip()
    return path if r.returncode == 0 and path and os.path.isdir(path) else None


def xcrun_find(tool):
    """The full path of a developer tool (clang, llvm-profdata...) through xcrun, None when absent."""
    if not macos_developer_dir():
        return None
    try:
        r = subprocess.run(["xcrun", "-f", tool], capture_output=True, text=True, errors="replace", timeout=60)
    except (OSError, subprocess.SubprocessError):
        return None
    path = r.stdout.strip()
    return path if r.returncode == 0 and os.path.isfile(path) else None


def macos_missing():
    """What the macOS build lacks: [(label, command)], empty when the Command Line Tools are there with a new enough
    clang."""
    clang = xcrun_find("clang")
    if not clang:
        return [("Xcode Command Line Tools", " ".join(CLT_INSTALL))]
    if clang_version(clang) < MIN_APPLE_CLANG:
        return [("Apple clang %d or newer (Xcode 16.3 / its Command Line Tools)" % MIN_APPLE_CLANG,
                 "softwareupdate --list   (then install the newest Command Line Tools)")]
    return []


def macos_compiler_defines():
    """Apple's clang / clang++ by full path, and macOS 13 as the oldest system the build runs on."""
    missing = macos_missing()
    if missing:
        fail("%s not found: run %s" % (missing[0][0], missing[0][1]), "no_clt")
    clang, clangxx = xcrun_find("clang"), xcrun_find("clang++")
    return ["-DCMAKE_C_COMPILER=" + clang, "-DCMAKE_CXX_COMPILER=" + clangxx, "-DCMAKE_OSX_ARCHITECTURES=arm64",
            "-DCMAKE_OSX_DEPLOYMENT_TARGET=" + MACOS_DEPLOYMENT_TARGET]


MACOS_DEPLOYMENT_TARGET = "13.0"  # Metal 3 on every Apple Silicon Mac


def llvm_profdata(env):
    """The llvm-profdata that matches the compiler (PGO): Apple's through xcrun on macOS."""
    if IS_MACOS:
        return xcrun_find("llvm-profdata") or "llvm-profdata"
    return shutil.which("llvm-profdata", path=env.get("PATH")) or "llvm-profdata"


# ---- Linux packages ---------------------------------------------------------------------------------------------
# (what is checked, how, the package per distro family: Debian / Ubuntu, Fedora, Arch, FreeBSD)
LINUX_DEPS = [  # CMake and Ninja: build_tools (any new enough, else downloaded) - not needed as packages
    ("git", "git", ("git", "git", "git", "git")),
    ("pkg-config", "pkg-config", ("pkg-config", "pkgconf-pkg-config", "pkgconf", "pkgconf")),
    ("glslangValidator", "glslangValidator", ("glslang-tools", "glslang", "glslang", "glslang")),
    ("FFmpeg (movies)", "pc:libavcodec libavformat libavutil libswscale libswresample",
     ("libavcodec-dev libavformat-dev libavutil-dev libswscale-dev libswresample-dev", "ffmpeg-free-devel", "ffmpeg",
      "ffmpeg")),
    # SDL3 is built from source (src/platform): without these it builds, silently, without a video / audio / input backend
    ("X11 (SDL3)", "pc:x11 xext xrandr xcursor xi xfixes xscrnsaver",
     ("libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev",
      "libX11-devel libXext-devel libXrandr-devel libXcursor-devel libXi-devel libXfixes-devel libXScrnSaver-devel",
      "libx11 libxext libxrandr libxcursor libxi libxfixes libxss",
      "libX11 libXext libXrandr libXcursor libXi libXfixes libXScrnSaver")),
    ("Wayland (SDL3)", "pc:wayland-client wayland-protocols xkbcommon",
     ("libwayland-dev wayland-protocols libxkbcommon-dev libdecor-0-dev", "wayland-devel wayland-protocols-devel "
      "libxkbcommon-devel libdecor-devel", "wayland wayland-protocols libxkbcommon libdecor",
      "wayland wayland-protocols libxkbcommon libdecor")),
    ("audio (SDL3)", "pc:libpipewire-0.3 libpulse alsa",
     ("libpipewire-0.3-dev libpulse-dev libasound2-dev", "pipewire-devel pulseaudio-libs-devel alsa-lib-devel",
      "pipewire libpulse alsa-lib", "pipewire pulseaudio alsa-lib")),
    ("gamepads (SDL3)", "pc:libudev dbus-1", ("libudev-dev libdbus-1-dev", "systemd-devel dbus-devel", "systemd-libs dbus",
                                             "libudev-devd evdev-proto dbus")),
]


DEBIAN_VERSION = "/etc/debian_version"  # on Debian and the systems made from it, also when their os-release does not say so


def _linux_family():
    """0 Debian / Ubuntu, 1 Fedora, 2 Arch, 3 FreeBSD and the systems based on them; None: no package list for this one
    (openSUSE, Alpine...). SA_OS_RELEASE names another file (tests)."""
    if IS_FREEBSD:
        return 3
    try:
        with open(os.environ.get("SA_OS_RELEASE") or "/etc/os-release", encoding="utf-8", errors="replace") as f:
            text = f.read().lower()
    except OSError:
        text = ""
    like = " ".join(re.findall(r"^(?:id|id_like)=\"?([^\"\n]*)", text, re.M))
    if any(w in like for w in ("fedora", "rhel", "centos")):
        return 1
    if any(w in like for w in ("arch", "manjaro", "endeavouros")):
        return 2
    if any(w in like for w in ("debian", "ubuntu")) or os.path.isfile(DEBIAN_VERSION):
        return 0
    return None


NO_PACKAGE_LIST_TEXT = ("There is no install command for this Linux system: the package names are only known for Debian / Ubuntu, "
                        "Fedora and Arch. Install what is missing with your own package manager (the names on your system can "
                        "differ a little), then check again. Or use the AppImage of the game: it carries the compiler and the "
                        "build tools and needs none of these packages, only glibc 2.35 or newer (Alpine has none).")


def _package_names(packages, family):
    """The names for this distro out of (Debian, Fedora, Arch, FreeBSD); without a list for it, two that it can be told from."""
    return packages[family] if family is not None else "Debian: %s; Fedora: %s" % tuple(packages[:2])


STEAMOS_TEXT = ("SteamOS (the Steam Deck) has a read-only system without a compiler, so the game cannot be built on it as it is, "
                "and a package install such as pacman does not work there. Use the AppImage of the game: it carries the compiler "
                "and every build tool, so nothing is installed (tried so far in x86-64 Linux containers that have no compiler; "
                "not yet on a Deck itself: " + guide_address("LINUX.md") + ", section 'AppImage'). Or build on another Linux computer, or work inside a "
                "distrobox container that has the build tools and run ./start.sh from inside it: the recipe is in "
                + guide_address("LINUX.md") + ", section 'Steam Deck (SteamOS)'.")


def steamos(os_release=None):
    """True on SteamOS (a Steam Deck): a read-only system without a compiler. Inside a distrobox container the file is the
    container's, so this is False there. recomplauncher.py's reason() and start.sh (through tools/setup_report.py) use it;
    SA_OS_RELEASE names another file (tests)."""
    try:
        with open(os_release or os.environ.get("SA_OS_RELEASE") or "/etc/os-release", encoding="utf-8", errors="replace") as f:
            text = f.read()
    except OSError:
        return False
    return any(line.strip().replace('"', "") in ("ID=steamos", "ID_LIKE=steamos") for line in text.splitlines())


# what the launcher needs on top (launcher/CMakeLists.txt): its Vulkan headers (the game fetches its own) and fonts;
# X11, Wayland, xkbcommon and D-Bus come with the game's list
LAUNCHER_LINUX_DEPS = [
    ("Vulkan headers (launcher)", "pc:vulkan", ("libvulkan-dev", "vulkan-headers vulkan-loader-devel",
                                                "vulkan-headers vulkan-icd-loader",
                                                "vulkan-headers vulkan-loader")),
    ("fonts (launcher)", "pc:freetype2 fontconfig", ("libfreetype-dev libfontconfig-dev", "freetype-devel fontconfig-devel",
                                                     "freetype2 fontconfig", "freetype2 fontconfig")),
]

PACKAGE_MANAGERS = ("apt", "dnf", "pacman", "pkg")  # by _linux_family()


def _fedora_ffmpeg_devel(quiet=False):
    """Fedora's FFmpeg headers for the FFmpeg that is installed: RPMFusion's ffmpeg-libs conflicts with Fedora's
    libavcodec-free that ffmpeg-free-devel pulls in, and dnf then drops the whole install (issue 63). RPMFusion's own
    ffmpeg-devel then; Fedora has no package called ffmpeg-libs (its libraries are libavcodec-free...), and
    RPMFusion's libavcodec-freeworld sits beside ffmpeg-free, so the default stays right for both."""
    try:
        rpmfusion = subprocess.run(["rpm", "-q", "--quiet", "ffmpeg-libs"], timeout=60).returncode == 0
    except (OSError, subprocess.SubprocessError):
        rpmfusion = False
    if rpmfusion and not quiet:
        print("[deps] RPMFusion's FFmpeg is installed: its headers are ffmpeg-devel (not Fedora's ffmpeg-free-devel)")
    return "ffmpeg-devel" if rpmfusion else "ffmpeg-free-devel"


def linux_missing(env, deps=None, quiet=False):
    """The missing Linux build dependencies: a list of (label, packages for this distro). deps: LINUX_DEPS (the game,
    the default) or LAUNCHER_LINUX_DEPS. CMake / Ninja / LLVM are checked with the game's list only."""
    if IS_MACOS:
        return macos_missing() if deps is None else []
    if bundled_tools():  # the AppImage carries all of it (and the shader compilers are built from its sources)
        return []
    family = _linux_family()
    missing = []
    for label, check, packages in (LINUX_DEPS if deps is None else deps):
        if check.startswith("pc:"):
            mods = check[3:].split()
            ok = bool(_which("pkg-config", env)) and subprocess.run(["pkg-config", "--exists"] + mods, env=env).returncode == 0
        else:
            ok = bool(_which(check, env))
        if not ok:
            names = _package_names(packages, family)
            if names == "ffmpeg-free-devel":
                names = _fedora_ffmpeg_devel(quiet)
            missing.append((label, names))
    if deps is not None:
        return missing
    tools = build_tools(env, download=False)
    for tool, title, minimum, packages, downloads in (
            ("cmake", "CMake", MIN_CMAKE, ("cmake", "cmake", "cmake", "cmake"), CMAKE_DOWNLOADS),
            ("ninja", "Ninja", MIN_NINJA, ("ninja-build", "ninja-build", "ninja", "ninja"), NINJA_DOWNLOADS)):
        if tools[tool]:
            continue
        if download_platform() in downloads:
            if not quiet:
                print("[deps] no %s %s or newer found: the build downloads one (%s)" % (
                    title, _version_text(minimum), downloads[download_platform()][0].rsplit("/", 1)[1]))
        else:
            missing.append(("%s %s+" % (title, _version_text(minimum)), _package_names(packages, family)))
    llvm = _linux_llvm_bin(env)
    if not llvm:
        missing.append(("clang %d+ / lld / llvm" % MIN_CLANG, _package_names(
            ("clang-20 lld-20 llvm-20", "clang lld llvm", "clang lld llvm", "llvm20"), family)))
    elif not os.path.isfile(os.path.join(llvm, "ld.lld")) and not _which("ld.lld", env):
        missing.append(("lld", _package_names(
            ("lld-%d" % clang_version(os.path.join(llvm, "clang")), "lld", "lld", "llvm20"), family)))
    return missing


LLVM_PACKAGE_VERSION = 20  # the LLVM the install offers (clang-20 lld-20 llvm-20)


def _os_release():
    try:
        with open("/etc/os-release", encoding="utf-8") as f:
            return dict(re.findall(r'^(\w+)="?([^"\n]*)"?', f.read(), re.M))
    except OSError:
        return {}


def apt_llvm_repo(missing):
    """"CODENAME:VERSION" when the missing packages want an LLVM that this Debian / Ubuntu doesn't ship (Ubuntu 22.04,
    Debian 12: their clang is older than the game needs) - tools/linux_packages.py adds apt.llvm.org then; else None."""
    if _linux_family() != 0 or not any(p.startswith("clang-%d" % LLVM_PACKAGE_VERSION) for _, p in missing):
        return None
    try:
        out = subprocess.run(["apt-cache", "policy", "clang-%d" % LLVM_PACKAGE_VERSION], capture_output=True,
                             text=True, errors="replace", timeout=60).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    m = re.search(r"Candidate:\s*(\S+)", out)
    if m and m.group(1) != "(none)":
        return None  # the distribution (or an apt.llvm.org added earlier) has it
    info = _os_release()
    codename = info.get("UBUNTU_CODENAME") or info.get("VERSION_CODENAME")  # Mint and other derivatives: Ubuntu's
    return "%s:%d" % (codename, LLVM_PACKAGE_VERSION) if codename else None


def linux_packages_command(missing, elevate="sudo"):
    """tools/linux_packages.py install for the missing packages (with LLVM's repository when this release needs it),
    through sudo (a terminal) or pkexec (the desktop's password prompt). A list, empty on a system without a package
    list (NO_PACKAGE_LIST_TEXT)."""
    if _linux_family() is None:
        return []
    python = _which("python3", os.environ) or "/usr/bin/python3"
    cmd = [elevate, python, "-I", os.path.join(ROOT, "tools", "linux_packages.py"), "install"]
    repo = apt_llvm_repo(missing)
    if repo:
        cmd += ["--llvm-repo", repo]
    return cmd + " ".join(p for _, p in missing).split()


def launcher_compiler_defines(env):
    """The launcher's compiler: clang when there is one (any version: the launcher needs C++20, not the game's clang
    19), else the system's default (GCC); Windows: clang-cl as the game. A release's launcher is built on an old
    distribution on purpose (glibc), where only an older clang or GCC exists."""
    if IS_WINDOWS or IS_MACOS:
        return compiler_defines(env)
    defines = ["-DCMAKE_MAKE_PROGRAM=" + build_tools(env)["ninja"].replace(os.sep, "/")]
    root = bundled_tools()
    if root:
        return defines + bundled_defines(root) + ["-DSA_WAYLAND_PROTOCOLS_DIR=" + bundled_sdl_hint(root)]
    clang, clangxx = _which("clang", env), _which("clang++", env)
    if clang and clangxx:
        defines += ["-DCMAKE_C_COMPILER=" + clang, "-DCMAKE_CXX_COMPILER=" + clangxx]
        gcc = _gcc_with_libstdcxx(clangxx)
        if gcc:
            defines += ["-DCMAKE_C_FLAGS=--gcc-install-dir=" + gcc, "-DCMAKE_CXX_FLAGS=--gcc-install-dir=" + gcc]
    return defines


def linux_install_command(packages, sudo="sudo"):
    """The command that installs these packages on this distro (a list; `sudo` may be "pkexec" or "")."""
    family = _linux_family()
    cmd = [sudo] if sudo else []
    if family == 0:
        cmd += ["apt", "install"] if sudo == "sudo" else ["env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "install", "-y"]
    elif family == 1:
        cmd += ["dnf", "install"] + ([] if sudo == "sudo" else ["-y"])
    elif family == 3:
        cmd += ["pkg", "install"] + ([] if sudo == "sudo" else ["-y"])
    else:
        cmd += ["pacman", "-S", "--needed"] + ([] if sudo == "sudo" else ["--noconfirm"])
    return cmd + " ".join(packages).split()


def check_linux_deps(env, deps=None):
    """Missing build dependencies on Linux, with the install command for this distro; True when nothing is missing."""
    missing = linux_missing(env, deps)
    if IS_MACOS:
        if not missing:
            print("[deps] all build dependencies found (%s)" % macos_developer_dir())
            return True
        for label, command in missing:
            print("[deps] missing: %s\n[deps] install it with:\n    %s" % (label, command))
        return False
    if not missing:
        llvm = _linux_llvm_bin(env) if deps is None else None
        print("[deps] all build dependencies found" + (" (LLVM: %s)" % llvm if llvm else ""))
        return True
    unknown = _linux_family() is None
    for label, names in missing:
        print("[deps] missing: " + label + (" (%s)" % names if unknown else ""))
    if unknown:
        print("[deps] " + NO_PACKAGE_LIST_TEXT)
        return False
    if steamos():  # no package install can work here
        print("[deps] " + STEAMOS_TEXT)
        return False
    if apt_llvm_repo(missing):
        print("[deps] this release's clang is too old for the game: LLVM's repository (apt.llvm.org) comes first")
        print("[deps] install them with:\n    " + " ".join(linux_packages_command(missing)))
    else:
        print("[deps] install them with:\n    " + " ".join(linux_install_command([p for _, p in missing])))
    return False


_INTERESTING = re.compile(r"error|CMake Error|FAILED|Linking|warning: unused")


def show_failure(log, lines=30):
    """A failed CMake / Ninja run on screen: each "CMake Error" above the log's end with its message (indented lines),
    then the last lines."""
    text = tail(log, 10 ** 6).splitlines()
    start = max(0, len(text) - lines)
    inside = False
    for line in text[:start]:
        inside = "CMake Error" in line or (inside and (not line or line[0] == " "))
        if inside:
            print(line)
    print("\n".join(text[start:]))


_NINJA_STEP = re.compile(r"^\[(\d+)/(\d+)\] (\S+)")


class _GameLink:
    """The game's link as a step of its own: with ThinLTO it takes minutes after the last compile, while Ninja's count
    stands at its last step or two. Ninja prints a step when it ends, so the start comes from a file the link touches
    first (PRE_LINK in ps2xRuntime/CMakeLists.txt); the time it takes is guessed from the last link of the same kind
    (link_times.json in the build folder; ThinLTO's cache makes a relink after a small change shorter than that)."""

    def __init__(self, progress, build_dir, kind, title):
        self.progress, self.kind, self.title = progress, kind, title
        self.marker = os.path.join(build_dir, "game_link.started")
        self.times_path = os.path.join(build_dir, "link_times.json")
        self.start = None
        try:
            os.remove(self.marker)
        except OSError:
            pass
        try:
            with open(self.times_path, encoding="utf-8") as f:
                self.times = json.load(f)
        except (OSError, ValueError):
            self.times = {}
        last = self.times.get(kind) if isinstance(self.times, dict) else None
        self.expected = last if isinstance(last, (int, float)) and last > 0 else None

    def poll(self):
        if self.start is None:
            try:
                self.start = min(os.path.getmtime(self.marker), time.time())  # the poll sees it up to a second late
            except OSError:
                return
            stage("link", self.title)
            self.progress.events = False
            self.progress.step_eta = False
            self.progress.message("[build] %s%s" % (self.title[0].lower() + self.title[1:], ", %s the last time" %
                                                    _duration(self.expected) if self.expected else ""))
        elapsed = time.time() - self.start
        left = self.expected - elapsed if self.expected else 0
        self.progress.update(note="linking" + (", ~%s left" % _duration(left) if left >= 1 else ""))
        with self.progress.lock:
            if self.expected:  # the time as the step's progress, held short of the end until the link is done
                event(progress=int(min(elapsed, self.expected * 0.99)), total=max(1, int(self.expected)),
                      eta=int(left) if left >= 1 else None, note="linking")
            else:
                event(progress=0, total=0, eta=None, note="linking")

    def finish(self):
        if self.start is None:
            return
        self.times[self.kind] = round(time.time() - self.start)
        try:
            with open(self.times_path, "w", encoding="utf-8") as f:
                json.dump(self.times, f)
        except OSError:
            pass


def lto_mode(build_dir=BUILD_DIR):
    """PS2X_LTO from `build_dir`'s CMakeCache.txt ("OFF", "THIN", "FULL")."""
    return (cached_value(build_dir, "PS2X_LTO") or "OFF").strip().upper()


def lto_enabled(build_dir=BUILD_DIR):
    return lto_mode(build_dir) in ("THIN", "FULL")


def compiler_summary(env, build_dir=BUILD_DIR):
    """First line of `<cxx> --version` for diagnostics ("" when unknown)."""
    cxx = cached_value(build_dir, "CMAKE_CXX_COMPILER")
    if not cxx or not os.path.isfile(cxx):
        try:
            for d in compiler_defines(env):
                if d.startswith("-DCMAKE_CXX_COMPILER="):
                    cxx = d.partition("=")[2]
                    break
        except (OSError, subprocess.SubprocessError, SystemExit):
            cxx = None
    if not cxx:
        return ""
    try:
        out = subprocess.run(resolve([cxx, "--version"], env), capture_output=True, text=True,
                             errors="replace", timeout=15).stdout
    except (OSError, subprocess.SubprocessError):
        return os.path.basename(cxx)
    first = next((ln.strip() for ln in out.splitlines() if ln.strip()), "")
    return first[:140] if first else os.path.basename(cxx)


def build_diagnostics_line(env, build_dir=BUILD_DIR, note=""):
    """Concise host + toolchain + build options line for terminal summary and build.log."""
    cpu = cpu_name() or platform.machine() or "CPU unknown"
    ram = total_ram()
    ram_text = "%.1f GB RAM" % (ram / (1 << 30)) if ram > 0 else "RAM unknown"
    compiler = compiler_summary(env, build_dir) or "compiler unknown"
    lto = lto_mode(build_dir)
    pgo = cached_value(build_dir, "PS2X_PGO") or ""
    pgo_text = os.path.basename(pgo) if pgo and pgo not in ("OFF", "GEN") else (pgo or "OFF")
    isa = cached_value(build_dir, "PS2X_CPU") or cpu_level() or "?"
    opts = ["LTO=" + lto, "PGO=" + pgo_text, "CPU=" + isa]
    jobs = cached_value(build_dir, "PS2X_LTO_JOBS") or ""
    if jobs:
        opts.append("LTO_JOBS=" + jobs)
    if IS_WINDOWS:
        opts.append("toolchain=" + windows_toolchain())
    no_lto = [os.path.basename(p) for p in (cached_value(build_dir, "SA_NO_LTO_SOURCES") or "").split(";") if p.strip()]
    if no_lto:
        opts.append("no-lto=" + ",".join(no_lto[:5]) + ("(+%d)" % (len(no_lto) - 5) if len(no_lto) > 5 else ""))
    if note:
        opts.append(note)
    return "[build] host: %s | %s | %s | opt: %s" % (cpu, ram_text, compiler, " ".join(opts))


_LINK_CTX_RX = re.compile(r"Linking CXX (?:executable|shared library)|linker command failed|lld-link:|ld\.lld:|llvm::lto::|llvm::thinBackend", re.I)
_LTO_CRASH_RX = re.compile(
    r"0xC000(?:0005|001D|00FD|0409)|"
    r"3221225477|-1073741819|"
    r"PLEASE submit a bug report|"
    r"Stack dump:|"
    r"linker command failed due to signal|"
    r"unable to execute command:\s*(?:Segmentation fault|Bus error|Aborted|Killed)|"
    r"killed by SIG(?:SEGV|ILL|ABRT|BUS)",
    re.I,
)
_OOM_RX = re.compile(r"out of memory|std::bad_alloc|not enough memory|0xC0000017", re.I)
_PASS_MODULE_RX = re.compile(r"Running pass ['\"][^'\"]+['\"] on module ['\"]([^'\"]+)['\"]")
_OBJ_FALLBACK_RX = re.compile(r"([^\s'\"():]+\.(?:cpp|cxx|cc|c)\.(?:obj|o))", re.I)
_UNITY_OBJ_RX = re.compile(r"(?:^|/)Unity/unity_\d+_cxx\.cxx$", re.I)


def parse_lto_crash_objs(log_text):
    """Extract crashing object/module paths from an LLVM/Clang LTO link crash log, preserving order."""
    last_link = max((m.start() for m in re.finditer(r"^\[?\d+/\d+\]?\s*Linking CXX ", log_text, re.M)), default=0)
    section = log_text[last_link:]
    found = []
    for rx in (_PASS_MODULE_RX, _OBJ_FALLBACK_RX):
        for raw in rx.findall(section):
            cleaned = raw.strip().strip("'\"")
            base = os.path.basename(cleaned.replace("\\", "/")).lower()
            if not cleaned or base in ("ld-temp.o", "lto.tmp"):
                continue
            if cleaned not in found:
                found.append(cleaned)
        if found:
            break
    return found


def detect_lto_link_crash(log_text, lto):
    """Return parsed crashing module list if `log_text` shows a compiler/linker crash during an LTO link, else None."""
    if (lto or "").strip().upper() not in ("THIN", "FULL"):
        return None
    if _OOM_RX.search(log_text):
        return None
    if not (_LINK_CTX_RX.search(log_text) and _LTO_CRASH_RX.search(log_text)):
        return None
    return parse_lto_crash_objs(log_text)


def _unescape_ninja(token):
    return token.replace("$:", ":").replace("$ ", " ").replace("$$", "$")


def _split_ninja_tokens(text):
    return [_unescape_ninja(t) for t in re.split(r"(?<!\$)[ \t]+", text.strip()) if t]


def parse_build_ninja_sources(build_dir):
    """Map normalized build.ninja object output paths -> normalized compiler input source paths."""
    ninja_file = os.path.join(build_dir, "build.ninja")
    mapping = {}
    try:
        with open(ninja_file, encoding="utf-8", errors="replace") as f:
            lines = iter(f)
            for raw in lines:
                if not raw.startswith("build "):
                    continue
                stmt = raw.rstrip("\r\n")
                while stmt.endswith("$"):
                    stmt = stmt[:-1] + next(lines, "").rstrip("\r\n")
                lhs, sep, rhs = stmt[6:].partition(":")
                if not sep:
                    continue
                rhs_parts = rhs.strip().split(None, 1)
                if not rhs_parts or not rhs_parts[0].startswith(("CXX_COMPILER__", "C_COMPILER__")):
                    continue
                outputs = _split_ninja_tokens(lhs.split("|", 1)[0])
                inputs = _split_ninja_tokens(rhs_parts[1].split("|", 1)[0] if len(rhs_parts) > 1 else "")
                if outputs and inputs:
                    mapping[outputs[0].replace("\\", "/")] = inputs[0].replace("\\", "/")
    except OSError:
        return {}
    return mapping


def resolve_obj_to_source(build_dir, obj_token, mapping=None):
    """Resolve a crashing module/obj token from a link log to ("source"|"unity", obj_rel, src_path), or None."""
    mapping = parse_build_ninja_sources(build_dir) if mapping is None else mapping
    if not mapping or not obj_token:
        return None
    norm = obj_token.replace("\\", "/").lstrip("./")
    m = re.search(r"\(([^()\s]+\.(?:cpp|cxx|cc|c)\.(?:obj|o))(?:\s+at\s+\d+)?\)$", norm, re.I)
    if m:
        norm = m.group(1)
    hit = mapping.get(norm)
    if not hit:
        matches = [(k, v) for k, v in mapping.items() if k == norm or k.endswith("/" + norm) or norm.endswith("/" + k)]
        if not matches and "/" not in norm:
            matches = [(k, v) for k, v in mapping.items() if os.path.basename(k) == norm]
        if len(matches) == 1:
            norm, hit = matches[0]
        elif matches:
            norm, hit = max(matches, key=lambda kv: len(kv[0]))
        else:
            return None
    kind = "unity" if _UNITY_OBJ_RX.search(hit) else "source"
    return kind, norm, hit


def analyze_lto_link_crash(log_path, build_dir=BUILD_DIR):
    """Inspect `log_path` for an LTO link crash and resolve crashing TUs against `build_dir`, or None."""
    text = tail(log_path, 600)
    objs = detect_lto_link_crash(text, lto_mode(build_dir))
    if objs is None:
        return None
    mapping = parse_build_ninja_sources(build_dir)
    sources, unity_objs, unmapped = [], [], []
    for obj in objs:
        resolved = resolve_obj_to_source(build_dir, obj, mapping)
        if not resolved:
            unmapped.append(obj)
            continue
        kind, obj_rel, src = resolved
        if kind == "unity":
            if obj_rel not in unity_objs:
                unity_objs.append(obj_rel)
        elif src not in sources:
            sources.append(src)
    return {"objs": objs, "sources": sources, "unity_objs": unity_objs, "unmapped": unmapped}


def recompile_obj_without_lto(build_dir, obj_rel, env):
    """Recompile a single object (e.g. a Unity batch) from compile_commands.json without LTO."""
    cc_path = os.path.join(build_dir, "compile_commands.json")
    try:
        with open(cc_path, encoding="utf-8") as f:
            entries = json.load(f)
    except (OSError, ValueError):
        return False
    norm_obj = obj_rel.replace("\\", "/")
    entry = next((e for e in entries if (" -o " + norm_obj) in e.get("command", "").replace("\\", "/") or
                  e.get("command", "").replace("\\", "/").endswith(" -o " + norm_obj)), None)
    if not entry:
        return False
    import shlex
    cmd = shlex.split(entry["command"], posix=not IS_WINDOWS)
    cmd = [arg for arg in cmd if not arg.startswith("-flto")]
    flag = "/clang:-fno-lto" if os.path.splitext(os.path.basename(cmd[0]))[0].lower() == "clang-cl" else "-fno-lto"
    if flag not in cmd:
        cmd.append(flag)
    r = subprocess.run(resolve(cmd, env), cwd=entry.get("directory") or build_dir, env=env)
    return r.returncode == 0


def emit_build_error(target, log_name):
    log = os.path.join(BUILD, log_name)
    code = build_failure(log)
    event(error=code, message=f"building {target} failed", log=show(log).replace(os.sep, "/"))


def cmake_build(env, target, log_name, verbose=False, build_dir=BUILD_DIR, link=None, again=False,
                header=None, emit_error=True):
    """Builds `target` under a progress line (Ninja's [done/total]); prints errors and link steps (everything with
    verbose). link=(kind, title): the game's link becomes a stage of its own (_GameLink). False on failure. When Ninja's
    own CMake re-run fails in the game's tree, the tree is configured afresh and built once more."""
    log = os.path.join(BUILD, log_name)
    os.makedirs(BUILD, exist_ok=True)
    cmd = resolve(["cmake", "--build", build_dir, "--target", target], env)
    with open(log, "w", encoding="utf-8") as f, Progress("[build] " + target) as progress:
        if header:
            f.write(header if header.endswith("\n") else header + "\n")
            f.flush()
        game_link = _GameLink(progress, build_dir, *link) if link else None
        if game_link:
            progress.poll = game_link.poll
        proc = subprocess.Popen(cmd, cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
        for line in proc.stdout:
            f.write(line)
            step = _NINJA_STEP.match(line)
            if step:
                verb = step.group(3)
                progress.update(int(step.group(1)), int(step.group(2)),
                                "linking" if verb == "Linking" else "compiling" if verb == "Building" else "")
            if verbose or (_INTERESTING.search(line) and "Wdeprecated" not in line):
                progress.message(line)
        ok = proc.wait() == 0
        progress.poll = None
    if ok and game_link:
        game_link.finish()
    if ok:
        print(progress.summary() if progress.total else "[build] %s up to date" % target)
    else:
        if not verbose:
            show_failure(log)
        if not again and build_dir == BUILD_DIR and "rebuilding 'build.ninja': subcommand failed" in tail(log, 50):
            print("[build] CMake's re-run failed: setting " + show(build_dir) + " up afresh")
            configure(env, build_dir=build_dir, afresh=True)
            return cmake_build(env, target, log_name, verbose, build_dir, link, again=True,
                               header=header, emit_error=emit_error)
        print(f"[build] {target} failed (full log: {show(log)})")
        code = build_failure(log)
        if code == "file_dates":
            print("[build] Ninja kept finding files newer than its own: some are dated after the PC's clock. Check the "
                  "clock and time zone, then build again (files in the folder dated in the future are set to now)")
        if emit_error:
            event(error=code, message=f"building {target} failed", log=show(log).replace(os.sep, "/"))
    return ok


_NINJA_STEP_WORD = re.compile(r"^\[(\d+)/(\d+)\]\s+(\w+)")


def ninja_logged(cmd, log, title):
    """Runs a Ninja command line (android.py / ios.py) with its output in `log` under a progress line `title` ([done/total],
    launcher events; lines with `error:` shown). Returns (built ok, the Progress for its summary())."""
    print("+ " + " ".join(cmd), flush=True)
    with open(log, "w", encoding="utf-8") as f, Progress(title) as progress:
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
        for line in proc.stdout:
            f.write(line)
            step = _NINJA_STEP_WORD.match(line)
            if step:
                progress.update(int(step.group(1)), int(step.group(2)),
                                "linking" if step.group(3) == "Linking" else "compiling")
            elif "error:" in line:
                progress.message(line)
        ok = proc.wait() == 0
    return ok, progress


def build_failure(log):
    """The launcher's name for why a build failed, read from its log."""
    text = tail(log, 400).lower()
    if "no space left" in text or "not enough space" in text or "disk full" in text:
        return "disk_full"
    if "file name too long" in text or "filename too long" in text or "path too long" in text:
        return "path_too_long"
    if "being used by another process" in text or "permission denied" in text or "access is denied" in text:
        return "file_locked"
    if "out of memory" in text or "bad_alloc" in text or "not enough memory" in text:
        return "out_of_memory"
    if "error: downloading '" in text or "hash mismatch, removing" in text:
        return "download_failed"  # FFmpeg, which CMake fetches during the first build of the game (after its retries: 1 to 2 minutes);
        # a wrong or half file is deleted, so the next try downloads it again
    if "still dirty after" in text:
        return "file_dates"  # Ninja re-running CMake for ever: files dated in the future (fix_future_files)
    return "build_failed"
