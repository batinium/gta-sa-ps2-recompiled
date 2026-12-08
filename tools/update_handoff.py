#!/usr/bin/env python3
"""The last step of "Update" in the launcher (docs/LAUNCHER.md, "Updating from GitHub").

The launcher has swapped the source tree and now has to rebuild itself, which it cannot do while it runs (Windows locks the
exe). It starts this script and exits. The script:

  1. waits for the launcher's process to end,
  2. builds the launcher from the new source (what start.sh does: python tools/build.py --launcher),
  3. starts the new launcher, which then offers "Update the build" for the game as it always does,
  4. when the build fails: puts the previous source back (<install>.prev, from the journal the swap wrote), starts the
     old launcher, and says so in a note file the launcher shows.

    python3 tools/update_handoff.py --pid N --root INSTALL --exe LAUNCHER --note FILE [--prev DIR]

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
    try:
        os.rename(src, dst)
    except OSError:
        if os.path.isdir(src) and not os.path.islink(src):
            shutil.copytree(src, dst, symlinks=True)
            shutil.rmtree(src)
        else:
            shutil.copy2(src, dst, follow_symlinks=False)
            os.remove(src)


def _remove(path):
    if os.path.islink(path) or os.path.isfile(path):
        os.remove(path)
    elif os.path.isdir(path):
        shutil.rmtree(path)


def rollback(root, prev):
    """The same as update::rollbackSwap (src/util/update_apply.cpp): the journal's parked entries go back, the installed ones go.
    Returns (ok, message)."""
    try:
        with open(os.path.join(prev, JOURNAL), encoding="utf-8") as f:
            journal = json.load(f)
    except (OSError, ValueError):
        return False, "there is no previous version to go back to"
    parked, installed = journal.get("parked", []), journal.get("installed", [])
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
    try:
        os.remove(os.path.join(prev, JOURNAL))
    except OSError:
        pass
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
    if sys.platform == "darwin" and exe.endswith(".app"):
        subprocess.Popen(["open", exe], env=env)
    elif os.name == "nt":
        subprocess.Popen([exe], cwd=root, env=env, creationflags=0x00000008 | 0x00000200, close_fds=True)  # DETACHED_PROCESS | NEW_PROCESS_GROUP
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


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", required=True, help="the install folder (the source tree)")
    ap.add_argument("--pid", type=int, default=0, help="the launcher's process id: wait for it to end")
    ap.add_argument("--exe", default="", help="the launcher to start afterwards (GTASALauncher, .exe, or the .app)")
    ap.add_argument("--note", default="", help="a file the new launcher reads once: what happened")
    ap.add_argument("--prev", default="", help="the previous version's folder (default: <root>.prev)")
    ap.add_argument("--rollback-only", action="store_true", help="only put the previous source back")
    ap.add_argument("--no-launch", action="store_true", help="do not start the launcher (tests)")
    ap.add_argument("--build-cmd", default="", help="replaces the launcher build (tests)")
    ap.add_argument("--wait", type=float, default=120.0, help="seconds to wait for the launcher to end")
    a = ap.parse_args(argv)
    root = os.path.abspath(a.root)
    prev = a.prev or prev_dir(root)

    if a.rollback_only:
        ok, message = rollback(root, prev)
        print(message)
        return 0 if ok else 1

    if not wait_for_exit(a.pid, a.wait):
        write_note(a.note, ok=False, stage="wait", message="The launcher did not close. Close it, then run start.sh (start-windows.bat) to finish the update.")
        print("the launcher did not end; nothing was built")
        return 1

    env = dict(os.environ, SA_NO_SLOT="1", PYTHONUTF8="1")
    cmd = shlex.split(a.build_cmd) if a.build_cmd else [sys.executable, "-I", os.path.join(root, "tools", "build.py"), "--launcher"]
    print("--- building the launcher from the new source ---", flush=True)
    code = subprocess.call(cmd, cwd=root, env=env)
    if code == 0:
        write_note(a.note, ok=True, stage="built", message="The launcher was rebuilt from the new source.", prev=prev if os.path.isdir(prev) else "")
        if a.exe and not a.no_launch:
            start_launcher(a.exe, root)
        return 0

    print("the launcher did not build (exit %d): putting the previous version back" % code, flush=True)
    ok, message = rollback(root, prev)
    write_note(a.note, ok=False, stage="build", message="The new version did not build, so the previous one was put back. " + (message if ok else "Rolling back failed: " + message))
    if a.exe and not a.no_launch and os.path.exists(a.exe):
        start_launcher(a.exe, root)
    return 1


if __name__ == "__main__":
    sys.exit(main())
