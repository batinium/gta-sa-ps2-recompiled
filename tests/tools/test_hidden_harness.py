#!/usr/bin/env python3
"""Unit tests for the hidden-run harness (tools/gamectl.py HiddenGame and its helpers) and tools/headless.py, without a game:
a stand-in "game" (a small Python script) answers the control channel and records what it was started with.

    python3 -m unittest discover -s tests/tools -v       (or: python3 tests/tools/test_hidden_harness.py)
"""
import io
import json
import os
import shutil
import socket
import sys
import tempfile
import time
import unittest
from contextlib import redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools"))
import gamectl  # noqa: E402
import headless  # noqa: E402

# the stand-in game: records argv / cwd / environment in started.json, answers `ping` and `perf`, exits on `quit`
FAKE_GAME = r'''#!/usr/bin/env python3
import json, os, socket, sys
json.dump({"argv": sys.argv, "cwd": os.getcwd(), "env": dict(os.environ)}, open("started.json", "w"))
print("fake game up", flush=True)
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", int(os.environ["PS2X_CONTROL_PORT"]))); s.listen(4)
while True:
    c, _ = s.accept()
    line = c.makefile().readline().strip()
    c.sendall({"ping": b"ok\n", "perf": b"ok game_fps=59.5 game_ms=4.25 name=x\n"}.get(line, b"ok " + line.encode() + b"\n"))
    c.close()
    if line == "quit":
        sys.exit(0)
'''


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="harness_test_")
        self.exe = os.path.join(self.tmp, "fake_game.py")
        with open(self.exe, "w") as f:
            f.write(FAKE_GAME.replace("#!/usr/bin/env python3", "#!" + sys.executable, 1))
        os.chmod(self.exe, 0o755)
        self.data = os.path.join(self.tmp, "userdata")
        for d in ("cache", "mc0", "mods", "mods_old", "recordings", "backups", "captures"):
            os.makedirs(os.path.join(self.data, d))
        with open(os.path.join(self.data, "cache", "x.bin"), "w") as f:
            f.write("x")
        self.mod = os.path.join(self.tmp, "My Mod")
        os.makedirs(self.mod)
        with open(os.path.join(self.mod, "mod.ini"), "w") as f:
            f.write("[mod]\n")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def started(self, g):
        for _ in range(100):
            p = os.path.join(g.work, "started.json")
            if os.path.exists(p) and os.path.getsize(p):
                try:
                    return json.load(open(p))
                except ValueError:
                    pass
            time.sleep(0.05)
        self.fail("the stand-in game never started")


