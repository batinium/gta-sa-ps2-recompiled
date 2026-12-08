#!/usr/bin/env python3
"""tools/bugreport.py: the scrubber and what may go into a report zip. Everything is made here (no game data).

    python3 tools/tests/bugreport_test.py        (exit code 1 on failure)
"""
import os
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import bugreport as br  # noqa: E402

HOME, USER = "/Users/alice", "alice"


class Scrub(unittest.TestCase):
    def s(self, text, isos=()):
        return br.scrub_text(text, home=HOME, user=USER, iso_paths=isos)

    def test_home_becomes_tilde(self):
        self.assertEqual(self.s("[sa] data folder: /Users/alice/Library/Application Support/GTASARecomp/SA"),
                         "[sa] data folder: ~/Library/Application Support/GTASARecomp/SA")

    def test_other_users_and_systems(self):
        out = self.s("a /Users/bob/x b /home/carol/y c C:\\Users\\Dave\\AppData d c:/users/erin/z")
        for name in ("bob", "carol", "Dave", "erin"):
            self.assertNotIn(name, out)
        self.assertEqual(out.count("~"), 4)

    def test_user_name_alone(self):
        self.assertEqual(self.s("player alice started; malice stays"), "player <user> started; malice stays")

    def test_iso_path(self):
        iso = "/Volumes/Games/My Disc (USA).iso"
        out = self.s("disc " + iso + " opened; other /tmp/x/sa_usa_v103.iso too", isos=[iso])
        self.assertNotIn("My Disc", out)
        self.assertNotIn("sa_usa_v103", out)
        self.assertEqual(out.count("<disc image>"), 2)

    def test_ini_drops_iso_line(self):
        ini = "iso=/Users/alice/sa.iso\ndisplay.scale=2\n  ISO = C:\\games\\sa.iso\nmods_dir=/Users/alice/mods\n"
        out = br.scrub_ini(ini, home=HOME, user=USER, iso_paths=br.iso_paths_from(ini))
        self.assertNotIn("iso", out.lower().replace("display", ""))
        self.assertIn("display.scale=2", out)
        self.assertIn("mods_dir=~/mods", out)

    def test_never_allowed(self):
        for bad in ("game.iso", "x/SLUS_209.46.elf", "data/mc0/BASLUS-20946/save", "cache/x.bin", "sa.exe", "a/b.sav"):
            self.assertFalse(br.allowed(bad), bad)
        for ok in ("report/crash.txt", "report/frame_001.png", "logs/game-20261122-101500.log", "sa.ini", "mods-files.txt"):
            self.assertTrue(br.allowed(ok), ok)


class Zip(unittest.TestCase):
    def make(self, base, frames=3, frame_bytes=1000, log_bytes=500):
        os.makedirs(os.path.join(base, "logs"))
        rep = os.path.join(base, "crashes", "crash-20261122-101500")
        os.makedirs(rep)
        mods = os.path.join(base, "mods", "Car")
        os.makedirs(mods)
        with open(os.path.join(mods, "car.dff"), "wb") as f:
            f.write(b"SECRET-MOD-CONTENT" * 10)
        os.makedirs(os.path.join(base, "mc0"))
        with open(os.path.join(base, "mc0", "save.bin"), "wb") as f:
            f.write(b"SAVE")
        log = os.path.join(base, "logs", "game-20261122-101400.log")
        with open(log, "w") as f:
            f.write("GTA SA - run log\nmods:\n  1 on, 0 off; folder %s\n" % os.path.join(base, "mods"))
            f.write("x" * log_bytes + "\n/Users/alice/secret\n")
        with open(os.path.join(rep, "crash.txt"), "w") as f:
            f.write("crash\nrun log: %s\n" % log)
        with open(os.path.join(rep, "state.txt"), "w") as f:
            f.write("sa.ini: /Users/alice/build/sa.ini\n")
        for i in range(frames):
            with open(os.path.join(rep, "frame_%03d.png" % i), "wb") as f:
                f.write(os.urandom(frame_bytes))
        with open(os.path.join(base, "sa.ini"), "w") as f:
            f.write("iso=/Users/alice/Games/sa.iso\ndisplay.scale=2\n")
        return rep

    def test_zip_contents(self):
        with tempfile.TemporaryDirectory() as base:
            rep = self.make(base)
            out = os.path.join(base, "r.zip")
            br.build(base, br.newest_report(base), out, 100 << 20, home=HOME, user=USER)
            with zipfile.ZipFile(out) as z:
                names = z.namelist()
                blob = b"".join(z.read(n) for n in names if not n.endswith(".png"))
            self.assertIn("report/crash.txt", names)
            self.assertIn("logs/game-20261122-101400.log", names)
            self.assertIn("sa.ini", names)
            self.assertEqual(sum(n.endswith(".png") for n in names), 3)
            self.assertFalse(any("mc0" in n or n.endswith(".dff") or n.endswith(".bin") for n in names))
            self.assertNotIn(b"SECRET-MOD-CONTENT", blob)
            self.assertIn(b"car.dff", z_read(out, "mods-files.txt"))
            self.assertNotIn(b"/Users/alice", blob)
            self.assertNotIn(b"sa.iso", blob)
            self.assertEqual(os.path.basename(rep), "crash-20261122-101500")

    def test_size_cap_drops_frames_first(self):
        with tempfile.TemporaryDirectory() as base:
            self.make(base, frames=10, frame_bytes=20000)
            out = os.path.join(base, "r.zip")
            entries, notes = br.build(base, br.newest_report(base), out, 50000, home=HOME, user=USER)
            names = [n for n, _ in entries]
            self.assertIn("logs/game-20261122-101400.log", names)
            self.assertLess(sum(n.endswith(".png") for n in names), 10)
            self.assertTrue(any("frames left out" in n for n in notes))
            self.assertLessEqual(os.path.getsize(out), 50000 + 4096)

    def test_size_cap_cuts_log(self):
        with tempfile.TemporaryDirectory() as base:
            self.make(base, frames=1, frame_bytes=100, log_bytes=200000)
            out = os.path.join(base, "r.zip")
            entries, notes = br.build(base, br.newest_report(base), out, 60000, home=HOME, user=USER)
            self.assertTrue(any("cut from the front" in n for n in notes))
            self.assertLessEqual(sum(len(d) for n, d in entries if n != "MANIFEST.txt"), 60000)


def z_read(path, name):
    with zipfile.ZipFile(path) as z:
        return z.read(name)


if __name__ == "__main__":
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
