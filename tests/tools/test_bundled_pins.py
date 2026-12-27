"""Synthetic cache tests. No downloads or project builds."""
from concurrent.futures import ThreadPoolExecutor
import io
import os
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import bundled


class BundledPins(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.libs = str(self.root / "libs")
        self.tar = self.root / "lib.tar.xz"
        content = b"synthetic header"
        import hashlib
        self.tree = bundled.contents_hash([("include/test.h", "-", hashlib.sha256(content).hexdigest())])
        with tarfile.open(self.tar, "w:xz") as tar:
            member = tarfile.TarInfo("include/test.h")
            member.size = len(content)
            member.mode = 0o644
            tar.addfile(member, io.BytesIO(content))
        self.item = {"id": "lib-test", "name": "test", "tag": "1", "tree": self.tree}
        self.archive = patch.object(bundled, "archive", return_value=str(self.tar))
        self.archive.start()
        self.addCleanup(self.archive.stop)

    def test_matching_legacy_path_is_preserved(self):
        old = Path(self.libs) / ("test-" + self.tree[:8])
        old.mkdir(parents=True)
        (old / ".sa-ok").write_text(self.tree + "\n", encoding="utf-8")
        self.assertEqual(bundled.library_source(self.item, self.libs), str(old))

    def test_short_collision_does_not_alias_or_replace(self):
        old = Path(self.libs) / ("test-" + self.tree[:8])
        old.mkdir(parents=True)
        other = self.tree[:8] + ("0" if self.tree[8] != "0" else "1") + self.tree[9:]
        (old / ".sa-ok").write_text(other, encoding="utf-8")
        target = Path(bundled.library_source(self.item, self.libs))
        self.assertEqual(target.name, "test-" + self.tree)
        self.assertEqual((old / ".sa-ok").read_text(encoding="utf-8"), other)
        self.assertEqual((target / ".sa-ok").read_text(encoding="utf-8").strip(), self.tree)

    def test_parallel_publish_and_reuse(self):
        with ThreadPoolExecutor(max_workers=8) as pool:
            paths = list(pool.map(lambda _: bundled.library_source(self.item, self.libs), range(16)))
        self.assertEqual(len(set(paths)), 1)
        target = Path(paths[0])
        self.assertEqual((target / "include/test.h").read_bytes(), b"synthetic header")
        self.assertEqual((target / ".sa-ok").read_text(encoding="utf-8").strip(), self.tree)
        self.assertFalse(Path(str(target) + ".unpack").exists())

    def test_bad_tree_and_unknown_cache_are_not_published(self):
        bad = dict(self.item, tree="0" * 64)
        target = Path(bundled.library_dir(bad, self.libs))
        self.assertIsNone(bundled.library_source(bad, self.libs))
        self.assertFalse(target.exists())
        target.mkdir()
        (target / "keep").write_text("existing", encoding="utf-8")
        self.assertIsNone(bundled.library_source(bad, self.libs))
        self.assertEqual((target / "keep").read_text(encoding="utf-8"), "existing")


if __name__ == "__main__":
    unittest.main()