@unittest.skipIf(os.name == "nt", "the stand-in game is a #! script, which Windows cannot start")
class TestHiddenGame(Base):
    def test_default_copy_env_and_cleanup(self):
        port = free_port()
        os.environ["SA_HARNESS_TEST_UNSET"] = "1"
        try:
            with redirect_stdout(io.StringIO()):
                with gamectl.HiddenGame(self.exe, "disc.iso", self.data, port, env={"SA_X": "2"},
                                        unset=("SA_HARNESS_TEST_UNSET",), grace=0.2) as g:
                    self.assertTrue(g.wait(10.0))
                    info = self.started(g)
                    self.assertEqual(g.perf(), {"game_fps": "59.5", "game_ms": "4.25"})
                    self.assertEqual(g.run("a", "b"), "ok b")
                    work, names = g.work, sorted(os.listdir(g.data))
        finally:
            os.environ.pop("SA_HARNESS_TEST_UNSET", None)
        e = info["env"]
        self.assertEqual(info["argv"][1:], ["disc.iso"])
        self.assertEqual(os.path.realpath(info["cwd"]), os.path.realpath(work))
        self.assertEqual((e["PS2X_HIDDEN"], e["PS2X_AUDIO_SIM"], e["SA_SKIP_MOVIES"], e["PS2X_CONTROL_PORT"], e["SA_X"]),
                         ("1", "1", "1", str(port), "2"))
        self.assertNotIn("SA_HARNESS_TEST_UNSET", e)
        self.assertNotIn("SA_SETTINGS_INI", e)
        # the copy: no mods* / recordings / backups / captures, the cache is there; no mods/ when mods is None
        data = e["SA_DATA_DIR"]
        self.assertEqual(data, os.path.join(work, "data"))
        self.assertEqual(names, ["cache", "mc0"])
        self.assertFalse(os.path.exists(work), "the scratch folder is deleted on leaving")

    def test_mods_ini_keep_and_skip(self):
        port = free_port()
        out = io.StringIO()
        with redirect_stdout(out):
            g = gamectl.HiddenGame(self.exe, "disc.iso", self.data, port, mods=[self.mod], keep=True, skip=("mods*", "recordings"),
                                   ini_lines=["a=1", "b=2"], ini_env=True, stop="wait", grace=5.0, log="run.log", start=False)
            self.assertIsNone(g.proc)
            names = sorted(os.listdir(g.data))
            g.start()
            self.assertTrue(g.wait(10.0))
            info = self.started(g)
            g.close()
        self.assertEqual(names, ["backups", "cache", "captures", "mc0", "mods"])
        self.assertEqual(os.listdir(os.path.join(g.data, "mods")), ["My Mod"])
        self.assertEqual(open(g.ini).read(), "a=1\nb=2\n")
        self.assertEqual(info["env"]["SA_SETTINGS_INI"], g.ini)
        self.assertIn("fake game up", open(os.path.join(g.work, "run.log")).read())
        self.assertIn("scratch: " + g.work, out.getvalue())
        self.assertTrue(os.path.isdir(g.work))
        shutil.rmtree(g.work)

    def test_given_folder_and_stop_modes(self):
        work = os.path.join(self.tmp, "work")
        os.makedirs(work)
        for how in ("kill", "terminate", "terminate_wait"):
            port = free_port()
            g = gamectl.HiddenGame(self.exe, "disc.iso", self.data, port, copy_data=False, work=work, keep=True, kept_note=None,
                                   stop=how, grace=0.2, quit_timeout=None, log_mode="a")
            self.assertEqual(g.env["SA_DATA_DIR"], self.data)
            self.assertTrue(g.wait(10.0))
            g.stop()
            g.stop()  # twice is harmless
            self.assertIsNone(g.proc)
            g.cleanup()
        self.assertEqual(open(os.path.join(work, "game.log")).read().count("fake game up"), 3)
        self.assertFalse(os.path.exists(os.path.join(work, "data")))

    def test_in_place_run(self):
        # the exe run where it is (no copy, no scratch folder): cwd = its folder, args as given, log where asked
        port = free_port()
        log = os.path.join(self.tmp, "logs", "in_place.log")
        os.makedirs(os.path.dirname(log))
        os.environ["SA_HARNESS_TEST_UNSET"] = "mine"
        try:
            g = gamectl.HiddenGame(self.exe, "disc.iso", self.data, port, copy_data=False, copy_exe=False,
                                   args=["disc.iso", "."], log=log, audio_sim=False, stop="wait", grace=5.0,
                                   env={"PS2X_CONTROL": "1", "SA_HARNESS_TEST_UNSET": "the caller's"},
                                   unset=("SA_HARNESS_TEST_UNSET",))
        finally:
            os.environ.pop("SA_HARNESS_TEST_UNSET", None)
        self.assertIsNone(g.work)
        self.assertTrue(g.wait(10.0))
        p = os.path.join(self.tmp, "started.json")
        for _ in range(100):
            if os.path.exists(p) and os.path.getsize(p):
                break
            time.sleep(0.05)
        info = json.load(open(p))
        g.close()  # nothing to delete
        self.assertEqual(info["argv"][0], self.exe)
        self.assertEqual(info["argv"][1:], ["disc.iso", "."])
        self.assertEqual(os.path.realpath(info["cwd"]), os.path.realpath(self.tmp))
        e = info["env"]
        self.assertEqual((e["SA_DATA_DIR"], e["PS2X_CONTROL"]), (self.data, "1"))
        self.assertEqual(e.get("PS2X_AUDIO_SIM"), os.environ.get("PS2X_AUDIO_SIM"), "audio_sim=False: left to yours")
        self.assertEqual(e["SA_HARNESS_TEST_UNSET"], "the caller's", "unset removes yours, not the caller's env")
        self.assertIn("fake game up", open(log).read())
        self.assertTrue(os.path.isdir(self.data))

    def test_wait_fails_without_game(self):
        g = gamectl.HiddenGame.__new__(gamectl.HiddenGame)
        g.port = free_port()
        self.assertFalse(g.wait(0.6))


