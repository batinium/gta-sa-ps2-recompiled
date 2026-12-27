#!/usr/bin/env python3
"""Control a running game over its control channel (runtime/ps2_control.h). Works with the window hidden.

The game listens when started with PS2X_CONTROL=1 or PS2X_HIDDEN=1 - e.g. `python tools/run.py 600 test --hidden`.

    python tools/gamectl.py wait                    wait until the game answers (up to --timeout seconds)
    python tools/gamectl.py screenshot out.png      picture incl. the perf overlay (relative paths: from here)
    python tools/gamectl.py press Return [150]      press and release a key (ms held)
    python tools/gamectl.py key W down | key W up   hold / release
    python tools/gamectl.py perf                    the perf overlay's numbers for the last second
    python tools/gamectl.py ctx                     [sa] what the controls think CJ is doing: foot|car|bike|boat|aircraft|menu
    python tools/gamectl.py pad                     [sa] the last pad report: context, buttons (hex, active low), sticks in percent
    python tools/gamectl.py mouse DX DY [POLLS]     [sa] mouse counts per pad poll for the next POLLS polls (hidden runs have no mouse)
    python tools/gamectl.py mlook                   [sa] what the direct mouse look wrote last: camera mode, yaw, pitch (x1000), lock-ons cleared, lock-on searches refused
    python tools/gamectl.py carcam [MS]             [sa] vehicle camera: ms the mouse keeps the view before the game re-centres it (0 = keeps it)
    python tools/gamectl.py driveby                 [sa] mouse drive-by state (0 off, 1 aim button, 2 cheat), task / camera mode, radio wheel steps
    python tools/gamectl.py padhold HEXMASK         [sa] hold pad report bits down on top of the keys (R1 0800, L1 0400, Circle 2000; 0 = release)
    python tools/gamectl.py native [!]OPCODE ARG...  [sa] run one script command: hex opcode, ints, floats (1.5f), 'LABEL' or bare LABEL text, $ = output operand
                                                     e.g. native 009A 4 0 2488.5f -1666.0f 13.3f | native 00BC 'CHEAT1' 3000 1 | native list
    python tools/gamectl.py perfab all 0|1|-1         renderer performance switches off / on / as the environment says (A/B in one run)
    python tools/gamectl.py record start|stop|status  [sa] gameplay video (docs/RECORDING.md); stop answers when the file is finished
    python tools/gamectl.py record dir [FOLDER]      [sa] the recordings folder (record.dir in sa.ini; empty: the default)
    python tools/gamectl.py quit

Key names: letters, digits, F1-F12, Return/Enter, Escape/Esc/Start, Shift/Cross, Space/Square, Triangle (F), Ctrl/Circle,
Backspace/Select, Tab, Up/Down/Left/Right, MouseLeft/MouseRight, WheelUp/WheelDown. Game controls: docs/CONTROLS.md (WASD left stick, IJKL right
stick, F3 perf overlay).
"""
import argparse
import os
import re
import socket
import struct
import sys
import time

DEFAULT_PORT = int(os.environ.get("PS2X_CONTROL_PORT", "47615"))


def send(command, port=DEFAULT_PORT, timeout=70.0):
    """Sends one command line; returns the reply line. Raises OSError when no game is listening."""
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as s:
        # closed without TIME_WAIT: a tool polling every frame (tools/framerate_audit.py at 200+ fps) otherwise ran
        # Windows out of ephemeral ports ("Only one usage of each socket address")
        s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
        s.sendall((command + "\n").encode("utf-8"))
        data = b""
        while not data.endswith(b"\n"):
            chunk = s.recv(4096)
            if not chunk:
                break
            data += chunk
    return data.decode("utf-8", errors="replace").strip()


def send_ok(command, port=DEFAULT_PORT, timeout=70.0):
    """send(), raising RuntimeError('<command> -> <reply>') unless the reply starts with "ok" (the live checks' send)."""
    r = send(command, port, timeout)
    if not r.startswith("ok"):
        raise RuntimeError(command + " -> " + r)
    return r


class Shots:
    """Numbered screenshots of a live check: `shot(name)` sends `screenshot <folder>/NN_<name>.png` (01, 02, ...) through
    `send`; nothing (and no number used) while `folder` is empty. The tool sets `folder` once its arguments are parsed."""

    def __init__(self, send, folder=None):
        self.send, self.folder, self.n = send, folder, 0

    def __call__(self, name):
        if self.folder:
            self.n += 1
            self.send("screenshot " + os.path.join(self.folder, "%02d_%s.png" % (self.n, name)))


