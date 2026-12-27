"""Offline source delta fixtures. No game material or network access."""
import gzip
import io
import json
import os
from pathlib import Path
import random
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import source_delta_release as delta


class SourceDeltaReleaseTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("SOURCE_DELTA_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.project = "disctailor"
        self.repository = "local-fixtures/disctailor"
        self.base = self.folder / "base.tar.gz"
        self.full = self.folder / "full.tar.gz"

    def archive(self, path, version, descriptor=None, extra=None, omit=()):
        files = {name: b"synthetic source\n" for name in delta.REQUIRED}
        files["VERSION"] = files[delta.PROJECT_VERSION[self.project]] = (version + "\n").encode()
        files["tools/games/" + self.project + ".json"] = json.dumps(
            descriptor or {"id": self.project, "repository": self.repository}).encode()
        rng = random.Random(42)
        files["src/synthetic.txt"] = bytes(rng.getrandbits(8) for _ in range(128 * 1024))
        files.update(extra or {})
        for name in omit:
            files.pop(name, None)
        with path.open("wb") as file, gzip.GzipFile(filename="", mode="wb", fileobj=file, mtime=0) as gz, tarfile.open(fileobj=gz, mode="w") as tar:
            for name, data in sorted(files.items()):
                member = tarfile.TarInfo("synthetic-source/" + name)
                member.size = len(data)
                tar.addfile(member, io.BytesIO(data))

    def patch_for(self, base, full):
        zstd = shutil.which("zstd")
        if not zstd:
            self.skipTest("zstd unavailable")
        name = "source-%s-%s-%d.tar.gz.zst" % (delta.file_hash(base), delta.file_hash(full), full.stat().st_size)
        path = self.folder / name
        subprocess.run([zstd, "-q", "--patch-from=" + str(base), str(full), "-o", str(path)], check=True)
        return path

    def metadata(self, patch, base_hash=None):
        return delta.source_delta_metadata(self.project, self.repository, "v0.1.0", "v0.2.0",
                                          self.base, patch, self.full,
                                          base_hash or delta.file_hash(self.base), delta.file_hash(self.full))

    def test_source_delta_metadata_is_compatible_and_no_clobber(self):
        self.archive(self.base, "0.1.0")
        self.archive(self.full, "0.2.0")
        patch = self.patch_for(self.base, self.full)
        metadata = self.metadata(patch)
        self.assertEqual(metadata["project"], self.project)
        self.assertEqual(metadata["repository"], self.repository)
        self.assertEqual(metadata["version"], "0.2.0")
        self.assertEqual(metadata["delta"]["name"], patch.name)
        self.assertEqual(metadata["delta"]["sha256"], delta.file_hash(patch))
        self.assertEqual(metadata["full"]["bytes"], self.full.stat().st_size)
        self.assertEqual(metadata["base"]["version"], "0.1.0")
        out = delta.write_source_delta_record(self.folder, metadata)
        self.assertEqual(out.name, "disctailor-" + delta.file_hash(self.base) + ".json")
        self.assertEqual(json.loads(out.read_text()), metadata)
        with self.assertRaises(FileExistsError):
            delta.write_source_delta_record(self.folder, {"base": metadata["base"]})
        self.assertEqual(json.loads(out.read_text()), metadata)

    def test_rejects_a_bad_reference_digest_or_reconstruction(self):
        self.archive(self.base, "0.1.0")
        self.archive(self.full, "0.2.0")
        patch = self.patch_for(self.base, self.full)
        with self.assertRaisesRegex(ValueError, "expected SHA-256"):
            self.metadata(patch, "0" * 64)
        damaged = bytearray(patch.read_bytes())
        damaged[len(damaged) // 2] ^= 255
        patch.write_bytes(damaged)
        with self.assertRaisesRegex(ValueError, "does not reconstruct"):
            self.metadata(patch)
        self.assertEqual(list(self.folder.glob("*.json")), [])

    def test_rejects_foreign_or_non_source_archive(self):
        mismatched = {"id": self.project, "repository": "unrelated/launcher"}
        fixtures = (
            ({"descriptor": mismatched}, "ID or repository"),
            ({"extra": {"generated-sa/ee/synthetic.cpp": b"x"}}, "game content"),
            ({"extra": {"game/synthetic.iso": b"fake disc"}}, "game content"),
            ({"extra": {"broken/../escape": b"x"}}, "unsafe archive path"),
            ({"extra": {"src/pretend.c": b"\x7fELF" + b"x" * 32}}, "an executable"),
            ({"extra": {"src/nested.txt": b"PK\x03\x04"}}, "nested archive"),
        )
        for options, error in fixtures:
            with self.subTest(options=options):
                self.archive(self.full, "0.2.0", **options)
                with self.assertRaisesRegex(ValueError, error):
                    delta.inspect_delta_source(self.full, self.project, self.repository, "0.2.0")

    def test_public_game_archives_have_matching_title_versions_and_export_aliases(self):
        projects = (
            ("sa", "batinium/gta-sa-ps2-recompiled", "VERSION",
             {"tools/generated_command.txt": b"synthetic command baseline",
              "tools/generated_command_check.py": b"# synthetic command checker"}),
            ("bully", "batinium/bully-ps2-recompiled", "games/bully/VERSION.txt", {}),
            ("stories", "batinium/gta-stories-recompiled", "games/stories/VERSION", {}),
        )
        for project, repo, version_file, support in projects:
            with self.subTest(project=project):
                self.project, self.repository = project, repo
                self.assertEqual(delta.PROJECT_VERSION[project], version_file)
                self.archive(self.base, "0.1.0", extra=support)
                self.archive(self.full, "0.2.0", extra=support)
                manifest = self.metadata(self.patch_for(self.base, self.full))
                self.assertEqual((manifest["project"], manifest["repository"], manifest["version"]), (project, repo, "0.2.0"))
                if version_file != "VERSION":
                    self.archive(self.full, "0.2.0", extra={version_file: b"0.3.0\n"})
                    with self.assertRaisesRegex(ValueError, version_file + " does not match"):
                        delta.inspect_delta_source(self.full, project, repo, "0.2.0")
                    self.archive(self.full, "0.2.0", omit=(version_file,))
                    with self.assertRaisesRegex(ValueError, version_file):
                        delta.inspect_delta_source(self.full, project, repo, "0.2.0")
                    self.archive(self.full, "0.2.0", extra={"VERSION": b"0.3.0\n"})
                    with self.assertRaisesRegex(ValueError, "archive VERSION does not match"):
                        delta.inspect_delta_source(self.full, project, repo, "0.2.0")

    def test_private_export_entries_and_foreign_title_paths_are_refused(self):
        self.project = "sa"
        self.repository = "batinium/gta-sa-ps2-recompiled"
        # Every reserved root must reject a nested file, including future additions.
        self.assertTrue({"internal", ".claude"}.issubset(delta.PRIVATE_ROOTS))
        reserved = [root + "/fixtures/synthetic.md" for root in sorted(delta.PRIVATE_ROOTS)]
        for name in (*reserved, "games/unannounced/main.cpp",
                     "tools/games/unannounced.json",
                     "docs/HELPERS.md", "docs/trailer/notes.txt", "tools/launcher_qol_check.py",
                     "tests/desktop_packaging/data.txt", "docs/media/stories/clip_not_for_sa.mp4",
                     "tools/games/bully.json", "games/stories/unused.cpp", "tools/generated_game.cpp"):
            with self.subTest(name=name):
                self.archive(self.full, "0.2.0", extra={name: b"synthetic"})
                with self.assertRaisesRegex(ValueError, "archive includes private data"):
                    delta.inspect_delta_source(self.full, self.project, self.repository, "0.2.0")

    def test_offline_delta_refuses_even_the_stories_export_media_path(self):
        self.project = "stories"
        self.repository = "batinium/gta-stories-recompiled"
        self.archive(self.full, "0.2.0", extra={"docs/media/stories/clip_synthetic.mp4": b"synthetic video fixture"})
        with self.assertRaisesRegex(ValueError, "archive includes private data, game content or a binary"):
            delta.inspect_delta_source(self.full, self.project, self.repository, "0.2.0")

    def test_wrong_version_is_rejected(self):
        self.archive(self.full, "0.2.0")
        with self.assertRaisesRegex(ValueError, "does not match"):
            delta.inspect_delta_source(self.full, self.project, self.repository, "0.3.0")


if __name__ == "__main__":
    unittest.main()
