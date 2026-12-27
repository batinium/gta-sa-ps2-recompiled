#!/usr/bin/env python3
"""Unit tests for tools/i18n_game.py: the in-game menu texts (src/ui/lang/*.lang). A language file has the same placeholders
({0}, %d) as the English, no line without a tab, no text the code no longer has, and the extractor finds the usual shapes.

    python3 -m unittest discover -s tests/tools -v
"""
import glob, os, re, sys, unittest  # noqa: E401

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "tools"))
import i18n  # noqa: E402
import i18n_game  # noqa: E402


class GameTextTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.found = i18n_game.collect()
        cls.langs = {}
        for p in sorted(glob.glob(os.path.join(i18n_game.LANG, "*.lang"))):
            info, lines, bad = i18n.read_lang(p)
            cls.langs[info.get("code", os.path.basename(p))] = (info, lines, bad)

    def test_languages_present(self):
        for code in ("de", "es", "fr", "pt-BR", "tr"):
            self.assertIn(code, self.langs)
            self.assertTrue(self.langs[code][0].get("name"), code)

    def test_template_is_current(self):
        template = self.langs["en"][1]
        self.assertEqual(sorted(template), [])  # en.lang carries empty translations only
        text = open(os.path.join(i18n_game.LANG, "en.lang"), encoding="utf-8").read()
        keys = {i18n.unesc(l.split("\t")[0]) for l in text.split("\n") if l and l[0] not in "#@" and "\t" in l} \
            if hasattr(i18n, "unesc") else None
        if keys is not None:
            self.assertEqual(sorted(keys), sorted(self.found), "run: python3 tools/i18n.py extract-game")

    def test_no_problems(self):
        for code, (info, lines, bad) in self.langs.items():
            if code == "en":
                continue
            self.assertTrue(info.get("name"), code)
            self.assertEqual(bad, [], "%s: lines without a tab" % code)
            for k, v in lines.items():
                self.assertEqual(i18n.placeholders(k), i18n.placeholders(v), "%s: %r" % (code, k))
                self.assertEqual(i18n_game.spec_of(k), i18n_game.spec_of(v), "%s: %r" % (code, k))

    def test_no_missing_texts(self):
        """A new text needs its line in every built-in language, else the menus show English between translated rows."""
        for code, (_, lines, _) in self.langs.items():
            if code != "en":
                missing = [k for k in self.found if k not in lines]
                self.assertEqual(missing[:10], [], "%s lacks %d texts: python3 tools/i18n.py check-game" % (code, len(missing)))

    def test_texts_of_tables(self):
        """Texts that stand in plain tables or are put together by the code (i18n_game.TABLES)."""
        for text in ("Forward / accelerate", "Remap Cross", "Remap L1", "Battery", "Controller 2", "Custom 8", "Advanced", "SETTINGS",
                     "no pad", "Profile: {0}", "{0} keys", "Achievement unlocked", "{0} of {1} unlocked", "Wrong user name or password."):
            self.assertIn(text, self.found)

    def test_no_unused_texts(self):
        for code, (_, lines, _) in self.langs.items():
            if code != "en":
                self.assertEqual([k for k in lines if k not in self.found][:5], [], code)

    def test_extractor_shapes(self):
        for text in ("Menu language", "Pages", "Render scale", "Mods"):
            self.assertIn(text, self.found)
        self.assertNotIn("ui.language", self.found)  # an id is no text
        self.assertTrue(all(i18n_game.text_ok(k, False) for k in self.found))
        self.assertEqual(i18n_game.spec_of("100 % is %d%%"), ["%d"])

    def test_games_own_files(self):
        """A game with language files of its own (i18n_game.OWN): its texts are there, not in the shared ones, in every language."""
        for folder, langs in i18n_game.OWN.items():
            own = i18n_game.collect_own(folder, self.found)
            files = {os.path.basename(p): i18n_game.read(p)[1] for p in i18n_game.lang_files(langs)}
            self.assertEqual(sorted(files), sorted(os.path.basename(p) for p in i18n_game.lang_files()), folder)
            del files["en.lang"]  # the template: empty translations
            with open(os.path.join(langs, "en.lang"), encoding="utf-8") as f:
                en = f.read()
            files["en.lang (extract-game)"] = {i18n.unesc(l.split("\t")[0]) for l in en.split("\n") if "\t" in l}
            for name, lines in files.items():
                self.assertEqual(sorted(set(own) ^ set(lines))[:10], [], "%s/%s: python3 tools/i18n.py check-game" % (folder, name))
            self.assertEqual(i18n_game.check_files(own, langs, True, True, False), 0, folder)
        stories = i18n_game.collect_own("games/stories", {})
        for text in ("Give loadout", "Story missions", "Camera up (right stick)", "No such weapon", "Traffic density", "Foggy", "Save game here"):
            self.assertTrue(text in stories, text)

    def test_split_args(self):
        src = 'f("a, b", g(1, 2), {3, 4}, \',\') tail'
        parts = i18n_game.split_args(src, 2)
        self.assertEqual(len(parts), 4)


if __name__ == "__main__":
    unittest.main()