def available(port=DEFAULT_PORT):
    try:
        return send("ping", port, timeout=2.0) == "ok"
    except OSError:
        return False


def port_taken(port):
    """True when something listens on the control port already (another game, or a program that does not answer `ping`)."""
    try:
        socket.create_connection(("127.0.0.1", port), timeout=2.0).close()
        return True
    except OSError:
        return False


def wait(port=DEFAULT_PORT, timeout=60.0):
    end = time.time() + timeout
    while time.time() < end:
        if available(port):
            return True
        time.sleep(0.5)
    return False


# ---------------------------------------------------------------------------------------------------- the hidden-run harness
# THE one place a tool starts a hidden game (AGENTS Step 0, docs/HELPERS.md): HiddenGame + the helpers below. A tool never
# copies the executable / data / env / Popen / quit idiom itself.

# what a scratch data copy leaves out by default (never your mods, recordings, backups or captures)
SKIP_DATA = ("mods*", "recordings", "backups", "captures")

# the hidden-run environment of the perf / survey tools (hardware GS at scale 1, the native renderers, a 1920x1080 window)
PERF_ENV = {"PS2X_GS": "hw", "PS2X_HW_SCALE": "1", "SA_NATIVE_WORLD": "1", "SA_NATIVE_VEHICLES": "1", "SA_NATIVE_PEDS": "1",
            "PS2X_CAPTURE_SIZE": "960x672", "PS2X_HIDDEN_WINDOW": "1920x1080"}
# plus the per-draw counters (`perf` gs_verts, `gsdraws`)
DRAW_STATS_ENV = {"SA_DRAW_STATS": "1", "PS2X_HW_DRAW_SOURCES": "1"}


# test saves made by tools/make_test_save.py, kept in the repository (the private test-saves folder: <name>/<card folder>/...: the folder
# is named like the game's own save folder, never mc0/, so the push hook does not take it for a user's card)
TEST_SAVES = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "internal", "test-saves")
CARD_FOLDER = "BASLUS-20946GTA50000"


def test_save_dir(name):
    """The folder of the test save `name` ("outside", "free-roam"); exits with a clear message when it is not there."""
    path = os.path.join(TEST_SAVES, name)
    if not os.path.isdir(os.path.join(path, CARD_FOLDER)):
        sys.exit("error: test save '%s' not found (%s). Make it with: python3 tools/make_test_save.py --exe build/sa --iso ISO "
                 "(the test-saves README); a worktree older than the saves needs a merge of the branch that added them" % (name, path))
    return path


def place_test_save(data, name):
    """Puts the test save `name` into `data`/mc0 (a copy: nothing else of mc0 / mc1 stays, the original is never touched)."""
    import shutil
    src = os.path.join(test_save_dir(name), CARD_FOLDER)
    for card in ("mc0", "mc1"):
        shutil.rmtree(os.path.join(data, card), ignore_errors=True)
    dst = os.path.join(data, "mc0", CARD_FOLDER)
    shutil.copytree(src, dst)
    os.makedirs(os.path.join(data, "mc1"), exist_ok=True)


NEW_GAME_SPOT = (2239.7, -1261.9)  # where CJ stands right after the intro of a new game


def save_verdict(log_text, status=""):
    """What became of the save this run was told to load: "loaded", "refused" (the game says nothing and starts a NEW game, with CJ on
    foot as well) or "unknown". From the run's log ("[mapsave] SAVE LOADED / SAVE REFUSED") and, when given, the `trainer status`
    reply read right after the load: a player at the spot where a new game starts never came out of a save."""
    spot = re.search(r"pos=(-?[\d.]+),(-?[\d.]+)", status)
    if spot and all(abs(float(v) - n) < 5.0 for v, n in zip(spot.groups(), NEW_GAME_SPOT)):
        return "refused"
    if "[mapsave] SAVE REFUSED" in log_text:
        return "refused"
    return "loaded" if "[mapsave] SAVE LOADED" in log_text else "unknown"


def rss_mb(pid):
    """Resident memory of a process in MB (`ps`), None when it cannot be read."""
    import subprocess
    try:
        out = subprocess.check_output(["ps", "-o", "rss=", "-p", str(pid)], text=True).strip()
        return int(out) / 1024.0 if out else None
    except Exception:
        return None


