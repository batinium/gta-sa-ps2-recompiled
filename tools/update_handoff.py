#!/usr/bin/env python3
"""The last step of "Update" in the launcher (docs/LAUNCHER.md, "Updating from GitHub").

The launcher has swapped the source tree and now has to rebuild itself, which it cannot do while it runs (Windows locks the
exe). It starts this script and exits. The script:

  1. waits for the launcher's process to end,
  2. builds the launcher from the new source (what start.sh does: python tools/build.py --launcher, or the game's own build tool),
  3. starts the new launcher, which then offers "Update the build" for the game as it always does,
  4. when the build fails: puts the previous source back (<install>.prev, from the journal the swap wrote), starts the
     old launcher, and says so in a note file the launcher shows.

    python3 tools/update_handoff.py --pid N --root INSTALL --exe LAUNCHER --note FILE [--prev DIR] [--build BUILD.PY]

Nothing here touches the player's data: the journal lists only source entries (the protected list is in
src/util/update_apply.cpp). Rolling back by hand: python3 tools/update_handoff.py --rollback-only --root INSTALL
"""
import argparse
import json
import os
import shlex
import shutil
import subprocess
import sys
import time

JOURNAL = ".sa-update-journal.json"


def prev_dir(root):
    root = os.path.abspath(root)
    return os.path.join(os.path.dirname(root), os.path.basename(root) + ".prev")


