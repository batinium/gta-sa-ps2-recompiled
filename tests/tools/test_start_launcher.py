"""Opening a launcher should reuse only the matching, current game adapter."""
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import freshness
import start_launcher


class LauncherStartTests(unittest.TestCase):
    def test_current_launcher_and_changed_adapter(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for rel in ("launcher/shared.cpp", "src/util/util.h", "VERSION", "games/bully/launcher.h",
                        "games/bully/launcher/scene.cpp"):
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("first", encoding="utf-8")
            exe = root / "BullyLauncher.exe"
            exe.write_bytes(b"launcher")
            game = {"id": "bully", "launcher": "BullyLauncher"}
            stamp = {"inputs_hash": freshness.tree_hash(tmp, freshness.LAUNCHER_INPUTS),
                     **freshness.launcher_stamp_extra("bully", tmp)}
            info = root / "launcher_info.json"
            info.write_text(json.dumps(stamp), encoding="utf-8")
            self.assertTrue(start_launcher.current_launcher(tmp, game, "Windows"))
            self.assertFalse(start_launcher.current_launcher(tmp, {**game, "id": "stories"}, "Windows"))
            (root / "games/bully/launcher/scene.cpp").write_text("changed", encoding="utf-8")
            self.assertFalse(start_launcher.current_launcher(tmp, game, "Windows"))
            info.write_text("[]", encoding="utf-8")
            self.assertFalse(start_launcher.current_launcher(tmp, game, "Windows"))

    def test_shared_compilation_inputs_invalidate_launcher(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            files = {
                "launcher/CMakeLists.txt": 'set(source "${SA_ROOT}/src/core/mods/mod_install.cpp")',
                "launcher/main.cpp": '#include "model/page.h"\n',
                "launcher/model/page.h": '#include "core/achievements/eligibility.h"\n',
                "src/core/achievements/eligibility.h": "policy",
                "src/core/mods/mod_install.cpp": '#include "core/mods/format.h"\n',
                "src/core/mods/format.h": "format",
                "src/game/unrelated.cpp": "game only",
                "games/bully/launcher.h": "bully",
            }
            for rel, content in files.items():
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(content, encoding="utf-8")
            before = freshness.launcher_game_hash("sa", tmp)
            (root / "src/game/unrelated.cpp").write_text("changed", encoding="utf-8")
            (root / "games/bully/launcher.h").write_text("changed", encoding="utf-8")
            self.assertEqual(before, freshness.launcher_game_hash("sa", tmp))
            (root / "src/core/achievements/eligibility.h").write_text("changed", encoding="utf-8")
            after_header = freshness.launcher_game_hash("sa", tmp)
            self.assertNotEqual(before, after_header)
            (root / "src/core/mods/format.h").write_text("changed", encoding="utf-8")
            self.assertNotEqual(after_header, freshness.launcher_game_hash("sa", tmp))
            self.assertNotEqual(freshness.launcher_game_hash("bully", tmp), freshness.launcher_game_hash("sa", tmp))
            info = root / "launcher_info.json"
            exe = root / "launcher.exe"
            exe.write_bytes(b"launcher")
            info.write_text(json.dumps({"inputs_hash": freshness.tree_hash(tmp, freshness.LAUNCHER_INPUTS),
                                        **freshness.launcher_stamp_extra("sa", tmp)}), encoding="utf-8")
            self.assertEqual(freshness.check("launcher", str(exe), tmp, str(info))["status"], "current")
            (root / "src/core/mods/mod_install.cpp").write_text("changed", encoding="utf-8")
            self.assertEqual(freshness.check("launcher", str(exe), tmp, str(info))["status"], "stale")

    @unittest.skipIf(os.name == "nt", "Unix executable permission")
    def test_macos_bundle_stamp_and_missing_binary(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            app = root / "GTAStoriesLauncher.app"
            resources = app / "Contents/Resources"
            resources.mkdir(parents=True)
            exe = app / "Contents/MacOS/GTAStoriesLauncher"
            exe.parent.mkdir()
            exe.write_bytes(b"launcher")
            exe.chmod(0o755)
            stamp = {"inputs_hash": freshness.tree_hash(tmp, freshness.LAUNCHER_INPUTS),
                     **freshness.launcher_stamp_extra("stories", tmp)}
            (resources / "launcher_info.json").write_text(json.dumps(stamp), encoding="utf-8")
            game = {"id": "stories", "launcher": "GTAStoriesLauncher"}
            self.assertTrue(start_launcher.current_launcher(tmp, game, "Darwin"))
            exe.unlink()
            self.assertFalse(start_launcher.current_launcher(tmp, game, "Darwin"))


if __name__ == "__main__":
    unittest.main()