def footprint_mb(pid, timeout=20):
    """macOS: the process's phys_footprint in MB (dirty + compressed + GPU memory it owns), the number that matters on a
    phone. RSS also counts clean file pages (the memory-mapped disc image: it grows as the game reads new sectors, and
    the OS takes it back at will). None when `footprint` gives nothing."""
    import subprocess
    try:
        out = subprocess.check_output(["footprint", "-p", str(pid)], text=True, stderr=subprocess.DEVNULL, timeout=timeout)
        m = re.search(r"phys_footprint:\s*([\d.]+)\s*(KB|MB|GB)", out)
        return float(m.group(1)) * {"KB": 1 / 1024.0, "MB": 1.0, "GB": 1024.0}[m.group(2)] if m else None
    except Exception:
        return None


def add_hidden_args(ap, port, mods=False, keep=True, required=True, data_help="a data dir (cache/ mc0/ mc1/); copied, never written",
                    save=None):
    """--exe --iso --data --port (and --keep, --mods, --save) for a HiddenGame tool's argparse. required=False: the tool checks
    them itself (it has a mode that needs no game, e.g. --selftest). save="outside": the tool starts from that test save by
    default (`--save none` gives the data folder's own mc0 / a new game); pass `save=a.save` on to HiddenGame."""
    ap.add_argument("--exe", required=required, help="the game executable (a quick build or build/final_*/sa)")
    ap.add_argument("--iso", required=required)
    ap.add_argument("--data", required=required, help=data_help)
    ap.add_argument("--port", type=int, default=port)
    if keep:
        ap.add_argument("--keep", action="store_true", help="keep the scratch folder (game.log)")
    ap.add_argument("--save", default=save, help="a test save (outside, free-roam) copied over the run's mc0; "
                    "'none' = the data folder's own cards (default: %s)" % (save or "none"))
    if mods:
        ap.add_argument("--mods", nargs="*", default=[], help="mod folders copied into the copy's mods/")


def split_argv(argv, strict=False):
    """The positional / K=V arguments of the perf tools (ab_setting.py EXE ISO DATA OUT PORT ... K=V): (positional list, dict).
    An absolute path with '=' is neither; strict=True (ab_runtime.py): such a path is positional, and a K=V whose K has a space
    is neither."""
    if strict:
        pos = [a for a in argv if "=" not in a or a.startswith("/")]
        kv = dict(a.split("=", 1) for a in argv if "=" in a and not a.startswith("/") and " " not in a.split("=", 1)[0])
    else:
        pos = [a for a in argv if "=" not in a]
        kv = dict(a.split("=", 1) for a in argv if "=" in a and not a.startswith("/"))
    return pos, kv


def numbers(reply):
    """The `name=number` pairs of a reply (`perf`, `timing` ...) as strings: {'game_fps': '59.8', ...}."""
    return dict(re.findall(r"(\w+)=([-0-9.]+)", reply))


def cleo_shared(reply):
    """The reply of `cleo shared` (the CLEO shared variables that are not zero) as {index: value}."""
    return {int(k): int(v) for k, v in re.findall(r"(\d+)=(-?\d+)", reply)}


def reply_fields(reply, start=0):
    """Every `key=value` word of a reply (the value up to the next space): {'ped': '1a2b', 'pos': '1,2,3'}; start=1 skips
    the first word (the 'ok')."""
    return dict(w.split("=", 1) for w in reply.split()[start:] if "=" in w)


class Checks:
    """The pass / fail lines of a check tool: `check(ok, what)` prints '<indent>ok   what' or '<indent>FAIL what' and
    collects the failures in check.fails."""

    def __init__(self, indent=""):
        self.indent, self.fails = indent, []

    def __call__(self, ok, what):
        print(self.indent + ("ok   " if ok else "FAIL ") + what, flush=True)
        if not ok:
            self.fails.append(what)
        return ok


def until(test, limit):
    """asks test() ten times a second: True once it is true, False after `limit` seconds"""
    end = time.time() + limit
    while time.time() < end:
        if test():
            return True
        time.sleep(0.1)
    return False


def hidden_parser(doc, port, keep=False, save=None):
    """An ArgumentParser with the hidden-run options (add_hidden_args) and the tool's docstring as its description; the tool adds its own."""
    import argparse
    ap = argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_hidden_args(ap, port, keep=keep, save=save)
    return ap


def _bully_build():
    return os.environ.get("BULLY_BUILD_DIR") or os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "bully")


