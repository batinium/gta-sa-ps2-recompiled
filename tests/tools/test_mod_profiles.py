#!/usr/bin/env python3
"""Unit tests for the mod profiles (tools/mod_profiles.py through tools/mods.py): a temp mods folder with empty mod
folders, never the real one.

    python3 -m unittest discover -s tests/tools -v       (or: python3 tests/tools/test_mod_profiles.py)
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
MODS = os.path.join(REPO, "tools", "mods.py")
sys.path.insert(0, os.path.join(REPO, "tools"))
import mod_profiles as mp  # noqa: E402


class Root:
    """A temp data folder: <tmp>/mods with a few mod folders (each with one file), mods_meta.json beside it."""

    def __init__(self, names=("Alpha", "Bravo", "Charlie")):
        self.names = names

    def __enter__(self):
        self.tmp = tempfile.mkdtemp(prefix="modprof_")
        self.root = os.path.join(self.tmp, "mods")
        for n in self.names:
            os.makedirs(os.path.join(self.root, n))
            with open(os.path.join(self.root, n, n.lower().replace(" ", "_") + ".dff"), "wb") as f:
                f.write(b"model " + n.encode())
        self.env = dict(os.environ, SA_MODS_DIR=self.root, SA_DATA_DIR=self.tmp,
                        SA_SETTINGS_INI=os.path.join(self.tmp, "none.ini"))
        self.env.pop("SA_MODS_META", None)
        self.env.pop("SA_PROGRESS", None)
        return self

    def __exit__(self, *a):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run(self, *args, ok=True):
        p = subprocess.run([sys.executable, MODS] + list(args), env=self.env, capture_output=True, text=True, timeout=60)
        if ok and p.returncode != 0:
            raise AssertionError("mods.py %s failed: %s%s" % (" ".join(args), p.stdout, p.stderr))
        return p

    def doc(self, *args):
        return json.loads(self.run(*(list(args) + ["--json"])).stdout)

    def state(self):
        """{folder: (enabled, priority)} as the game reads it."""
        return {k: (v["enabled"], v["priority"]) for k, v in mp.live_state(self.root).items()}

    def ini(self):
        with open(os.path.join(self.root, "modmanager.ini"), encoding="utf-8") as f:
            return f.read()

    def tree(self):
        """Every path and file content under the mods folder except modmanager.ini: what must never change."""
        out = {}
        for d, dirs, files in os.walk(self.root):
            for n in dirs:
                out[os.path.relpath(os.path.join(d, n), self.root)] = None
            for n in files:
                if n != "modmanager.ini":
                    with open(os.path.join(d, n), "rb") as f:
                        out[os.path.relpath(os.path.join(d, n), self.root)] = f.read()
        return out

    @property
    def meta_file(self):
        return os.path.join(self.tmp, "mods_meta.json")

    def snaps(self):
        d = os.path.join(self.tmp, "mods_snapshots")
        return sorted(os.listdir(d)) if os.path.isdir(d) else []


class ProfileTests(unittest.TestCase):
    def test_create_switch_flips_enabled_state(self):
        with Root() as r:
            before = r.tree()
            r.run("profile", "new", "all")
            r.run("disable", "Bravo")
            r.run("profile", "new", "noB")
            self.assertEqual(r.state()["Bravo"][0], False)
            d = r.doc("profile", "switch", "all")
            self.assertEqual([c["folder"] for c in d["changes"]], ["Bravo"])
            self.assertTrue(r.state()["Bravo"][0])
            self.assertIn("Bravo=1", r.ini())
            self.assertEqual(len(r.snaps()), 1)
            r.run("profile", "switch", "noB")
            self.assertEqual(r.state(), {"Alpha": (True, 50), "Bravo": (False, 50), "Charlie": (True, 50)})
            self.assertEqual(len(r.snaps()), 2)
            self.assertEqual(r.doc("profile", "list")["active"], "noB")
            self.assertEqual(r.tree(), before, "a mod folder was renamed, moved or changed")

    def test_dry_run_changes_nothing(self):
        with Root() as r:
            r.run("profile", "new", "none", "--empty")
            r.run("enable-all")
            ini = r.ini()
            d = r.doc("profile", "switch", "none", "--dry-run")
            self.assertEqual(len(d["changes"]), 3)
            self.assertEqual(r.ini(), ini)
            self.assertEqual(r.snaps(), [])
            self.assertIsNone(r.doc("profile", "list")["active"])

    def test_order_becomes_priorities_and_allow_is_kept(self):
        with Root() as r:
            with open(os.path.join(r.root, "modmanager.ini"), "w") as f:
                f.write("[enabled]\nAlpha=1\n[priority]\n[allow]\nCharlie=cleo_globals\n")
            meta = mp.empty_meta()
            meta["profiles"].append({"name": "p", "enabled": ["Alpha", "charlie", "Ghost"],
                                     "order": ["Charlie", "Bravo", "Alpha"]})
            mp.write_json_atomic(r.meta_file, meta)
            d = r.doc("profile", "switch", "p")
            self.assertEqual(d["missing"], ["Ghost"])
            st = r.state()
            self.assertLess(st["Charlie"][1], st["Bravo"][1])
            self.assertLess(st["Bravo"][1], st["Alpha"][1])
            self.assertEqual([st[n][0] for n in ("Alpha", "Bravo", "Charlie")], [True, False, True])
            self.assertIn("Charlie=cleo_globals", r.ini())
            self.assertFalse(os.path.exists(os.path.join(r.root, "Ghost")), "a missing folder was created")
            # the same order again: the priorities are not rewritten
            self.assertEqual(r.doc("profile", "switch", "p")["changes"], [])

    def test_save_rename_delete(self):
        with Root() as r:
            r.run("profile", "new", "a", "--activate")
            r.run("disable", "Alpha")
            r.run("profile", "save")  # the active one
            self.assertEqual(r.doc("profile", "show", "a")["enabled"], ["Bravo", "Charlie"])
            r.run("profile", "rename", "a", "Racing")
            self.assertEqual(r.doc("profile", "list")["active"], "Racing")
            self.assertNotEqual(r.run("profile", "new", "racing", ok=False).returncode, 0)
            r.run("profile", "delete", "Racing")
            d = r.doc("profile", "list")
            self.assertEqual((d["profiles"], d["active"]), ([], None))
            self.assertNotEqual(r.run("profile", "switch", "Racing", ok=False).returncode, 0)


class SnapshotTests(unittest.TestCase):
    def test_restore_puts_state_back(self):
        with Root() as r:
            r.run("profile", "new", "none", "--empty")
            r.run("disable", "Charlie")
            r.run("later", "Alpha")
            before = r.state()
            r.run("profile", "switch", "none")
            self.assertFalse(any(e for e, _ in r.state().values()))
            sid = r.doc("snapshot", "list")["snapshots"][0]["id"]
            d = r.doc("snapshot", "restore", sid)
            self.assertEqual(r.state(), before)
            self.assertTrue(d["snapshot"])  # a snapshot of the state before the restore
            self.assertEqual(len(r.snaps()), 2)

    def test_restore_with_meta(self):
        with Root() as r:
            r.run("meta", "set", "Alpha", "--name", "Old name")
            r.run("snapshot", "take")
            r.run("meta", "set", "Alpha", "--name", "New name")
            sid = r.doc("snapshot", "list")["snapshots"][0]["id"]
            r.run("snapshot", "restore", sid)
            self.assertEqual(r.doc("meta", "show", "Alpha")["display_name"], "New name")
            r.run("snapshot", "restore", sid, "--with-meta")
            self.assertEqual(r.doc("meta", "show", "Alpha")["display_name"], "Old name")

    def test_keeps_last_20(self):
        with Root() as r:
            meta = mp.empty_meta()
            for _ in range(25):
                mp.take_snapshot(r.root, meta, "t")
            self.assertEqual(len(r.snaps()), 20)


class MetaTests(unittest.TestCase):
    def test_names_fall_back(self):
        with Root(("SKATE_SHIT - Other shit", "Plain", "Named")) as r:
            with open(os.path.join(r.root, "Named", "mod.ini"), "w") as f:
                f.write("name=From mod.ini\n")
            # the installer's pack-part name loses to the index's cleaned one
            with open(os.path.join(r.root, "SKATE_SHIT - Other shit", "mod.ini"), "w") as f:
                f.write("name=Other shit\npack=SKATE_SHIT\n")
            rows = {m["folder"]: m for m in r.doc("meta", "list")["mods"]}
            skate = rows["SKATE_SHIT - Other shit"]
            self.assertEqual((skate["display_source"], skate["category"]), ("index", "maps"))
            self.assertNotIn("shit", skate["display_name"].lower())
            # a name the player typed in the Mod Bay (edited=name) wins over the index
            with open(os.path.join(r.root, "SKATE_SHIT - Other shit", "mod.ini"), "a") as f:
                f.write("edited=description,name\n")
            self.assertEqual(r.doc("meta", "show", "SKATE_SHIT - Other shit")["display_source"], "mod.ini")
            os.remove(os.path.join(r.root, "SKATE_SHIT - Other shit", "mod.ini"))
            self.assertEqual((rows["Plain"]["display_name"], rows["Plain"]["display_source"]), ("Plain", "folder"))
            self.assertEqual(rows["Named"]["display_name"], "From mod.ini")
            r.run("meta", "set", "SKATE_SHIT - Other shit", "--name", "Skate park")
            self.assertEqual(r.doc("meta", "show", "SKATE_SHIT - Other shit")["display_name"], "Skate park")
            r.run("meta", "set", "SKATE_SHIT - Other shit", "--name", "")
            self.assertEqual(r.doc("meta", "show", "SKATE_SHIT - Other shit")["display_source"], "index")
            self.assertTrue(os.path.isdir(os.path.join(r.root, "SKATE_SHIT - Other shit")))

    def test_set_fields_and_categories(self):
        with Root() as r:
            d = r.doc("meta", "set", "Bravo", "--category", "My Stuff", "--tag", "night", "--tag", "Night", "--tag", "hd",
                      "--note", "try with Alpha", "--order", "80")
            self.assertEqual((d["category"], d["tags"], d["note"], d["order"], d["priority"]),
                             ("My Stuff", ["night", "hd"], "try with Alpha", 80, 80))
            self.assertIn("Bravo=80", r.ini())
            self.assertEqual(r.doc("meta", "categories")["categories"][-1], "My Stuff")
            self.assertEqual([m["folder"] for m in r.doc("meta", "list", "--category", "my stuff")["mods"]], ["Bravo"])
            self.assertEqual([m["folder"] for m in r.doc("meta", "list", "--tag", "HD")["mods"]], ["Bravo"])
            r.run("meta", "set", "Bravo", "--untag", "night")
            self.assertEqual(r.doc("meta", "show", "Bravo")["tags"], ["hd"])
            self.assertNotEqual(r.run("meta", "set", "Bravo", "--order", "300", ok=False).returncode, 0)
            self.assertNotEqual(r.run("meta", "set", "Nope", "--name", "x", ok=False).returncode, 0)
            self.assertNotEqual(r.run("meta", "set", "../mods", "--name", "x", ok=False).returncode, 0)

    def test_corrupt_file_is_moved_aside(self):
        with Root() as r:
            with open(r.meta_file, "w") as f:
                f.write("{not json")
            d = r.doc("meta", "list")
            self.assertEqual(len(d["mods"]), 3)
            aside = [n for n in os.listdir(r.tmp) if n.startswith("mods_meta.json.corrupt-")]
            self.assertEqual(len(aside), 1)
            with open(os.path.join(r.tmp, aside[0])) as f:
                self.assertEqual(f.read(), "{not json")

    def test_wrong_types_and_unknown_keys(self):
        with Root() as r:
            with open(r.meta_file, "w") as f:
                json.dump({"version": 1, "future_key": {"x": 1}, "mods": {"Alpha": {"tags": "oops", "order": "9",
                                                                                     "stage2": True}, "Bravo": 5},
                           "profiles": [{"name": "ok", "enabled": "bad"}, 7, {"no": "name"}], "active": 3}, f)
            row = r.doc("meta", "show", "Alpha")
            self.assertEqual((row["tags"], row["order"]), ([], None))
            r.run("meta", "set", "Alpha", "--note", "n")
            with open(r.meta_file) as f:
                meta = json.load(f)
            self.assertEqual(meta["future_key"], {"x": 1})
            self.assertTrue(meta["mods"]["Alpha"]["stage2"])
            self.assertEqual([p["name"] for p in meta["profiles"]], ["ok"])
            self.assertEqual(meta["profiles"][0]["enabled"], [])

    def test_newer_version_is_not_touched(self):
        with Root() as r:
            with open(r.meta_file, "w") as f:
                f.write('{"version": 2, "mods": {}}')
            p = r.run("meta", "set", "Alpha", "--name", "x", ok=False)
            self.assertNotEqual(p.returncode, 0)
            with open(r.meta_file) as f:
                self.assertEqual(f.read(), '{"version": 2, "mods": {}}')


class ExportImportTests(unittest.TestCase):
    def test_round_trip_json_and_zip(self):
        for ext in (".json", ".zip"):
            with Root() as r:
                r.run("meta", "set", "Alpha", "--name", "A!", "--category", "Odd", "--tag", "t")
                r.run("profile", "new", "p1")
                out = os.path.join(r.tmp, "backup" + ext)
                r.run("export", out)
                if ext == ".zip":
                    with zipfile.ZipFile(out) as z:
                        self.assertEqual(z.namelist(), ["mods_meta.json"])
                with open(r.meta_file) as f:
                    original = json.load(f)
                os.remove(r.meta_file)
                d = r.doc("import", out)
                self.assertEqual((d["mods"], d["profiles_added"], d["missing"]), (["Alpha"], ["p1"], []))
                with open(r.meta_file) as f:
                    self.assertEqual(json.load(f)["mods"], original["mods"])
                self.assertEqual(r.doc("meta", "show", "Alpha")["category"], "Odd")
                self.assertEqual(len(r.snaps()), 1)  # the snapshot before the import

    def test_import_merges_and_lists_missing(self):
        with Root() as r:
            r.run("meta", "set", "Alpha", "--name", "Mine", "--note", "keep")
            r.run("profile", "new", "local")
            src = os.path.join(r.tmp, "in.json")
            with open(src, "w") as f:
                json.dump({"version": 1, "mods": {"Alpha": {"display_name": "Theirs"}, "Not Here": {"note": "x"}},
                           "profiles": [{"name": "theirs", "enabled": ["Alpha", "Gone"], "order": []}]}, f)
            ini = os.path.exists(os.path.join(r.root, "modmanager.ini")) and r.ini()
            dry = r.doc("import", src, "--dry-run")
            self.assertEqual(dry["missing"], ["Gone", "Not Here"])
            self.assertEqual(r.doc("meta", "show", "Alpha")["display_name"], "Mine")
            r.run("import", src)
            row = r.doc("meta", "show", "Alpha")
            self.assertEqual((row["display_name"], row["note"]), ("Theirs", "keep"))
            self.assertEqual(sorted(p["name"] for p in r.doc("profile", "list")["profiles"]), ["local", "theirs"])
            self.assertFalse(os.path.exists(os.path.join(r.root, "Not Here")))
            self.assertFalse(os.path.exists(os.path.join(r.root, "Gone")))
            self.assertEqual(os.path.exists(os.path.join(r.root, "modmanager.ini")) and r.ini(), ini)

    def test_bad_imports_refused(self):
        with Root() as r:
            bad = os.path.join(r.tmp, "bad.zip")
            with zipfile.ZipFile(bad, "w") as z:
                z.writestr("other.txt", "x")
            self.assertNotEqual(r.run("import", bad, ok=False).returncode, 0)
            txt = os.path.join(r.tmp, "bad.json")
            with open(txt, "w") as f:
                f.write("[1, 2]")
            self.assertNotEqual(r.run("import", txt, ok=False).returncode, 0)
            self.assertFalse(os.path.exists(r.meta_file))


class HelperTests(unittest.TestCase):
    def test_spread_priorities(self):
        self.assertEqual(mp.spread_priorities(1), [50])
        self.assertEqual(mp.spread_priorities(2), [1, 100])
        for n in (3, 53, 100):
            s = mp.spread_priorities(n)
            self.assertEqual((len(set(s)), s[0], s[-1]), (n, 1, 100))
            self.assertEqual(s, sorted(s))

    def test_atomic_write_leaves_no_temp(self):
        tmp = tempfile.mkdtemp(prefix="modprof_")
        try:
            p = os.path.join(tmp, "x.json")
            mp.write_json_atomic(p, {"a": 1})
            mp.write_json_atomic(p, {"a": 2})
            self.assertEqual(os.listdir(tmp), ["x.json"])
            with open(p) as f:
                self.assertEqual(json.load(f), {"a": 2})
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