def _move(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    # A partial cross-device copy cannot be recovered by the swap journal.
    os.rename(src, dst)


def _remove(path):
    if os.path.islink(path) or os.path.isfile(path):
        os.remove(path)
    elif os.path.isdir(path):
        shutil.rmtree(path)


def journal_path_ok(root, rel):
    """Match the source swap's protected paths and refuse linked parent folders."""
    if not isinstance(rel, str) or not rel or any(c in rel for c in ":\\\0") or rel.startswith("/"):
        return False
    parts = rel.split("/")
    if any(p in ("", ".", "..") for p in parts):
        return False
    lower = rel.lower()
    top = parts[0].lower()
    protected = {".git", ".sa-build-dir", ".env", "build", "deps", "python", "disc", "gamefiles", "mods", "logs", "crashes",
                 "captures", "reports", "screenshots", "recordings", "out", "gtasalauncher", "gtasalauncher.app",
                 "gtasalauncher.exe", "gtastorieslauncher", "gtastorieslauncher.app", "gtastorieslauncher.exe",
                 "sa.ini", "launcher.ini", "update_check.json", ".sa-source-stamp", ".sa-source-files", JOURNAL, JOURNAL + ".tmp"}
    if top in protected or top.startswith(("bullylauncher", "generated", "build_", "bundled", "slus_", "sles_", "scus_")):
        return False
    if lower == "third_party/parallel-gs" or lower.startswith("third_party/parallel-gs/"):
        return False
    if any(p.lower() in (".git", "__pycache__", "sa.ini", "vcs.ini", "launcher.ini", "mc0", "mc1") or
           p.lower().startswith("mc0_") or p.lower().endswith("-build-dir") for p in parts):
        return False
    extensions = (".iso", ".bin", ".cue", ".chd", ".sapack", ".bullypack", ".storiespack", ".mcd", ".ps2", ".jks",
                  ".keystore", ".p12", ".p8", ".pem", ".mobileprovision", ".ipa", ".apk", ".aab", ".dmg", ".exe",
                  ".pdb", ".ilk", ".log", ".sha256tmp")
    if parts[-1].lower().endswith(extensions):
        return False
    return not any(os.path.islink(os.path.join(root, *parts[:i])) for i in range(1, len(parts)))


def rollback(root, prev):
    """The same as update::rollbackSwap (src/util/update_apply.cpp): the journal's parked entries go back, the installed ones go.
    Returns (ok, message)."""
    try:
        journal_file = os.path.join(prev, JOURNAL)
        if os.path.islink(prev) or os.path.islink(journal_file) or not os.path.isfile(journal_file):
            return False, "there is no previous version to go back to"
        with open(journal_file, encoding="utf-8") as f:
            journal = json.load(f)
    except (OSError, ValueError):
        return False, "there is no previous version to go back to"
    if not isinstance(journal, dict) or journal.get("state") not in ("swapping", "swapped"):
        return False, "the previous version's journal is invalid"
    parked, installed = journal.get("parked", []), journal.get("installed", [])
    if (not isinstance(parked, list) or not isinstance(installed, list) or not installed or
            not all(journal_path_ok(root, rel) and journal_path_ok(prev, rel) for rel in parked + installed)):
        return False, "the previous version's journal contains an unsafe path"
    try:
        for rel in reversed(installed):
            if rel in parked and not os.path.lexists(os.path.join(prev, rel)):
                continue  # the swap never got to this one: what is in the install is the old entry
            _remove(os.path.join(root, rel))
        for rel in reversed(parked):
            src = os.path.join(prev, rel)
            if not os.path.lexists(src):
                continue
            _remove(os.path.join(root, rel))
            _move(src, os.path.join(root, rel))
        os.remove(journal_file)
    except OSError as e:
        return False, "could not restore the previous source: " + str(e)
    for folder, _dirs, _files in os.walk(prev, topdown=False):  # empty folders only: whatever is left stays for the player
        try:
            os.rmdir(folder)
        except OSError:
            pass
    return True, "went back to " + (journal.get("from") or "the previous version")


def wait_for_exit(pid, seconds):
    """True when the process is gone (or never existed) within `seconds`."""
    if pid <= 0:
        return True
    deadline = time.time() + seconds
    if os.name == "nt":
        import ctypes
        kernel32 = ctypes.windll.kernel32
        handle = kernel32.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
        if not handle:
            return True
        try:
            return kernel32.WaitForSingleObject(handle, int(seconds * 1000)) == 0
        finally:
            kernel32.CloseHandle(handle)
    while time.time() < deadline:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return True
        except PermissionError:
            pass
        time.sleep(0.2)
    return False


def start_launcher(exe, root):
    env = dict(os.environ, SA_UPDATE_JUST_UPDATED="1")
    if env.get("SA_SYNC_INCREMENTAL") == "1":
        # an AppImage: its mount (the compiler the new launcher builds with) stays while the handles this process inherited
        # are open, so the new launcher takes this process's place instead of starting beside it
        os.chdir(root)
        os.execve(exe, [exe], env)
    if sys.platform == "darwin" and exe.endswith(".app"):
        subprocess.Popen(["open", exe], env=env)
    elif os.name == "nt":
        subprocess.Popen([exe], cwd=root, env=env, creationflags=0x00000008 | 0x00000200, close_fds=True,  # DETACHED_PROCESS | NEW_PROCESS_GROUP
                         stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        subprocess.Popen([exe], cwd=root, env=env, start_new_session=True, stdin=subprocess.DEVNULL,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def write_note(path, **fields):
    if not path:
        return
    try:
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            json.dump(fields, f)
    except OSError:
        pass


def output_to_file(path):
    """Everything this script and the build say goes to `path`. The launcher that started it gave it a pipe (every version up to
    0.1.2 does): that pipe breaks when the launcher closes, and the first line said after that would end this script."""
    try:
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o644)
    except OSError:
        fd = os.open(os.devnull, os.O_WRONLY)
    os.dup2(fd, 1)
    os.dup2(fd, 2)
    os.close(fd)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", required=True, help="the install folder (the source tree)")
    ap.add_argument("--pid", type=int, default=0, help="the launcher's process id: wait for it to end")
    ap.add_argument("--exe", default="", help="the launcher to start afterwards (GTASALauncher, .exe, or the .app)")
    ap.add_argument("--fallback", default="", help="started when --exe is not there (an AppImage's own launcher)")
    ap.add_argument("--note", default="", help="a file the new launcher reads once: what happened")
    ap.add_argument("--prev", default="", help="the previous version's folder (default: <root>.prev)")
    ap.add_argument("--rollback-only", action="store_true", help="only put the previous source back")
    ap.add_argument("--no-launch", action="store_true", help="do not start the launcher (tests)")
    ap.add_argument("--build", default="", help="the game's build tool (default: <root>/tools/build.py)")
    ap.add_argument("--build-cmd", default="", help="replaces the launcher build (tests)")
    ap.add_argument("--wait", type=float, default=120.0, help="seconds to wait for the launcher to end")
    a = ap.parse_args(argv)
    root = os.path.abspath(a.root)
    prev = a.prev or prev_dir(root)

    if a.rollback_only:
        ok, message = rollback(root, prev)
        print(message)
        return 0 if ok else 1

    by_launcher = a.pid > 0 and bool(a.note)
    if by_launcher:
        output_to_file(os.path.join(os.path.dirname(os.path.abspath(a.note)), "update_handoff.log"))

    # until something better is known: should this script end half way (the computer goes off), a launcher started by hand is still
    # the old program on the new source, and every version since 0.1.0 says with this note what to do
    write_note(a.note, ok=False, stage="wait", message="The launcher was not rebuilt. Close it, then run start.sh (start-windows.bat) to finish the update.")
    if not wait_for_exit(a.pid, a.wait):
        print("the launcher did not end; nothing was built")
        return 1

    env = dict(os.environ, SA_NO_SLOT="1", PYTHONUTF8="1")
    cmd = [t[1:-1] if len(t) > 1 and t[0] == t[-1] == '"' else t for t in shlex.split(a.build_cmd, posix=False)] if a.build_cmd and os.name == "nt" else \
        shlex.split(a.build_cmd) if a.build_cmd else [sys.executable, "-I", "-X", "utf8", a.build or os.path.join(root, "tools", "build.py"), "--launcher"]
    print("--- building the launcher from the new source ---", flush=True)
    # named here because Windows does not hand on what dup2 changed
    try:
        code = subprocess.call(cmd, cwd=root, env=env, stdin=subprocess.DEVNULL, stdout=1, stderr=2) if by_launcher else subprocess.call(cmd, cwd=root, env=env)
    except OSError as e:
        print("could not start the launcher build: " + str(e), flush=True)
        code = 127
    if code == 0:
        write_note(a.note, ok=True, stage="built", message="The launcher was rebuilt from the new source.", prev=prev if os.path.isdir(prev) else "")
        if a.exe and not a.no_launch:
            start_launcher(a.exe, root)
        return 0

    print("the launcher did not build (exit %d): putting the previous version back" % code, flush=True)
    ok, message = rollback(root, prev)
    if not ok:
        write_note(a.note, ok=False, stage="recovery", message="The launcher did not build. Restoring the previous source failed: " + message)
        return 1
    write_note(a.note, ok=False, stage="build", message="The new version did not build, so the previous one was put back. " + message)
    old = a.exe if os.path.exists(a.exe) else a.fallback
    if old and not a.no_launch and os.path.exists(old):
        start_launcher(old, root)
    return 1


if __name__ == "__main__":
    sys.exit(main())