_children = []  # the games this process started: none of them may outlive it


def end_with_parent(proc):
    """`proc` (a subprocess.Popen) is killed when this process ends before stop(): an exception, Ctrl-C, or the SIGTERM / SIGHUP
    of a time limit (which would skip atexit). Not SIGKILL: nothing can run then."""
    import atexit
    import signal
    import threading
    if not _children:
        atexit.register(lambda: [p.kill() for p in _children if p.poll() is None])
        if threading.current_thread() is threading.main_thread():
            for name in ("SIGTERM", "SIGHUP"):
                number = getattr(signal, name, None)
                if number is not None and signal.getsignal(number) == signal.SIG_DFL:  # a tool's own handler stays
                    signal.signal(number, lambda n, _frame: sys.exit(128 + n))
    _children.append(proc)


# One entry for each game the harness starts: the environment its hidden run needs, the variable that names its data folder,
# its control port, where its executable and data folder are when a tool gives none, and the freshness kind (tools/freshness.py).
# game="sa" is the default and behaves as it always did.
PROFILES = {
    "sa": {"env": {"PS2X_HIDDEN": "1", "PS2X_AUDIO_SIM": "1", "SA_SKIP_MOVIES": "1", "SA_NET_MEET": "0", "SA_NET_OPEN": "1",
                  "SA_NET_CREATECJ": "0",  # (free roam's first screen: a check that is about it switches it on)
                  "SA_PRIORITY": "-1"},  # (else the game raises itself above normal, over the player's own programs)
           "data_env": "SA_DATA_DIR", "port": lambda: None, "exe": lambda: None, "data": lambda: None, "fresh": "game"},
    # Bully: its own data folder variable and control port (not San Andreas'), the hardware GS and the control channel on; no SA_* switches
    "bully": {"env": {"PS2X_HIDDEN": "1", "PS2X_CONTROL": "1", "PS2X_GS": "hw", "PS2X_AUDIO_SIM": "1"},
              "data_env": "BULLY_DATA_DIR", "port": lambda: int(os.environ.get("PS2X_CONTROL_PORT") or 47715),
              "exe": lambda: os.path.join(_bully_build(), "bully.exe" if os.name == "nt" else "bully"), "data": lambda: os.environ.get("BULLY_DATA_DIR") or
              os.path.join(_bully_build(), "test-data"), "fresh": "bully"},
}


