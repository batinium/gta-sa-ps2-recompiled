#!/usr/bin/env python3
"""tools/sa_paths.py (the data home) and tools/phone.py's install, on folders made here (no game data, never the
player's own data home: SA_HOME_DEFAULT points into a temporary folder).

    python3 tests/tools/test_sa_paths.py        (exit code 1 on failure)
"""
import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
import zipfile

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools")
sys.path.insert(0, TOOLS)
import sa_paths as sp  # noqa: E402


def touch(path, data=b"x"):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


class Resolver(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        t = self.tmp.name
        self.default = os.path.join(t, "default")
        self.root = os.path.join(t, "src")
        os.makedirs(os.path.join(self.root, "tools"))
        self.env = {"SA_HOME_DEFAULT": self.default, "HOME": t, "LOCALAPPDATA": t}

    def tearDown(self):
        self.tmp.cleanup()

    def r(self, **extra):
        return sp.resolve(dict(self.env, **extra), self.root)

    def test_new_source_without_git_uses_default_home(self):
        p = self.r()
        self.assertEqual(p["mode"], "new")
        self.assertEqual(p["build"], self.default)
        self.assertEqual(p["data"], os.path.join(self.default, "data"))
        self.assertEqual(p["generated"], os.path.join(self.default, "generated-sa"))

    def test_git_checkout_by_hand_keeps_build(self):
        os.makedirs(os.path.join(self.root, ".git"))
        p = self.r()
        self.assertEqual(p["mode"], "legacy")
        self.assertEqual(p["build"], os.path.join(self.root, "build"))

    def test_legacy_layout_is_kept(self):
        touch(os.path.join(self.root, "build", "sa.ini"))
        p = self.r()
        self.assertEqual(p["mode"], "legacy")
        self.assertEqual(p["build"], os.path.join(self.root, "build"))
        self.assertTrue(p["data"].endswith(os.path.join("GTASARecomp", "SA")))

    def test_legacy_build_pointer(self):
        elsewhere = os.path.join(self.tmp.name, "elsewhere", "SA-build")  # an absolute path of this system ("/x" is not one on Windows)
        touch(os.path.join(self.root, ".sa-build-dir"), elsewhere.encode() + b"\n")
        self.assertEqual(self.r()["build"], elsewhere)

    def test_env_wins_over_legacy(self):
        touch(os.path.join(self.root, "build", "sa.ini"))
        home = os.path.join(self.tmp.name, "h")
        p = self.r(SA_HOME=home)
        self.assertEqual((p["mode"], p["build"], p["data"]), ("env", home, os.path.join(home, "data")))

    def test_set_up_default_wins_over_legacy(self):
        touch(os.path.join(self.root, "build", "sa.ini"))
        sp.init_home(self.default)
        self.assertEqual(self.r()["mode"], "home")

    def test_setting_pointer(self):
        other = os.path.join(self.tmp.name, "other")
        sp.set_location(other, self.env)
        p = self.r()
        self.assertEqual((p["mode"], p["home"]), ("setting", other))
        sp.reset_location(self.env)
        self.assertEqual(self.r()["mode"], "new")

    def test_overrides(self):
        d, b = os.path.join(self.tmp.name, "d"), os.path.join(self.tmp.name, "b")
        p = self.r(SA_DATA_DIR=d, SA_BUILD_DIR=b)
        self.assertEqual((p["data"], p["build"]), (d, b))

    def test_migrate_copies_never_overwrites_or_deletes(self):
        b = os.path.join(self.root, "build")
        touch(os.path.join(b, "sa.ini"), b"iso=/x.iso\n")
        touch(os.path.join(b, "logs", "game-1.log"))
        touch(os.path.join(b, "screenshots", "a.png"))
        touch(os.path.join(self.root, "generated-sa", "ee", "register_functions.cpp"))
        data = os.path.join(self.tmp.name, "olddata")
        touch(os.path.join(data, "mc0", "BASLUS-20946GTA50000", "save"), b"card")
        touch(os.path.join(data, "mods", "car.dff"))
        env = dict(self.env, SA_DATA_DIR=data)
        target = self.default
        touch(os.path.join(target, "sa.ini"), b"mine\n")  # already there: kept
        plan = sp.migration_plan(env=env, root=self.root)
        self.assertEqual(plan["problem"], "")
        dry = sp.migrate(dry_run=True, env=env, root=self.root, log=lambda *_: None)
        self.assertTrue(dry["ok"])
        self.assertFalse(os.path.exists(os.path.join(target, "data")))
        res = sp.migrate(env=env, root=self.root, log=lambda *_: None)
        self.assertTrue(res["ok"])
        with open(os.path.join(target, "sa.ini"), "rb") as f:
            self.assertEqual(f.read(), b"mine\n")
        with open(os.path.join(target, "data", "mc0", "BASLUS-20946GTA50000", "save"), "rb") as f:
            self.assertEqual(f.read(), b"card")
        for p in ("logs/game-1.log", "screenshots/a.png", "generated-sa/ee/register_functions.cpp", "data/mods/car.dff",
                  sp.MARKER):
            self.assertTrue(os.path.isfile(os.path.join(target, p)), p)
        # nothing deleted
        self.assertTrue(os.path.isfile(os.path.join(b, "sa.ini")))
        self.assertTrue(os.path.isfile(os.path.join(data, "mc0", "BASLUS-20946GTA50000", "save")))
        # and the resolver now names the data home, even with build/ still there
        self.assertEqual(sp.resolve(self.env, self.root)["mode"], "home")

    def test_migrate_refuses_git_tree_and_full_drive(self):
        os.makedirs(os.path.join(self.root, ".git"))
        plan = sp.migration_plan(env=self.env, root=self.root, to=os.path.join(self.root, "inside"))
        self.assertIn("git", plan["problem"])
        touch(os.path.join(self.root, "build", "sa.ini"))
        real = sp.free_bytes
        sp.free_bytes = lambda _p: 10
        try:
            self.assertIn("free", sp.migration_plan(env=self.env, root=self.root)["problem"])
        finally:
            sp.free_bytes = real

    def test_copy_disc_and_repo_check(self):
        iso = os.path.join(self.tmp.name, "disc.iso")
        touch(iso, b"\0" * 4096)
        env = dict(self.env, SA_HOME=os.path.join(self.tmp.name, "h"))
        out = sp.copy_disc(iso, env=env, root=self.root, log=lambda *_: None)
        self.assertTrue(out["ok"] and out["copied"])
        self.assertTrue(os.path.isfile(os.path.join(self.tmp.name, "h", "disc", "disc.iso")))
        self.assertTrue(os.path.isfile(iso))  # the original stays
        touch(os.path.join(self.root, "build", "iso", "x.iso"))
        touch(os.path.join(self.root, "build", "elf", "SLUS_209.46"))
        touch(os.path.join(self.root, "generated-sa", "ee", "a.cpp"))
        found = [os.path.relpath(f, self.root) for f in sp.repo_game_files(self.root)]
        self.assertIn("generated-sa", found)
        self.assertIn(os.path.join("build", "iso", "x.iso"), found)
        self.assertIn(os.path.join("build", "elf", "SLUS_209.46"), found)


class AppImageSource(unittest.TestCase):
    """Whose source an AppImage's start leaves in the data home (GitHub #60: a preview kept 0.1.2's, whose build had failed)."""

    def test_newer_version_wins_and_a_preview_is_one(self):
        for have, image, replaced in (("0.1.2", "0.1.3", True), ("0.1.2", "0.1.3-preview1", True), ("0.1.3-preview1", "0.1.3", True),
                                      ("0.1.3-preview1", "0.1.3-preview2", True), ("0.1.4", "0.1.3", False), ("0.1.4", "0.1.4-preview1", False)):
            with self.subTest(have=have, image=image), tempfile.TemporaryDirectory() as t:
                for folder, version in (("have", have), ("image", image)):
                    touch(os.path.join(t, folder, "VERSION"), version.encode())
                    touch(os.path.join(t, folder, "tools", "a.py"), folder.encode())
                sp._sync_incremental(os.path.join(t, "image"), os.path.join(t, "have"), lambda line: None)
                with open(os.path.join(t, "have", "tools", "a.py"), "rb") as f:
                    self.assertEqual(f.read(), b"image" if replaced else b"have")


class Phone(unittest.TestCase):
    """phone.py install against a stand-in adb (SA_ADB): what it would run, never a real phone."""

    def test_install_dry_run_and_mismatch(self):
        with tempfile.TemporaryDirectory() as t:
            log = os.path.join(t, "adb.log")
            adb = os.path.join(t, "adb.py")
            with open(adb, "w") as f:  # a Python script: an sh script is not a program on Windows
                f.write("import sys\n"
                        "args = ' '.join(sys.argv[1:])\n"
                        "open(%r, 'a').write(args + '\\n')\n"
                        "if args == 'devices -l':\n"
                        "    print('List of devices attached\\nABC123 device usb:1 model:Pixel')\n"
                        "elif 'getprop' in args:\n"
                        "    print('Pixel 9\\n15')\n"
                        "elif 'SurfaceFlinger' in args:\n"
                        "    print('GLES: Qualcomm, Adreno (TM) 750, OpenGL ES 3.2')\n" % log)
            if os.name == "nt":
                launcher = os.path.join(t, "adb.cmd")
                with open(launcher, "w") as f:
                    f.write('@"%s" "%s" %%*\r\n' % (sys.executable, adb))
            else:
                launcher = os.path.join(t, "adb")
                with open(launcher, "w") as f:
                    f.write('#!/bin/sh\nexec "%s" "%s" "$@"\n' % (sys.executable, adb))
                os.chmod(launcher, os.stat(launcher).st_mode | stat.S_IEXEC)
            adb = launcher
            home = os.path.join(t, "home")
            out = os.path.join(home, "android", "out")
            touch(os.path.join(out, "GTASARecompiled-debug.apk"), b"apk")
            touch(os.path.join(home, "android", "cxx-runtime", "sa_pack_abi.txt"), b"abc\n")
            os.utime(os.path.join(home, "android", "cxx-runtime", "sa_pack_abi.txt"), (1, 1))
            pack = os.path.join(out, "GTASARecompiled-pack.sapack")
            os.makedirs(out, exist_ok=True)
            with zipfile.ZipFile(pack, "w") as z:
                z.writestr("pack.json", json.dumps({"abi": "abc", "source": "test"}))
            env = dict(os.environ, SA_ADB=adb, SA_HOME=home, SA_HOME_DEFAULT=os.path.join(t, "def"))
            run = lambda *a: subprocess.run([sys.executable, "-I", os.path.join(TOOLS, "phone.py")] + list(a),
                                            env=env, capture_output=True, text=True)
            st = json.loads(run("status", "--json").stdout)
            self.assertEqual(st["devices"][0]["model"], "Pixel 9")
            self.assertEqual(st["devices"][0]["gpu"], "Qualcomm, Adreno (TM) 750")
            self.assertTrue(st["abi_match"])
            r = run("install", "--dry-run")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("install -r", r.stdout)
            self.assertIn("push", r.stdout)
            with open(log) as f:
                calls = f.read()
            self.assertNotIn("install", calls)  # dry run: adb asked questions only
            self.assertNotIn("push", calls)
            with zipfile.ZipFile(pack, "w") as z:
                z.writestr("pack.json", json.dumps({"abi": "other"}))
            r = run("install", "--dry-run")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("different versions", r.stderr)


if __name__ == "__main__":
    unittest.main()
