#!/usr/bin/env python3
"""Headless test of tools/deploy.py on a fake build and a fake play_release (dummy files in a temporary folder: the real
build/play_release is never touched). Checks: dry run changes nothing; a deploy keeps .prev_ copies, replaces both binaries
and build_info.json byte for byte, leaves the settings alone; a repeat in the same minute, a missing source or destination, a
source without an inputs_hash and a running game are refused.
Usage: python3 tools/deploy_check.py"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
DEPLOY = os.path.join(HERE, "deploy.py")
failed = []
EMPTY_ROOT = tempfile.mkdtemp(prefix="sa_deploy_root_")


def check(name, ok):
    print("[%s] %s" % ("ok" if ok else "FAIL", name))
    if not ok:
        failed.append(name)


def deploy(*args):
    # never let a test see the real repo's launcher_state.json (it would overwrite the real build/sa): default to an empty root
    if "--root" not in args:
        args = args + ("--root", EMPTY_ROOT)
    r = subprocess.run([sys.executable, DEPLOY] + list(args), capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def put(path, text):
    with open(path, "w") as f:
        f.write(text)


def read(path):
    with open(path) as f:
        return f.read()


def main():
    tmp = tempfile.mkdtemp(prefix="sa_deploy_")
    try:
        src, dst = os.path.join(tmp, "src"), os.path.join(tmp, "dst")
        os.makedirs(src)
        os.makedirs(dst)
        put(os.path.join(src, "sa"), "new binary")
        put(os.path.join(src, "build_info.json"), json.dumps({"inputs_hash": "ab" * 32, "opt": "fake"}))
        for n, t in (("sa", "old sa"), ("sa_play", "old play"), ("build_info.json", "{}"), ("sa.ini", "settings")):
            put(os.path.join(dst, n), t)
        before = sorted(os.listdir(dst))

        rc, out = deploy(src, "--dest", dst, "--dry-run")
        check("dry run succeeds and changes nothing", rc == 0 and sorted(os.listdir(dst)) == before and read(dst + "/sa_play") == "old play")
        rc, out = deploy(src, "--dest", dst, "--stamp", "000001-0000")
        check("deploy succeeds", rc == 0)
        check("both binaries replaced", read(dst + "/sa") == "new binary" and read(dst + "/sa_play") == "new binary")
        check("build_info.json copied with the hash", json.loads(read(dst + "/build_info.json"))["inputs_hash"] == "ab" * 32)
        check(".prev_ copies kept", read(dst + "/sa_play.prev_000001-0000") == "old play" and read(dst + "/sa.prev_000001-0000") == "old sa"
              and read(dst + "/build_info.json.prev_000001-0000") == "{}")
        check("settings untouched", read(dst + "/sa.ini") == "settings")
        check("no temporary files left", not [n for n in os.listdir(dst) if ".tmp" in n])
        rc, out = deploy(src, "--dest", dst, "--stamp", "000001-0000")
        check("same stamp twice is refused", rc == 1 and "refused" in out)
        rc, out = deploy(os.path.join(tmp, "nope"), "--dest", dst)
        check("missing source is refused", rc == 1 and "source folder missing" in out)
        rc, out = deploy(src, "--dest", os.path.join(tmp, "nodst"))
        check("missing destination is refused (and not created)", rc == 1 and not os.path.exists(os.path.join(tmp, "nodst")))
        nohash = os.path.join(tmp, "nohash")
        os.makedirs(nohash)
        put(nohash + "/sa", "x")
        put(nohash + "/build_info.json", "{}")
        rc, out = deploy(nohash, "--dest", dst, "--stamp", "000002-0000")
        check("source without inputs_hash is refused", rc == 1 and "inputs_hash" in out)
        # launcher targets: the launcher runs <root>/build/sa, not the destination
        root = os.path.join(tmp, "root")
        os.makedirs(root + "/build")
        put(root + "/build/sa", "stale launcher exe")
        put(root + "/build/build_info.json", "{}")
        put(root + "/build/launcher_state.json", json.dumps({"build": {"exe": "build/sa"}}))
        rc, out = deploy(src, "--dest", dst, "--root", root, "--dry-run", "--stamp", "000004-0000")
        check("dry run lists the launcher exe and changes nothing", rc == 0 and "launcher runs" in out and "build/sa" in out
              and read(root + "/build/sa") == "stale launcher exe" and not os.path.exists(root + "/build/sa.prev_000004-0000"))
        rc, out = deploy(src, "--dest", dst, "--root", root, "--stamp", "000004-0000")
        check("launcher exe + build_info updated, .prev_ kept", rc == 0 and read(root + "/build/sa") == "new binary"
              and read(root + "/build/sa.prev_000004-0000") == "stale launcher exe"
              and json.loads(read(root + "/build/build_info.json"))["inputs_hash"] == "ab" * 32
              and read(root + "/build/build_info.json.prev_000004-0000") == "{}")
        check("prints 'launcher will run commit'", "launcher will run commit" in out and "sha1 after" in out)
        put(dst + "/launcher_state.json", json.dumps({"build": {"exe": "build/nofolder/sa"}}))
        rc, out = deploy(src, "--dest", dst, "--root", root, "--stamp", "000005-0000")
        check("launcher exe folder missing is refused", rc == 1 and "launcher exe folder missing" in out)
        os.remove(dst + "/launcher_state.json")
        os.remove(root + "/build/launcher_state.json")
        script = os.path.join(dst, "sa_play")
        put(script, "#!/bin/sh\nsleep 30\n")
        os.chmod(script, 0o755)
        proc = subprocess.Popen([script])
        time.sleep(1)
        try:
            rc, out = deploy(src, "--dest", dst, "--stamp", "000003-0000")
            check("a game running from the destination is refused", rc == 1 and "running" in out)
        finally:
            proc.kill()
            proc.wait()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    shutil.rmtree(EMPTY_ROOT, ignore_errors=True)
    print("FAILED: %s" % ", ".join(failed) if failed else "all ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
