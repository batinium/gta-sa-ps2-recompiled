#!/usr/bin/env python3
"""Unit tests for tools/i18n.py: every launcher text has a translation in every language file, with the same {0} {1}.

    python3 -m unittest discover -s tests/tools -v
"""
import contextlib, glob, io, os, sys, unittest  # noqa: E401
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "tools"))
import i18n  # noqa: E402


class I18nTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.found = i18n.extract()
        cls.langs = {}
        for p in sorted(glob.glob(os.path.join(i18n.LANG, "*.lang"))):
            info, lines, bad = i18n.read_lang(p)
            if info.get("code") != "en":
                cls.langs[info.get("code", os.path.basename(p))] = (lines, bad)

    def test_languages_present(self):
        self.assertTrue({"de", "es", "fr", "pt-BR", "tr"} <= set(self.langs), sorted(self.langs))

    def test_no_missing_texts(self):
        for code, (lines, _) in self.langs.items():
            missing = sorted(k for k in self.found if k not in lines)
            self.assertEqual(missing[:10], [], "%s lacks %d texts (python3 tools/i18n.py check)" % (code, len(missing)))

    def test_placeholders_and_tabs(self):
        for code, (lines, bad) in self.langs.items():
            self.assertEqual(bad, [], "%s: lines without a tab" % code)
            wrong = [k for k in lines if k in self.found and i18n.placeholders(k) != i18n.placeholders(lines[k])]
            self.assertEqual(wrong, [], "%s: placeholders differ" % code)

    def test_check_fails_on_missing(self):
        """A text the code has and a language lacks makes `check` exit 1; --allow-missing only lists it."""
        extra = dict(self.found, **{"A text no language has yet": "launcher/screens/x.cpp"})
        for argv, want in ((["i18n.py", "check"], 1), (["i18n.py", "check", "--allow-missing"], 0)):
            with mock.patch.object(i18n, "extract", return_value=extra), mock.patch.object(sys, "argv", argv):
                out = io.StringIO()
                with contextlib.redirect_stdout(out):
                    rc = i18n.main()
            self.assertEqual(rc, want, argv)
            self.assertIn("missing: 'A text no language has yet'", out.getvalue())


if __name__ == "__main__":
    unittest.main()
