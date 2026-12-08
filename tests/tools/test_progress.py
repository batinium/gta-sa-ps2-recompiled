#!/usr/bin/env python3
"""Unit tests for tools/progress.py: the launcher's `@sa {...}` lines (event / stage / die) and the --game argument.

    python3 -m unittest discover -s tests/tools -v
"""
import io
import os
import sys
import unittest
from contextlib import redirect_stderr, redirect_stdout
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools"))
import progress  # noqa: E402


def run(fn, *a, **kw):
    out, err, code = io.StringIO(), io.StringIO(), None
    with redirect_stdout(out), redirect_stderr(err):
        try:
            fn(*a, **kw)
        except SystemExit as e:
            code = e.code
    return out.getvalue(), err.getvalue(), code


class ProgressTest(unittest.TestCase):
    def test_event_only_with_json(self):
        with mock.patch.dict(os.environ, {"SA_PROGRESS": "text"}):
            self.assertEqual(run(progress.event, stage="x")[0], "")
        with mock.patch.dict(os.environ, {"SA_PROGRESS": "json"}):
            self.assertEqual(run(progress.event, stage="x", title="T")[0], '@sa {"stage": "x", "title": "T"}\n')

    def test_stage(self):
        with mock.patch.dict(os.environ, {"SA_PROGRESS": "json"}):
            out = run(progress.stage, "ios", "sign", "Signing")[0]
        self.assertEqual(out, '[ios] Signing\n@sa {"stage": "sign", "title": "Signing"}\n')

    def test_die_with_and_without_log(self):
        log = os.path.join(progress.ROOT, "build", "x.log")
        with mock.patch.dict(os.environ, {"SA_PROGRESS": "json"}):
            out, err, code = run(progress.die, "android.py", "broke", "android_failed", log)
            self.assertEqual(out, '@sa {"error": "android_failed", "message": "broke", "log": "build/x.log"}\n')
            self.assertEqual((err, code), ("android.py: broke\n", 1))
            out = run(progress.die, "ios.py", "broke", "ios_failed")[0]
            self.assertEqual(out, '@sa {"error": "ios_failed", "message": "broke", "log": null}\n')
            out = run(progress.die, "phone.py", "broke", "x", with_log=False)[0]
            self.assertEqual(out, '@sa {"error": "x", "message": "broke"}\n')
        with mock.patch.dict(os.environ, {"SA_PROGRESS": ""}):
            out, err, code = run(progress.die, "prepare.py", "broke", "x")
            self.assertEqual((out, err, code), ("", "prepare.py: broke\n", 1))

    def test_game_from_argv(self):
        self.assertEqual(progress.game_from_argv(["b.py", "--game", "sa"]), "sa")
        self.assertEqual(progress.game_from_argv(["b.py", "--quick", "--game=vcs"]), "vcs")
        self.assertIsNone(progress.game_from_argv(["b.py", "--game"]))
        self.assertIsNone(progress.game_from_argv(["b.py"]))


if __name__ == "__main__":
    unittest.main()
