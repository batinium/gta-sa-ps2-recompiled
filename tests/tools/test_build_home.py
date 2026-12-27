"""tools/sa_paths.py build_home: the AppImage's data home under a name the compilers can take, and tools/recomplauncher.py
using that name for RecompLauncher's data folder ("~/Games/Recomp Library/..." has a space)."""
import os
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
import recomplauncher  # noqa: E402
import sa_paths  # noqa: E402


@unittest.skipIf(os.name == "nt", "the AppImage is Linux only")
class BuildHome(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = os.path.realpath(self.tmp.name)
        self.env = {"XDG_DATA_HOME": os.path.join(self.root, "xdg")}

    def test_plain_path_is_itself(self):
        for home in ("/home/deck/.local/share/gta-sa-recompiled", "/home/José/spiele/h"):
            self.assertEqual(sa_paths.build_home(home, self.env), home)
        self.assertFalse(os.path.exists(self.env["XDG_DATA_HOME"]))

    def test_space_gets_a_stable_link(self):
        home = os.path.join(self.root, "Recomp Library", "gta-sa", "recompdata", "h")
        link = sa_paths.build_home(home, self.env)
        self.assertNotIn(" ", link)
        self.assertEqual(os.path.realpath(link), home)
        self.assertEqual(sa_paths.build_home(home, self.env), link)
        self.assertEqual(sa_paths.build_home(link, self.env), link)

    def test_the_image_s_tools_see_the_link_whoever_names_the_folder(self):
        home = os.path.join(self.root, "My Card", "sa")
        env = dict(self.env, SA_HOME=home)
        self.assertEqual(sa_paths.resolve(env)["home"], home)
        env["SA_BUNDLED_TOOLS"] = "/x"
        self.assertEqual(sa_paths.resolve(env)["home"], sa_paths.build_home(home, self.env))

    def test_links_to_removed_folders_go(self):
        old = os.path.join(self.root, "Old Library", "h")
        link = sa_paths.build_home(old, self.env)
        os.rmdir(old)
        sa_paths.build_home(os.path.join(self.root, "New Library", "h"), self.env)
        self.assertFalse(os.path.lexists(link))

    def test_recomplauncher_takes_the_link_only_for_its_own_folder(self):
        data = os.path.join(self.root, "Recomp Library", "gta-sa", "recompdata")
        link = sa_paths.build_home(os.path.join(data, "h"), self.env)
        other = os.path.join(self.root, "other")
        os.makedirs(other)
        for given, expected in ((link, link), (other, os.path.join(data, "h"))):
            with mock.patch.dict(os.environ, {"SA_HOME": given}), mock.patch.object(recomplauncher, "note_data"), \
                    mock.patch.object(recomplauncher, "play", return_value=0) as play:
                recomplauncher.main(["play", "--data=" + data])
            self.assertEqual(play.call_args[0][1], expected)


if __name__ == "__main__":
    unittest.main()
