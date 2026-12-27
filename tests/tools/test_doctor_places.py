#!/usr/bin/env python3
"""tools/doctor.py place_warnings: a folder with accents or spaces is warned about early, with the action to take.

    python3 -m unittest discover -s tests/tools -v
"""
import os
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), "tools"))
import doctor  # noqa: E402


def codes(path):
    return {w["code"]: w for w in doctor.place_warnings(path, "the folder")}


class Places(unittest.TestCase):
    def test_accents_and_spaces_are_named_with_the_action(self):
        with tempfile.TemporaryDirectory() as tmp:
            odd = os.path.join(tmp, "mój folder é")
            os.makedirs(odd)
            found = codes(odd)
            self.assertIn("non_ascii", found)
            self.assertIn("C:\\sa", found["non_ascii"]["message"])
            self.assertEqual(found["non_ascii"]["level"], "warn")
            self.assertIn("space", found)
            self.assertEqual(found["space"]["level"], "info")  # works as it is; good to know

    def test_a_plain_path_has_neither(self):
        with tempfile.TemporaryDirectory(prefix="sa") as tmp:
            self.assertFalse({"non_ascii", "space"} & set(codes(tmp)) - ({"space"} if " " in tmp else set()))

    def test_launcher_call_has_no_developer_checks(self):
        """--json is what the launcher waits for at every start: nothing that reads the whole source or asks git."""
        def never(*_):
            raise AssertionError("a developer's check in the launcher's call")
        with mock.patch.multiple(doctor, check_platform_rules=never, check_hooks=never, not_game_changes=never):
            self.assertIn("next", doctor.run(None, dev=False))


if __name__ == "__main__":
    unittest.main()