class HiddenGame:
    """A hidden, silent game (PS2X_HIDDEN, PS2X_AUDIO_SIM, its own control `port`) in a scratch folder (`work`, a new temp
    folder unless given): an ad-hoc signed copy of `exe` and a copy of the data dir without `skip` (never your saves'
    folder itself); `mods` = mod folders copied into the copy's mods/ (read only).

        with HiddenGame(exe, iso, data, port) as g:    # leaving: quit, stop the process, delete the folder (keep=True keeps it)
            g.boot()                                    # wait for the control channel, skip the intro
            g.send("ctx")

    Variants: copy_data=False uses `data` as it is (a folder the tool made, e.g. in `work`); ini= a sa.ini to copy into the
    folder, ini_lines= the lines of one (ini_env=True: also SA_SETTINGS_INI = it, the settings are then never written);
    env= extra environment, unset= variables removed from yours; start=False: g.start() later (fill g.data first); log /
    log_mode: the log file in `work`. How it stops (stop()): `quit` over the channel (quit_timeout; None: no quit), then
    stop="terminate" | "kill" after `grace` s, "wait" (up to grace s for the exit, then kill) or "terminate_wait"
    (terminate, wait up to grace s, kill). kept_note: printed with the folder when it is kept (None: silent).
    The game run in place (ui_audit, settings_roundtrip, game_rotate_check, soak_tour): copy_exe=False starts `exe`
    itself (no copy, no signing) in `cwd` (default: the exe's folder, or `work` when one is given) with `args` (default
    [iso]); with copy_data=False and no `work` there is no scratch folder (`log` is then relative to the current folder)
    and nothing to delete. audio_sim=False: PS2X_AUDIO_SIM is left to the environment.
    save="outside" (or "free-roam"): the run starts from a test save (the private test-saves folder, found from every worktree): a
    COPY of it replaces mc0 / mc1 of the run's own data folder, and boot() / skip_cutscenes() load it through the boot menu
    instead of a new game. A save made OUTSIDE after the opening mission, noon, sunny: start outside with save="outside".
    For daylight pictures lock the weather and the clock (`trainer weather 1`, `trainer time 12 0 freeze`) and wait 10 s
    after a jump (`trainer tp`). A run that starts in an interior (area id not 0) prints a warning (check_area()).
    A binary that is not built from this tree prints one loud line (tools/freshness.py); strict_fresh=True (or SA_FRESH_STRICT=1,
    which tools/release_check.py sets) stops instead.
    game="bully": Bully's profile (PROFILES): exe / iso / data / port may be left out (build/bully/bully, build/bully/test-data,
    47715), its own environment and data folder variable (BULLY_DATA_DIR), its freshness stamp (build/bully/bully_info.json), no
    test save. The test budget and the slot wait are the same as for San Andreas."""

    @classmethod
    def from_cli(cls, doc, port, prefix, **kw):
        """The usual start of a check tool: parses --exe --iso --data --port (add_hidden_args, no --keep), then HiddenGame(...,
        prefix, **kw); `doc` is the tool's docstring."""
        ap = hidden_parser(doc, port, save=kw.pop("save", None))
        a = ap.parse_args()
        return cls(a.exe, a.iso, a.data, a.port, prefix=prefix, save=a.save, **kw)

    def __init__(self, exe=None, iso=None, data=None, port=None, mods=None, env=None, keep=False, prefix="hidden_game_", *, unset=(),
                 skip=SKIP_DATA, copy_data=True, work=None, ini=None, ini_lines=None, ini_env=False, log="game.log",
                 log_mode="w", start=True, stop="terminate", grace=2.0, quit_timeout=5.0, kept_note="scratch:",
                 timeout=30.0, copy_exe=True, cwd=None, args=None, audio_sim=True, save=None, strict_fresh=None, game="sa"):
        import shutil
        import tempfile
        if game not in PROFILES:
            sys.exit("error: no hidden-run profile for game %r (known: %s)" % (game, ", ".join(sorted(PROFILES))))
        prof = PROFILES[game]
        exe, data, port = exe or prof["exe"](), data or prof["data"](), port or prof["port"]()
        if game != "sa" and (save or ini or ini_lines is not None):
            sys.exit("error: game=%r has no test save or sa.ini to place" % game)
        # the game runs with its own scratch folder as the working directory: a relative path would not be found there
        exe, iso, data = (os.path.abspath(p) if p and os.path.exists(p) else p for p in (exe, iso, data))
        if exe and os.path.isfile(exe):  # one loud line when the binary is not built from this tree (SA_FRESH_STRICT=1: stop)
            import freshness
            freshness.guard(prof["fresh"], exe, strict=strict_fresh)
        if mods is not None:
            mods = [os.path.abspath(m) for m in mods]
        if ini:
            ini = os.path.abspath(ini)
        self.exe, self.iso, self.port, self.keep, self.timeout = exe, iso, port, keep, timeout
        self.stop_how, self.grace, self.quit_timeout, self.kept_note = stop, grace, quit_timeout, kept_note
        save = None if save in ("", "none") else save
        self.copy_exe, self.args, self.save = copy_exe, args, save
        if save:
            test_save_dir(save)  # fails early, before anything is copied
            if not copy_data:
                sys.exit("error: save=%r needs copy_data=True (the save goes into the run's own copy of the data folder)" % save)
        in_place = not copy_exe and not copy_data and work is None and ini is None and ini_lines is None
        self.work = None if in_place else (work or tempfile.mkdtemp(prefix=prefix))
        self.cwd = cwd or (self.work if copy_exe else work or os.path.dirname(os.path.abspath(exe)))
        self.data = os.path.join(self.work, "data") if copy_data else data
        if copy_data:
            shutil.copytree(data, self.data, ignore=shutil.ignore_patterns(*skip))
        if save:
            place_test_save(self.data, save)
        if mods is not None:
            os.makedirs(os.path.join(self.data, "mods"), exist_ok=True)
            for m in mods:
                shutil.copytree(m, os.path.join(self.data, "mods", os.path.basename(m.rstrip("/"))))
        self.ini = os.path.join(self.work, "sa.ini") if (ini or ini_lines is not None) else None
        if ini:
            shutil.copy(ini, self.ini)
        elif ini_lines is not None:
            with open(self.ini, "w") as fh:
                fh.write("\n".join(ini_lines) + "\n")
        # San Andreas: no check asks the players' meeting point, nobody is asked before a guest joins, and the trainer works
        self.env = dict(prof["env"], PS2X_CONTROL_PORT=str(port))
        self.env[prof["data_env"]] = self.data
        if not audio_sim:
            del self.env["PS2X_AUDIO_SIM"]
        # Windows runs the exe in place (start()): the sa.ini next to it is the user's, so the scratch one is named instead
        if self.ini and (ini_env or os.name == "nt"):
            self.env["SA_SETTINGS_INI"] = self.ini
        self.env.update(env or {})
        self.unset = tuple(unset)
        self.log_path = os.path.join(self.work, log) if self.work else os.path.abspath(log)
        self.log_mode = log_mode
        self.proc = self.log = None
        if start:
            self.start()

    def start(self):
        """Copies and signs the executable (once per folder) and starts the game. Refuses a control port in use: every command
        would go to that other game, and its answers would be taken for this run's."""
        import shutil
        import subprocess
        if port_taken(self.port):
            print("error: control port %d is in use (another game?); nothing started. Pass another --port." % self.port, flush=True)
            sys.exit(2)
        import test_budget
        test_budget.allow(self.exe)
        copy_exe = self.copy_exe and os.name != "nt"  # Windows runs the exe in place (its DLLs sit next to it)
        game = os.path.join(self.work, "game") if copy_exe else self.exe
        if copy_exe and not os.path.exists(game):
            shutil.copy(self.exe, game)
            if sys.platform == "darwin":
                subprocess.call(["codesign", "-s", "-", "-f", game], stderr=subprocess.DEVNULL, stdout=subprocess.DEVNULL)
        e = dict(os.environ)
        for k in self.unset:  # removed from yours, before the harness's and the caller's env
            e.pop(k, None)
        e.update(self.env)
        self.log = open(self.log_path, self.log_mode)
        self.proc = subprocess.Popen([game] + (self.args if self.args is not None else [self.iso]), cwd=self.cwd, env=e,
                                     stdout=self.log, stderr=subprocess.STDOUT)
        end_with_parent(self.proc)
        return self.proc

    def send(self, command, timeout=None):
        return send(command, self.port, self.timeout if timeout is None else timeout)

    def run(self, *commands):
        """Sends each command; returns the last reply."""
        r = None
        for c in commands:
            r = self.send(c)
        return r

    def perf(self):
        """The `perf` numbers: {'game_fps': '59.8', 'game_ms': ...} (strings)."""
        return numbers(self.send("perf"))

    def wait(self, timeout=600.0):
        """True when the control channel answers within `timeout` s (a hidden run can queue for a game slot first).
        Fails fast: when the game process exits meanwhile (a bad --iso, a crash at start) it prints the last lines of the
        game log and exits with code 2 instead of waiting out the timeout."""
        end = time.time() + timeout
        while time.time() < end:
            if available(self.port):
                if self.lost_port():
                    self.died("another game took control port %d first: the answers are not this run's" % self.port)
                return True
            elif self.lost_port():  # taken or reserved (Windows keeps whole ranges for itself): it will never answer
                self.died("the game could not open control port %d; take another --port (Windows: netsh int ipv4 show excludedportrange tcp)" % self.port)
            proc = getattr(self, "proc", None)  # None: an attach-only object (no game started here)
            if proc is not None and proc.poll() is not None:
                self.died("the game exited with code %s before it answered" % proc.returncode)
            time.sleep(0.5)
        return False

    def lost_port(self):
        """True when this game's log says it could not open its control port (another game started between start() and now)."""
        path = getattr(self, "log_path", None)  # None: an attach-only object
        if not path:
            return False
        try:
            with open(path, errors="replace") as fh:
                return ("cannot listen on 127.0.0.1:%d" % self.port) in fh.read()
        except OSError:
            return False

    def died(self, why, lines=15):
        """Prints `why` and the last `lines` of the game log, ends the run (cleanup of the scratch folder is kept: the log is
        named) and exits with code 2."""
        print("error: " + why, flush=True)
        try:
            self.log.flush()
            with open(self.log_path, errors="replace") as fh:
                tail = fh.read().splitlines()[-lines:]
            print("last lines of %s:\n  %s" % (self.log_path, "\n  ".join(tail) if tail else "(empty)"), flush=True)
        except OSError:
            pass
        self.keep = True
        self.stop_how, self.quit_timeout = "kill", None
        if self.proc is not None and self.proc.poll() is None:
            self.proc.kill()
        sys.exit(2)

    def skip_intro(self, presses=8, key="Shift", gap=1.2, settle=12.0):
        """The intro skip of every tool: `presses` x `key`, then `settle` s for the street."""
        for _ in range(presses):
            self.send("press %s 150" % key)
            time.sleep(gap)
        time.sleep(settle)

    def boot(self, timeout=600.0, fail="game did not answer", **skip):
        """wait() (exits with `fail` when the game never answers), then skip_intro(**skip)."""
        if not self.wait(timeout):
            sys.exit(fail)
        if self.save:
            return self.load_save()
        self.skip_intro(**skip)

    def load_save(self, presses=6, limit=240.0):
        """save=...: the boot menu opens on LOAD GAME when a save is on the card: `presses` x Shift load slot 1 (as
        tools/save_load_check.py), then waits until CJ is on foot and warns when the run is in an interior or the game refused the
        save (CJ is on foot then too, in a new game: save_state()). False when never."""
        time.sleep(3.0)  # the menu starts a NEW game by itself after a while: the presses come right away
        for _ in range(presses):
            self.send("press Shift 150")
            time.sleep(1.2)
        time.sleep(12.0)
        t0 = time.time()
        while time.time() - t0 < limit:
            try:
                if " foot " in " %s " % self.send("ctx", 60.0):
                    time.sleep(6.0)  # the world settles
                    self.check_area()
                    if self.save_state() == "refused":
                        print("WARNING: the game refused the save and started a new game (see [mapsave] in the run's log)", flush=True)
                    self.end_hospital_tour()
                    return True
            except (OSError, TimeoutError):
                pass
            time.sleep(2.0)
        return False

    def end_hospital_tour(self):
        """The test save "outside" was made while the script HELP showed the hospital's three hints (3 x 8 s of WAIT). A load goes on with
        it, and up to 24 s later it gives the controls and the camera back, whatever runs then: a mission's scene that has begun meanwhile
        loses its camera and never ends. Here its waits are cut short until it is through. True when no tour runs (any more)."""
        seen, scripts, kinds = 0x006B1FF0 + 0x1DC, 0x0066B508, (b"help\0", b"HELP\0")  # the script's "tour seen" variable (read in MAIN.SCM), kActiveScripts
        sign = 0x006B1FF0 + 0xA74  # the pickup that starts the tour: 0 until the save's variables are in (a fast computer answers "on foot" before)
        word = lambda data, at=0: int.from_bytes(data[at:at + 4], "little")  # noqa: E731
        try:
            peek = lambda at, n: bytes.fromhex(self.send("peek 0x%x %d" % (at, n), 60.0).split()[1])  # noqa: E731
            for _ in range(120):
                if not word(peek(sign, 4)):
                    time.sleep(0.5)
                    continue
                at = word(peek(scripts, 4))
                while at:
                    s = peek(at, 0xE0)
                    if s[8:13] in kinds:
                        break
                    at = word(s)
                # its position (+0x14) in the part that shows the hints, 0x6C90B8 to 0x6C9110 / 0x6C9178 to 0x6C91D0 of this version
                if word(peek(seen, 4)) or not at or not 0x6C90B8 <= word(s, 0x14) < 0x6C91D0:
                    return True
                self.send("poke 0x%x 00000000" % (at + 0xCC), 60.0)  # when it goes on
                time.sleep(0.1)
        except (OSError, TimeoutError, ValueError, IndexError):  # a build without these commands
            pass
        return False

    def save_state(self):
        """save_verdict() of this run: read it right after load_save(), before the player is moved."""
        with open(self.log_path, errors="replace") as fh:
            return save_verdict(fh.read(), self.send("trainer status", 60.0))

    def area(self):
        """The area id the player is in (`trainer area`: 0 = outside, else an interior); None when it cannot be read."""
        try:
            m = re.search(r"currArea (\d+)", self.send("trainer area", 60.0))
            return int(m.group(1)) if m else None
        except (OSError, TimeoutError):
            return None

    def check_area(self):
        """Prints a warning when the run starts in an interior (area id not 0): the indoor light stays on after a teleport out and
        every daylight picture comes out grey. Start outside with save="outside". Returns the area id."""
        a = self.area()
        if a:
            print("WARNING: the run starts in an interior (area id %d): daylight pictures will be grey; start outside with "
                  'HiddenGame(..., save="outside")' % a, flush=True)
        return a

    def wait_player(self, limit=420.0):
        """Presses Shift until the player ped exists (`trainer status` ped=...); False when there is none after `limit` s."""
        t0 = time.time()
        while time.time() - t0 < limit:
            try:
                self.send("press Shift 150", 100.0)
                r = self.send("trainer status", 100.0)
            except (OSError, TimeoutError):
                continue
            m = re.search(r"ped=([0-9a-f]+)", r)
            if r.startswith("ok") and m and int(m.group(1), 16) != 0:
                if not self.save:  # (a save run checked the area when it loaded)
                    self.check_area()
                return True
            time.sleep(2.0)
        return False

    def camera_bars(self):
        """San Andreas: True while the camera's black bars are asked for (TheCamera + 0x3D), drawn or not (Display > Cutscene black bars)."""
        try:
            return self.send("peek 0x6fe56d 1", 60.0).split()[1:2] == ["01"]
        except (OSError, TimeoutError):
            return False

    def in_cutscene(self):
        """True while a scene's black bars are asked for (camera_bars) or a cutscene's letterbox is on screen: over 90 % of the top and of
        the bottom tenth of a screenshot near black (gameplay is not: the HUD, the sky, the ground). None when no screenshot could be read."""
        if self.camera_bars():
            return True
        path = os.path.join(self.work, "cutscene_probe.png")
        try:
            if not self.send("screenshot " + path, 120).startswith("ok"):
                return None
            from PIL import Image
            img = Image.open(path).convert("L")
        except ImportError:
            print("in_cutscene: Pillow is not installed for this Python, so no cutscene is ever seen to end", file=sys.stderr, flush=True)
            return None
        except (OSError, TimeoutError):
            return None
        w, h = img.size
        band = max(1, h // 10)

        def dark(box):  # share of near-black pixels (the window's edge row may be lit: not a solid test)
            hist = img.crop(box).histogram()
            return sum(hist[:9]) / float(max(1, sum(hist)))

        return dark((0, 0, w, band)) > 0.9 and dark((0, h - band, w, h)) > 0.9

    def skip_cutscenes(self, limit=300.0):
        """A new game (no save): presses Skip (Shift = Cross) until the player is there and no cutscene is on screen.
        False when one is still shown after `limit` s. With save=...: the save is loaded by boot() already (True when CJ is there)."""
        if self.save:
            return self.wait_player(limit)
        if not self.wait_player(limit):
            return False
        t0 = time.time()
        while time.time() - t0 < limit:
            if self.in_cutscene() is False:
                return True
            self.send("press Shift 150")
            time.sleep(2.0)
        return False

    def stop(self):
        """Quits the game and ends the process (see the class comment); safe to call twice."""
        import subprocess
        if self.proc is None:
            return
        if self.quit_timeout:
            try:
                self.send("quit", self.quit_timeout)
            except OSError:
                pass
        if self.stop_how in ("wait", "terminate_wait"):
            if self.stop_how == "terminate_wait":
                self.proc.terminate()
            try:
                self.proc.wait(self.grace)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        else:
            time.sleep(self.grace)
            (self.proc.kill if self.stop_how == "kill" else self.proc.terminate)()
        self.log.close()
        self.proc = None

    def cleanup(self):
        """Deletes the scratch folder, or prints `kept_note` and the folder when kept."""
        import shutil
        if self.work is None:
            return
        if self.keep:
            if self.kept_note:
                print(self.kept_note, self.work)
        else:
            shutil.rmtree(self.work, ignore_errors=True)

    def close(self):
        self.stop()
        self.cleanup()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
        return False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", nargs="+", help="wait | screenshot PATH | press KEY [MS] | key KEY down|up | perf | ctx | pad | mouse DX DY [POLLS] | quit | ping")
    ap.add_argument("--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("--timeout", type=float, default=60.0, help="for wait (s)")
    a = ap.parse_args()
    words = a.command
    if words[0] == "wait":
        ok = wait(a.port, a.timeout)
        print("ok" if ok else "error no game answered")
        sys.exit(0 if ok else 1)
    if words[0] == "screenshot" and len(words) > 1:
        path = os.path.abspath(" ".join(words[1:]))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        words = ["screenshot", path]
    try:
        reply = send(" ".join(words), a.port)
    except OSError as e:
        sys.exit(f"error: no game on 127.0.0.1:{a.port} ({e}); start it with PS2X_CONTROL=1 or tools/run.py --hidden")
    print(reply)
    sys.exit(0 if reply.startswith("ok") else 1)


if __name__ == "__main__":
    main()
