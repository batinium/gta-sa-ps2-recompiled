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


def add_hidden_args(ap, port, mods=False, keep=True, required=True, data_help="a data dir (cache/ mc0/ mc1/); copied, never written"):
    """--exe --iso --data --port (and --keep, --mods) for a HiddenGame tool's argparse. required=False: the tool checks them
    itself (it has a mode that needs no game, e.g. --selftest)."""
    ap.add_argument("--exe", required=required, help="the game executable (a quick build or build/final_*/sa)")
    ap.add_argument("--iso", required=required)
    ap.add_argument("--data", required=required, help=data_help)
    ap.add_argument("--port", type=int, default=port)
    if keep:
        ap.add_argument("--keep", action="store_true", help="keep the scratch folder (game.log)")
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
    and nothing to delete. audio_sim=False: PS2X_AUDIO_SIM is left to the environment."""

    def __init__(self, exe, iso, data, port, mods=None, env=None, keep=False, prefix="hidden_game_", *, unset=(),
                 skip=SKIP_DATA, copy_data=True, work=None, ini=None, ini_lines=None, ini_env=False, log="game.log",
                 log_mode="w", start=True, stop="terminate", grace=2.0, quit_timeout=5.0, kept_note="scratch:",
                 timeout=30.0, copy_exe=True, cwd=None, args=None, audio_sim=True):
        import shutil
        import tempfile
        # the game runs with its own scratch folder as the working directory: a relative path would not be found there
        exe, iso, data = (os.path.abspath(p) if p and os.path.exists(p) else p for p in (exe, iso, data))
        if mods is not None:
            mods = [os.path.abspath(m) for m in mods]
        if ini:
            ini = os.path.abspath(ini)
        self.exe, self.iso, self.port, self.keep, self.timeout = exe, iso, port, keep, timeout
        self.stop_how, self.grace, self.quit_timeout, self.kept_note = stop, grace, quit_timeout, kept_note
        self.copy_exe, self.args = copy_exe, args
        in_place = not copy_exe and not copy_data and work is None and ini is None and ini_lines is None
        self.work = None if in_place else (work or tempfile.mkdtemp(prefix=prefix))
        self.cwd = cwd or (self.work if copy_exe else work or os.path.dirname(os.path.abspath(exe)))
        self.data = os.path.join(self.work, "data") if copy_data else data
        if copy_data:
            shutil.copytree(data, self.data, ignore=shutil.ignore_patterns(*skip))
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
        self.env = {"SA_DATA_DIR": self.data, "PS2X_HIDDEN": "1", "PS2X_AUDIO_SIM": "1", "PS2X_CONTROL_PORT": str(port),
                    "SA_SKIP_MOVIES": "1"}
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
        """Copies and signs the executable (once per folder) and starts the game."""
        import shutil
        import subprocess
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
                return True
            proc = getattr(self, "proc", None)  # None: an attach-only object (no game started here)
            if proc is not None and proc.poll() is not None:
                self.died("the game exited with code %s before it answered" % proc.returncode)
            time.sleep(0.5)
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
        self.skip_intro(**skip)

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
                return True
            time.sleep(2.0)
        return False

    def in_cutscene(self):
        """True while a cutscene's letterbox is on screen: over 90 % of the top and of the bottom tenth of a screenshot near
        black (gameplay is not: the HUD, the sky, the ground). None when no screenshot could be read."""
        path = os.path.join(self.work, "cutscene_probe.png")
        try:
            if not self.send("screenshot " + path, 120).startswith("ok"):
                return None
            from PIL import Image
            img = Image.open(path).convert("L")
        except (OSError, TimeoutError, ImportError):
            return None
        w, h = img.size
        band = max(1, h // 10)

        def dark(box):  # share of near-black pixels (the window's edge row may be lit: not a solid test)
            hist = img.crop(box).histogram()
            return sum(hist[:9]) / float(max(1, sum(hist)))

        return dark((0, 0, w, band)) > 0.9 and dark((0, h - band, w, h)) > 0.9

    def skip_cutscenes(self, limit=300.0):
        """A new game (no save): presses Skip (Shift = Cross) until the player is there and no cutscene is on screen.
        False when one is still shown after `limit` s."""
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
