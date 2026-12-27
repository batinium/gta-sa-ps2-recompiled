#!/usr/bin/env python3
"""tools/appimage/AppRun refuses a GNU libc older than 2.35 before it writes the data home."""
import os
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
APPRUN = os.path.join(REPO, "tools", "appimage", "AppRun")


@unittest.skipIf(os.name == "nt", "AppRun is Linux only")
class AppRunGlibc(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = os.path.realpath(self.tmp.name)
        self.appdir = os.path.join(self.root, "app")
        self.home = os.path.join(self.root, "home")
        self.bin = os.path.join(self.root, "bin")
        for d in (self.appdir, self.home, self.bin):
            os.makedirs(d)
        self.env = {"PATH": self.bin + os.pathsep + "/usr/bin:/bin", "HOME": self.home, "APPDIR": self.appdir}

    def stub(self, name, body):
        path = os.path.join(self.bin, name)
        with open(path, "w", encoding="utf-8") as f:
            f.write("#!/bin/sh\n" + body + "\n")
        os.chmod(path, 0o755)

    def run_apprun(self, *args):
        return subprocess.run(["/bin/sh", APPRUN] + list(args), env=self.env, capture_output=True, text=True, timeout=30)

    def test_old_glibc_is_refused_before_anything_is_written(self):
        self.stub("getconf", "echo 'glibc 2.31'")
        r = self.run_apprun("--check-deps")
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn("needs GNU libc (glibc) 2.35 or newer; this computer has glibc 2.31.", r.stderr)
        self.assertIn("Ubuntu 22.04+", r.stderr)
        self.assertEqual(os.listdir(self.home), [])
        self.assertEqual(os.listdir(self.appdir), [])

    def test_version_compare_is_numeric(self):
        for version in ("2.4", "2.9", "2.30", "2.34"):
            with self.subTest(version=version):
                self.stub("getconf", "echo 'glibc %s'" % version)
                r = self.run_apprun("--version")
                self.assertEqual(r.returncode, 1, r.stderr)
                self.assertIn("this computer has glibc %s." % version, r.stderr)
                self.assertEqual(os.listdir(self.home), [])

    def test_new_enough_glibc_passes_the_check(self):
        for version in ("2.35", "2.36", "3.0"):
            with self.subTest(version=version):
                self.stub("getconf", "echo 'glibc %s'" % version)
                r = self.run_apprun("--version")
                self.assertNotIn("needs GNU libc", r.stderr)
                self.assertIn("this AppImage is damaged", r.stdout)

    def test_ldd_answers_when_getconf_does_not(self):
        cases = (("ldd (Ubuntu GLIBC 2.31-0ubuntu9.9) 2.31", "this computer has glibc 2.31."),
                 ("musl libc (x86_64)", "could not tell this computer's GNU libc (glibc) version"))
        self.stub("getconf", "exit 1")
        for answer, message in cases:
            with self.subTest(answer=answer):
                self.stub("ldd", "echo '%s'" % answer)
                r = self.run_apprun("--check-deps")
                self.assertEqual(r.returncode, 1, r.stderr)
                self.assertIn(message, r.stderr)


class AppImageSource(unittest.TestCase):
    def test_nothing_the_packaging_writes_may_lie_in_the_source_it_packs(self):
        import sys
        sys.path.insert(0, os.path.join(REPO, "tools"))
        import package_appimage as pa
        with tempfile.TemporaryDirectory() as tmp:
            source = os.path.join(tmp, "source")
            cache = os.path.join(source, "build", "appimage-cache")
            self.assertEqual(pa.inside_source(source, (os.path.join(tmp, "out"), cache)), cache)
            self.assertEqual(pa.inside_source(source, (source,)), source)
            self.assertIsNone(pa.inside_source(source, (os.path.join(tmp, "source-cache"), None)))


if __name__ == "__main__":
    unittest.main()