class TestHelpers(unittest.TestCase):
    def test_split_argv(self):
        argv = ["exe", "/a=b/iso", "out.json", "SECS=3", "INI=x.ini", "perfab all 0", "setting a=1"]
        self.assertEqual(gamectl.split_argv(argv), (["exe", "out.json", "perfab all 0"],
                                                    {"SECS": "3", "INI": "x.ini", "setting a": "1"}))
        self.assertEqual(gamectl.split_argv(argv, strict=True), (["exe", "/a=b/iso", "out.json", "perfab all 0"],
                                                                 {"SECS": "3", "INI": "x.ini"}))

    def test_reply_parsers(self):
        self.assertEqual(gamectl.numbers("ok game_fps=60.0 ms=-1.5 name=abc"), {"game_fps": "60.0", "ms": "-1.5"})
        self.assertEqual(gamectl.reply_fields("ok a=1 b=x=y c"), {"a": "1", "b": "x=y"})
        self.assertEqual(gamectl.reply_fields("k=v a=1", 1), {"a": "1"})

    def test_checks(self):
        c = gamectl.Checks("  ")
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertTrue(c(True, "one"))
            self.assertFalse(c(False, "two"))
        self.assertEqual(out.getvalue(), "  ok   one\n  FAIL two\n")
        self.assertEqual(c.fails, ["two"])

    def test_add_hidden_args(self):
        import argparse
        ap = argparse.ArgumentParser()
        gamectl.add_hidden_args(ap, 48661, keep=False, required=False)
        a = ap.parse_args([])
        self.assertEqual((a.exe, a.port), (None, 48661))
        self.assertFalse(hasattr(a, "keep"))
        ap = argparse.ArgumentParser()
        gamectl.add_hidden_args(ap, 48662, mods=True)
        a = ap.parse_args(["--exe", "e", "--iso", "i", "--data", "d", "--keep", "--mods", "m1"])
        self.assertEqual((a.keep, a.mods), (True, ["m1"]))


@unittest.skipUnless(headless.compiler(), "no C++ compiler")
class TestHeadless(unittest.TestCase):
    def test_build_test_incremental(self):
        tmp = tempfile.mkdtemp(prefix="headless_test_", dir=os.path.join(REPO, "build") if os.path.isdir(os.path.join(REPO, "build")) else None)
        try:
            src = os.path.join(tmp, "t.cpp")
            open(src, "w").write("int main() { return 3; }\n")
            rel = os.path.relpath(src, headless.ROOT)
            out = io.StringIO()
            with redirect_stdout(out):
                exe = headless.build_test("t_check", [rel], out_dir=tmp, label="t-check")
                again = headless.build_test("t_check", [rel], out_dir=tmp, label="t-check", deps=["no/such/header.h"])
            self.assertEqual(exe, again)
            self.assertEqual(out.getvalue().count("[t-check] building: " + rel), 1, "the second build is skipped")
            import subprocess
            self.assertEqual(subprocess.call([exe]), 3)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
