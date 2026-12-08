#!/usr/bin/env python3
"""tools/gamectl.py HiddenGame on a fake game (a script that exits at once): wait() must not hang, must print the last
log lines and exit with code 2; a relative path is made absolute.

    python3 tools/tests/gamectl_test.py        (exit code 1 on failure)
"""
import contextlib
import io
import os
import stat
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import gamectl  # noqa: E402


class DeadGame(unittest.TestCase):
    def test_wait_fails_fast(self):
        with tempfile.TemporaryDirectory() as d:
            exe = os.path.join(d, "fake_game")
            with open(exe, "w") as fh:
                fh.write("#!/bin/sh\necho starting\necho 'cannot open iso: relative.iso'\nexit 3\n")
            os.chmod(exe, os.stat(exe).st_mode | stat.S_IXUSR)
            os.makedirs(os.path.join(d, "data"))
            out = io.StringIO()
            t0 = time.time()
            g = gamectl.HiddenGame(exe, "relative.iso", os.path.join(d, "data"), 47999, prefix="gamectl_test_")
            try:
                with contextlib.redirect_stdout(out), self.assertRaises(SystemExit) as cm:
                    g.wait(120.0)
                self.assertEqual(cm.exception.code, 2)
                self.assertLess(time.time() - t0, 20.0)
                self.assertIn("exited with code 3", out.getvalue())
                self.assertIn("cannot open iso", out.getvalue())
            finally:
                g.close()
                import shutil
                shutil.rmtree(g.work, ignore_errors=True)

    def test_relative_paths_become_absolute(self):
        with tempfile.TemporaryDirectory() as d:
            old = os.getcwd()
            os.chdir(d)
            try:
                open("x.iso", "w").close()
                os.makedirs("data")
                g = gamectl.HiddenGame("/bin/sh", "x.iso", "data", 47998, start=False, prefix="gamectl_test_")
                self.assertTrue(os.path.isabs(g.iso))
                g.close()
            finally:
                os.chdir(old)


if __name__ == "__main__":
    unittest.main()
