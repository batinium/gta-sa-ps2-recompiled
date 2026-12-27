"""Synthetic local codepack tests. The fixtures contain no game assets."""
import contextlib
import errno
import hashlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import device_pack
import local_codepack as packs


class LocalCodepackTests(unittest.TestCase):
    def setUp(self):
        scratch = os.environ.get("LOCAL_CODEPACK_TEST_TMP")
        temp = tempfile.TemporaryDirectory(dir=scratch)
        self.addCleanup(temp.cleanup)
        self.base = Path(temp.name)
        self.pack = self.base / "generated"
        self.output = self.pack / "ee" / "register_functions.cpp"
        self.output.parent.mkdir(parents=True)
        self.output.write_bytes(b"fixture output")
        self.disc = self.base / "a.iso"
        self.disc.write_bytes(b"synthetic disc A")
        self.env = patch.dict(os.environ)
        self.env.start()
        for name in packs.SA_OPTIONS + packs.COMMON_OPTIONS:
            os.environ.pop(name, None)
        self.addCleanup(self.env.stop)

    def record(self, title="sa"):
        packs.save_codepack(self.pack, title, "converter-A", packs.conversion_disc(self.pack, self.disc, title))

    def verdict(self, disc=None, title="sa", converter="converter-A"):
        return packs.why_codepack_stale(self.pack, title, converter, disc)

    def test_legacy_publication_only_migration(self):
        for old, new in packs.LEGACY_CONVERTERS.items():
            stamp = {"inputs": old}
            self.assertTrue(packs.converter_matches(self.pack, stamp, new, None))
            self.assertFalse(packs.converter_matches(self.pack, stamp, new, self.disc))
            self.assertFalse(packs.converter_matches(self.pack, stamp, new + "changed", None))
        self.record()
        self.assertFalse(packs.converter_matches(self.pack, stamp, new, None))
        self.assertEqual(packs.stamp_revision({"revision": []}), -1)

    def test_legacy_city_ownership(self):
        (self.pack / packs.STAMP_NAME).write_text('{"inputs":"old"}')
        with self.assertRaisesRegex(OSError, "belongs to vcs"):
            packs.conversion_disc(self.pack, self.disc, "lcs")

    def test_plain_build_checks_environment_override(self):
        tc = Mock()
        tc.requested_iso.return_value = self.disc
        tc.fail.side_effect = SystemExit(1)
        converter = Mock()
        converter.why_recompile.return_value = "wrong disc"
        with self.assertRaises(SystemExit):
            packs.ensure_generated(tc, converter, "sa", self.pack, None, None, Mock())
        converter.why_recompile.assert_called_once_with("sa", self.pack, disc=self.disc)

    def test_warm_cache_avoids_file_reads(self):
        self.record()
        with patch.object(packs.filehash, "file_hash", side_effect=AssertionError("hashed a warm file")):
            self.assertIsNone(self.verdict(self.disc))

    @unittest.skipUnless(hasattr(os, "pread"), "the on-phone build uses POSIX descriptors")
    def test_granted_disc_does_not_reopen_proc_or_move_the_reader(self):
        # On Android the picker grants the descriptor. Reopening its name can fail
        # even after the disc check has read part of the image through dup().
        data = b"MComprHD" + bytes(range(256)) * 8192 + b"end"
        self.disc.write_bytes(data)
        with self.disc.open("rb", buffering=0) as disc:
            disc.seek(321)
            name = "/proc/self/fd/" + str(disc.fileno())
            with patch("builtins.open", side_effect=PermissionError(errno.EACCES, "denied", name)), \
                    patch("os.pread", wraps=os.pread) as reads:
                identity = packs.digest_record(name)
                self.assertEqual(identity["sha256"], hashlib.sha256(data).hexdigest())
                self.assertGreater(reads.call_count, 1)
                reads.reset_mock()
                self.assertEqual(packs.digest_record(name, identity), identity)
                reads.assert_not_called()
            self.assertEqual(identity, packs.digest_record(self.disc))
            self.assertEqual(disc.tell(), 321)
            packs.save_codepack(self.pack, "sa", "converter-A", identity)
            self.assertIsNone(self.verdict(name))
            self.disc.write_bytes(data[:-1] + b"!")
            self.assertIn("selected disc", self.verdict(name))
            self.assertEqual(disc.tell(), 321)

    @unittest.skipUnless(os.name == "posix", "the on-phone build uses POSIX descriptors")
    def test_only_exact_granted_descriptor_paths(self):
        self.assertEqual(packs.filehash.path_or_fd("/proc/self/fd/0"), 0)
        for suffix in ("", "00", "-1", "8/foo", "2x", "4294967296"):
            name = "/proc/self/fd/" + suffix
            self.assertEqual(packs.filehash.path_or_fd(name), name)

    def test_disc_content_identity_and_title(self):
        self.record()
        copied = self.base / "copy.iso"
        copied.write_bytes(self.disc.read_bytes())
        self.assertIsNone(self.verdict(copied))
        copied.write_bytes(b"synthetic disc B")
        self.assertIn("selected disc", self.verdict(copied))
        self.assertIn("title or converter", self.verdict(title="lcs"))
        self.assertIn("title or converter", self.verdict(converter="converter-B"))

    def test_conversion_does_not_overwrite_another_titles_folder(self):
        self.record("vcs")
        with self.assertRaisesRegex(OSError, "folder belongs to vcs"):
            packs.conversion_disc(self.pack, self.disc, "lcs")

    def test_unknown_legacy_stamp_cannot_attest_to_disc(self):
        self.assertIsNone(self.verdict())
        self.assertIn("no verified disc", self.verdict(self.disc))
        os.environ["SA_ID_EXTRA"] = "1"
        self.assertIn("did not record its options", self.verdict())

    def test_options_are_title_scoped(self):
        self.record("vcs")
        os.environ["SA_ID_EXTRA"] = "1"
        self.assertIsNone(self.verdict(title="vcs"))
        os.environ["PS2X_RECOMP_FULL_PC"] = "1"
        self.assertIn("options changed", self.verdict(title="vcs"))

    def test_same_size_corruption_and_added_output(self):
        self.record()
        self.output.write_bytes(b"corrupt output")
        self.assertIn("output changed", self.verdict())
        self.output.write_bytes(b"fixture output")
        self.assertIsNone(self.verdict())
        self.output.with_name("unexpected.cpp").write_text("fixture")
        self.assertIn("output changed", self.verdict())

    def test_interruption_blocks_reuse_and_retry_preserves_incrementality(self):
        self.record()
        stamp = self.pack / packs.STAMP_NAME
        stamp.write_text("{}")
        vu1 = self.pack / "vu1" / "vu1_compiled.cpp"
        vu1.parent.mkdir()
        vu1.write_text("obsolete optional output")
        identity = packs.conversion_disc(self.pack, self.disc, "sa")
        unchanged_time = self.output.stat().st_mtime_ns
        staged = self.base / "fresh_ee"
        staged.mkdir()
        (staged / self.output.name).write_bytes(self.output.read_bytes())
        packs.sync_parts(self.pack, {"ee": staged, "vu1": self.base / "fresh_vu1"}, self.disc, identity)
        self.assertFalse(stamp.exists())
        self.assertIn("interrupted", self.verdict())
        self.assertFalse(vu1.exists())
        self.assertEqual(self.output.stat().st_mtime_ns, unchanged_time)
        self.record()
        stamp.write_text("{}")
        self.assertIn("interrupted", self.verdict())
        packs.finish_publish(self.pack)
        self.assertIsNone(self.verdict(self.disc))
        with patch.object(packs.filehash, "file_hash", side_effect=AssertionError("rehash after retirement")):
            self.assertIsNone(self.verdict(self.disc))

    def test_interrupted_publish_restores_prior_output_and_metadata(self):
        self.record()
        stamp = self.pack / packs.STAMP_NAME
        stamp.write_text('{"inputs":"converter-A"}')
        old_stamp = stamp.read_bytes()
        old_sidecar = (self.pack / packs.NAME).read_bytes()
        old_time = self.output.stat().st_mtime_ns
        identity = packs.conversion_disc(self.pack, self.disc, "sa")
        staged = self.base / "fresh_ee"
        staged.mkdir()
        (staged / self.output.name).write_bytes(b"new output")
        (staged / "added.cpp").write_bytes(b"new file")
        with self.assertRaisesRegex(RuntimeError, "synthetic interruption"):
            with packs.codepack_lock(self.pack):
                packs.sync_parts(self.pack, {"ee": staged}, self.disc, identity)
                self.assertEqual((self.pack / packs.PREVIOUS / "ee" / self.output.name).read_bytes(), b"fixture output")
                self.assertEqual(self.output.read_bytes(), b"new output")
                raise RuntimeError("synthetic interruption")
        self.assertFalse(stamp.exists())
        self.assertIn("interrupted", self.verdict())
        with packs.codepack_lock(self.pack):
            self.assertEqual(self.output.read_bytes(), b"fixture output")
            self.assertEqual(self.output.stat().st_mtime_ns, old_time)
            self.assertEqual(stamp.read_bytes(), old_stamp)
            self.assertEqual((self.pack / packs.NAME).read_bytes(), old_sidecar)
            self.assertFalse(self.output.with_name("added.cpp").exists())
            self.assertIsNone(self.verdict(self.disc))

    def test_unowned_snapshot_never_replaces_or_removes_output(self):
        foreign = self.pack / packs.PREVIOUS
        foreign.mkdir()
        (foreign / "keep").write_bytes(b"untouched")
        with self.assertRaisesRegex(OSError, "unrecognized"):
            with packs.codepack_lock(self.pack):
                self.fail("unrecognized backup was accepted")
        self.assertEqual(self.output.read_bytes(), b"fixture output")
        self.assertEqual((foreign / "keep").read_bytes(), b"untouched")

    def test_staging_path_is_marked_before_the_atomic_rename(self):
        stage = self.pack / packs.SNAPSHOT
        original = os.replace

        def interrupt_before_rename(src, dst):
            if dst == str(stage):
                self.assertFalse(stage.exists())
                self.assertEqual((Path(src) / packs.OWNER).read_bytes(), packs.OWNER_CONTENT)
                raise KeyboardInterrupt()
            original(src, dst)

        with patch.object(packs.os, "replace", side_effect=interrupt_before_rename), self.assertRaises(KeyboardInterrupt):
            packs.codepack_workspace(str(stage), create=True)
        with packs.codepack_lock(self.pack):
            self.assertFalse(stage.exists())
            self.assertEqual(self.output.read_bytes(), b"fixture output")

    def test_retired_cleanup_interrupt_does_not_revert_committed_output(self):
        self.record()
        identity = packs.conversion_disc(self.pack, self.disc, "sa")
        packs.begin_publish(self.pack, self.disc, identity)
        new_output = self.output.with_name("new_file")
        new_output.write_bytes(b"published output")
        os.replace(new_output, self.output)
        self.record()

        with patch.object(packs.shutil, "rmtree", side_effect=KeyboardInterrupt), self.assertRaises(KeyboardInterrupt):
            packs.finish_publish(self.pack)
        self.assertFalse(packs.codepack_interrupted(self.pack))
        retired, = self.pack.glob(packs.DISPOSABLE + "*")
        self.assertEqual((retired / packs.OWNER).read_bytes(), packs.OWNER_CONTENT)
        unrelated = self.pack / (packs.DISPOSABLE + "unowned")
        unrelated.mkdir()
        (unrelated / "keep").write_bytes(b"do not touch")
        with packs.codepack_lock(self.pack):
            self.assertFalse(retired.exists())
            self.assertEqual(self.output.read_bytes(), b"published output")
            self.assertEqual((unrelated / "keep").read_bytes(), b"do not touch")
            self.assertIsNone(self.verdict(self.disc))

    def test_malformed_disc_digest_is_unknown_provenance(self):
        self.record()
        data = packs.read_codepack(self.pack)
        data["disc"]["sha256"] = [1, 2]
        packs.write_codepack_sidecar(self.pack, data)
        self.assertIn("no verified disc identity", self.verdict(self.disc))

    def test_non_linking_drive_can_recover(self):
        identity = packs.conversion_disc(self.pack, self.disc, "sa")
        with patch.object(packs.os, "link", side_effect=OSError(errno.ENOTSUP, "no links")):
            packs.begin_publish(self.pack, self.disc, identity)
            self.output.write_bytes(b"incomplete")
            packs.recover_codepack(self.pack)
        self.assertEqual(self.output.read_bytes(), b"fixture output")

    def test_publishers_share_output_and_scratch_locks(self):
        another = self.base / "another"
        scratch = self.base / "build"
        with packs.codepack_lock(self.pack, scratch):
            with self.assertRaisesRegex(OSError, "another conversion"):
                with packs.codepack_lock(self.pack):
                    self.fail("the second publisher should be rejected")
            with self.assertRaisesRegex(OSError, "another conversion"):
                with packs.codepack_lock(another, scratch):
                    self.fail("the shared scratch directory should be locked")
            with packs.codepack_lock(another):
                self.assertTrue(another.is_dir())

    def test_disc_change_keeps_old_stamp_before_publish(self):
        stamp = self.pack / packs.STAMP_NAME
        stamp.write_text("{}")
        identity = packs.conversion_disc(self.pack, self.disc, "sa")
        self.disc.write_bytes(b"disc changed mid-conversion")
        with self.assertRaisesRegex(OSError, "changed during conversion"):
            packs.begin_publish(self.pack, self.disc, identity)
        self.assertTrue(stamp.exists())
        self.assertFalse(packs.codepack_interrupted(self.pack))

    def test_local_kept_archive_requires_matching_disc_and_intact_output(self):
        self.record()
        (self.pack / packs.STAMP_NAME).write_text('{"inputs":"converter-A","revision":0}')
        hidden = self.pack / packs.PREVIOUS
        hidden.mkdir()
        (hidden / "unrelated").write_bytes(b"not kept")
        archive = self.base / "cache.zip"
        target = self.base / "restored"
        self.assertGreater(device_pack.keep(str(archive), str(self.base), [], 0), 0)
        with zipfile.ZipFile(archive) as saved:
            self.assertEqual(set(saved.namelist()), {
                "generated/" + packs.NAME, "generated/" + packs.STAMP_NAME, "generated/ee/register_functions.cpp",
            })

        def restore(disc):
            device_pack.restore_generated(archive, target, "converter-A", 0, disc=disc, title="sa",
                                          validate=lambda root: packs.why_codepack_stale(root, "sa", "converter-A", disc))

        mismatch = self.base / "different.iso"
        mismatch.write_bytes(b"synthetic disc B")
        restore(mismatch)
        self.assertFalse(target.exists())
        restore(self.disc)
        self.assertEqual((target / "ee" / self.output.name).read_bytes(), self.output.read_bytes())

        (target / "keep").write_bytes(b"existing output is untouched")
        restore(self.disc)
        self.assertEqual((target / "keep").read_bytes(), b"existing output is untouched")

        corrupt = self.base / "corrupt.zip"
        with zipfile.ZipFile(archive) as saved, zipfile.ZipFile(corrupt, "w") as damaged:
            for name in saved.namelist():
                data = b"changed output" if name.endswith("register_functions.cpp") else saved.read(name)
                damaged.writestr(name, data)
        target = self.base / "rejected"
        archive = corrupt
        restore(self.disc)
        self.assertFalse(target.exists())

    def test_kept_archive_with_legacy_stamp_has_no_explicit_disc_provenance(self):
        archive = self.base / "legacy.zip"
        target = self.base / "restored"
        with zipfile.ZipFile(archive, "w") as saved:
            saved.writestr("generated/" + packs.STAMP_NAME, json.dumps({"inputs": "converter-A"}))
            saved.writestr("generated/ee/register_functions.cpp", "legacy")
        with contextlib.redirect_stdout(io.StringIO()):
            device_pack.restore_generated(archive, target, "converter-A", 0, disc=self.disc, title="sa")
        self.assertFalse(target.exists())

    def test_warm_build_never_discovers_a_disc(self):
        tc = Mock()
        tc.requested_iso.return_value = None
        converter = Mock()
        converter.why_recompile.return_value = None
        convert = Mock()
        with contextlib.redirect_stdout(io.StringIO()) as out:
            selected = packs.ensure_generated(tc, converter, "lcs", self.pack, None, "", convert)
        self.assertIsNone(selected)
        self.assertIn("unknown disc provenance", out.getvalue())
        tc.find_iso.assert_not_called()
        convert.assert_not_called()

    def test_unsuitable_explicit_disc_recompiles_the_selected_disc(self):
        tc = Mock()
        tc.requested_iso.return_value = self.disc
        converter = Mock()
        converter.why_recompile.return_value = "the selected disc does not match the local codepack"
        convert = Mock()
        with contextlib.redirect_stdout(io.StringIO()):
            selected = packs.ensure_generated(tc, converter, "bully", self.pack, None, str(self.disc), convert)
        self.assertEqual(selected, self.disc)
        tc.find_iso.assert_not_called()
        convert.assert_called_once_with(self.disc)
        converter.why_recompile.assert_called_once_with("bully", self.pack, disc=self.disc)


if __name__ == "__main__":
    unittest.main()
