#!/usr/bin/env python3
"""A folder with a sign Windows' build tools stop at (& ^ ;): the set-up says so before it downloads anything. Nothing is built.

    python3 -m unittest discover -s tests/tools -v
"""
import contextlib
import io
import os
import sys
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.append(os.path.join(ROOT, "tools"))
import build  # noqa: E402
import doctor  # noqa: E402
import toolchain as tc  # noqa: E402

PLAIN = r"C:\Games\SA"


class PathSign(unittest.TestCase):
    def test_which_sign_in_which_folder(self):
        for name in ("Mum & Dad", "a^b", "a;b"):
            path = "C:\\Users\\%s\\AppData\\Local\\GTASARecompiled" % name
            text = tc.path_sign_message(PLAIN, path, True)
            self.assertIn(path, text)
            self.assertIn("has a %s in its path" % next(c for c in name if c in "&^;"), text)
            self.assertEqual(tc.path_sign_message(PLAIN, path, False), "", "only Windows' tools stop at it")
        self.assertIn("Move the folder", tc.path_sign_message(r"C:\a;b", PLAIN, True))

    def test_what_builds_is_not_refused(self):
        for name in ("Spiele für mich", "GTA (1)", "co's", "100%", "a!b", "a+b", "a,b", "a=b", "a #b", "a@b", "a[1]", "a{1}", "a$b", "a~b"):
            self.assertEqual(tc.path_sign_message("C:\\" + name, "C:\\" + name, True), "", name)
        self.assertEqual(tc.path_sign_message(r"C:\Mum & Dad\GTA", PLAIN, True), "", "the & of the game's own folder is no trouble")

    def test_the_build_stops_before_any_download(self):
        def never(*a, **k):
            raise AssertionError("the build went on")
        out = io.StringIO()
        with mock.patch.multiple(tc, IS_WINDOWS=True, path_sign_message=lambda *a: "The data folder has a & in its path", build_env=never), \
                mock.patch.dict(os.environ, SA_PROGRESS="json", SA_NO_SLOT="1"), mock.patch.object(sys, "argv", ["build.py"]), \
                contextlib.redirect_stdout(out), self.assertRaises(SystemExit) as stopped:
            build.main()
        self.assertIn("has a & in its path", str(stopped.exception))
        self.assertIn("path_sign", out.getvalue())

    def test_the_check_of_the_computer_names_it_first(self):
        with mock.patch.object(tc, "path_sign_message", lambda *a: "the sentence"):
            first = doctor.check_folder()["warnings"][0]
        self.assertEqual((first["code"], first["level"], first["message"]), ("path_sign", "warn", "the sentence"))


if __name__ == "__main__":
    unittest.main()
