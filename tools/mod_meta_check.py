#!/usr/bin/env python3
"""The launcher's mod profiles model (launcher/model/mod_meta.cpp, C++) against tools/mod_profiles.py (stage 1): both on
the same scratch mods folder, each reading what the other wrote. Standard library and a C++ compiler only; everything
happens in a temporary folder (SA_MODS_DIR, SA_MODS_META unset), nothing else is read or written.

    python3 tools/mod_meta_check.py [--keep]

Builds tests/mod_meta/mod_meta_cli.cpp with launcher/model/mod_meta.cpp, src/game/sa_mod_install.cpp and
src/platform/touch/touch_json.cpp (build/mod_meta_check/), then checks:
  * the mods as each one describes them (display name + its source, category + its source, tags, note, order, on, priority)
  * Python's file read by C++ and C++'s written back: unknown keys at the top, in a mod and in a profile kept
  * profile switch: the same modmanager.ini bytes from both (also with a load order), [allow] kept, snapshots each can list
    and restore, a switch and a restore putting the switches back exactly
  * meta set, profile new / save / rename / delete, export / import both ways, keep-20, a newer version refused (file
    untouched), a corrupt file moved aside
Exits non-zero on a difference.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402  (build_test; ROOT)

ROOT = headless.ROOT

SOURCES = ["tests/mod_meta/mod_meta_cli.cpp", "launcher/model/mod_meta.cpp", "src/game/sa_mod_install.cpp",
           "src/platform/touch/touch_json.cpp"]
DEPS = ["launcher/model/mod_meta.h", "src/util/*.h", "src/game/sa_mod_install.h", "src/game/sa_modmgr_meta.h",
        "src/platform/touch/touch_json.h"]
SEED = os.path.join(ROOT, "tools", "mod_index_seed.json")
INDEXED = "1189002124_Express Train"  # a folder name the mod index knows (display + category)
FIELDS = ("folder", "display_name", "display_source", "category", "category_source", "tags", "note", "order", "enabled",
          "priority", "indexed", "status")
failures = []
counted = [0]


def check(ok, what):
    counted[0] += 1
    if not ok:
        failures.append(what)
        print("FAIL ", what)
    return ok


class Pair:
    """One scratch mods folder (mods_meta.json beside it) driven by both sides."""

    def __init__(self, exe, base):
        self.exe, self.base = exe, base
        self.root = os.path.join(base, "mods")
        self.env = {k: v for k, v in os.environ.items() if k not in ("SA_MODS_META", "SA_MODS_DIR", "SA_SETTINGS_INI")}
        self.env["SA_MODS_DIR"] = self.root
        self.meta = os.path.join(base, "mods_meta.json")

    def py(self, *args, ok=True):
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "mods.py"), "--json", *args], env=self.env,
                           capture_output=True, text=True, cwd=ROOT, timeout=120)
        if ok and r.returncode != 0:
            check(False, "mods.py %s: %s" % (" ".join(args), r.stderr.strip()[-300:]))
            return {}
        if r.returncode != 0:
            return {"error": r.stderr}
        out = r.stdout
        return json.loads(out[:out.rfind("}") + 1]) if "{" in out else {}

    def cpp(self, *args, ok=True):
        r = subprocess.run([self.exe, self.root, SEED, *args], env=self.env, capture_output=True, text=True, timeout=60)
        if ok and r.returncode != 0:
            check(False, "mod_meta_cli %s: %s" % (" ".join(args), r.stderr.strip()[-300:]))
            return {}
        if r.returncode != 0:
            return {"error": r.stderr, "code": r.returncode}
        return json.loads(r.stdout)

    def ini(self):
        with open(os.path.join(self.root, "modmanager.ini"), encoding="utf-8") as f:
            return f.read()

    def doc(self):
        with open(self.meta, encoding="utf-8") as f:
            return json.load(f)

    def write_doc(self, doc):
        with open(self.meta, "w", encoding="utf-8") as f:
            json.dump(doc, f, indent=1, ensure_ascii=False)


def make_mods(root):
    def mod(name, ini=None):
        os.makedirs(os.path.join(root, name))
        with open(os.path.join(root, name, "car.dff"), "wb") as f:
            f.write(b"x" * 64)
        if ini is not None:
            with open(os.path.join(root, name, "mod.ini"), "w", encoding="utf-8") as f:
                f.write(ini)
    mod("Alpha", "name=Alpha Car\nauthor=Someone\n")
    mod("Bravo", "name=Bravo by me\nedited=name, description\n")
    mod("Charlie", "enabled=0\npriority=30\n")
    mod(INDEXED, "name=Other shit\n")
    mod("Delta")
    mod("Écho üml")  # a non-ASCII folder name
    os.makedirs(os.path.join(root, "_install"))
    os.makedirs(os.path.join(root, ".hidden"))
    with open(os.path.join(root, "modmanager.ini"), "w", encoding="utf-8") as f:
        f.write("[enabled]\nAlpha=1\n\n[priority]\nAlpha=60\n\n[allow]\nAlpha=cleo_globals\n")


def described_rows(doc):
    return [{k: m.get(k) for k in FIELDS} for m in doc.get("mods", [])]


def same_list(p, what):
    a, b = described_rows(p.py("meta", "list")), described_rows(p.cpp("list"))
    if not check(a == b and len(a) == 6, "%s: the mods as Python and C++ describe them" % what):
        for x, y in zip(a, b):
            if x != y:
                print("   py ", x, "\n   cpp", y)


def live_switches(p):
    return [(m["folder"], m["enabled"], m["priority"]) for m in p.py("meta", "list").get("mods", [])]


def main():
    if "-h" in sys.argv or "--help" in sys.argv:
        print(__doc__)
        return 0
    keep = "--keep" in sys.argv
    exe = headless.build_test("mod_meta_check", SOURCES, deps=DEPS, flags=("-std=c++20", "-O1", "-Wall", "-Wno-deprecated-declarations"), includes=["launcher"],
                              label="mod-meta-check")
    work = tempfile.mkdtemp(prefix="sa_mod_meta_")
    try:
        p = Pair(exe, os.path.join(work, "one"))
        make_mods(p.root)

        # 1. Python writes, C++ reads (no file yet: both describe the same)
        same_list(p, "no mods_meta.json")
        p.py("profile", "new", "Current")
        p.py("profile", "new", "Vanilla", "--empty")
        p.py("meta", "set", "Alpha", "--name", "Alpha Renamed", "--category", "cars", "--tag", "t1", "--tag", "t2", "--note", "n1",
             "--order", "70")
        p.py("meta", "set", "Delta", "--category", "My stuff")
        doc = p.doc()
        doc["x_top"] = {"keep": [1, "two"]}
        doc["mods"]["Alpha"]["x_mod"] = 3
        doc["profiles"][0]["x_prof"] = True
        p.write_doc(doc)
        same_list(p, "Python's file")
        start = live_switches(p)  # (meta set --order moved Alpha)
        cp = p.cpp("profiles")["profiles"]
        pp = p.py("profile", "list")["profiles"]
        check([(x["name"], x["active"], x["enabled"], x["missing"]) for x in cp] ==
              [(x["name"], x["active"], x["enabled"], x["missing"]) for x in pp], "profile list: Python and C++")
        check(p.cpp("categories")["categories"] == p.py("meta", "categories")["categories"], "categories: Python and C++")

        # 2. the same switch from both sides: identical modmanager.ini
        q = Pair(exe, os.path.join(work, "two"))
        shutil.copytree(p.base, q.base)
        r = p.cpp("switch", "Vanilla", "--dry-run")
        rp = q.py("profile", "switch", "Vanilla", "--dry-run")
        check(r.get("changes") == rp.get("changes"), "switch --dry-run: the same changes")
        check(not os.path.isdir(os.path.join(p.base, "mods_snapshots")), "dry run: no snapshot")
        r = p.cpp("switch", "Vanilla")
        q.py("profile", "switch", "Vanilla")
        check(p.ini() == q.ini(), "switch Vanilla: modmanager.ini byte for byte the same")
        check("Alpha=cleo_globals" in p.ini(), "switch: [allow] kept")
        check(all(not on for _, on, _ in live_switches(p)), "switch Vanilla: every mod off")
        d = p.doc()
        check(d.get("x_top") == {"keep": [1, "two"]} and d["mods"]["Alpha"].get("x_mod") == 3 and
              d["profiles"][0].get("x_prof") is True, "C++ wrote the file: unknown keys kept")
        check(d.get("active") == "Vanilla" and d.get("version") == 1, "C++ wrote the file: active, version")
        check(p.py("profile", "list").get("active") == "Vanilla", "Python reads C++'s active profile")
        snaps = p.py("snapshot", "list")["snapshots"]
        check(len(snaps) == 1 and snaps[0]["id"] == r.get("snapshot") and snaps[0]["enabled"] == sum(on for _, on, _ in start),
              "Python lists C++'s snapshot")
        p.cpp("switch", "Current")
        check(live_switches(p) == start, "switch back (C++): the switches as at the start")
        # a load order: reversed, through Python's file
        d = p.doc()
        d["profiles"].append({"name": "Ordered", "enabled": [m for m, _, _ in start], "order": [m for m, _, _ in reversed(start)]})
        p.write_doc(d)
        shutil.rmtree(q.base)
        shutil.copytree(p.base, q.base)
        rc, rp = p.cpp("switch", "Ordered"), q.py("profile", "switch", "Ordered")
        check(p.ini() == q.ini() and rc.get("changes") == rp.get("changes"), "switch with a load order: the same priorities")
        check(p.doc()["mods"]["Alpha"].get("order") == q.doc()["mods"]["Alpha"].get("order"), "switch: the mods' order synced alike")
        same_list(p, "after an ordered switch")

        # 3. snapshots across: Python restores C++'s, C++ restores Python's
        first = p.cpp("snapshots")["snapshots"][0]["id"]
        p.py("snapshot", "restore", first)
        check(live_switches(p) == start, "Python restores C++'s first snapshot: the start again")
        p.py("profile", "switch", "Vanilla")
        sid = p.py("snapshot", "list")["snapshots"][-1]["id"]
        p.cpp("restore", sid)
        check(live_switches(p) == start, "C++ restores Python's snapshot: the start again")
        before = p.doc()
        p.cpp("switch", "Vanilla")
        undo = p.cpp("snapshots")["snapshots"][-1]["id"]
        p.cpp("restore", undo, "--with-meta")
        after = p.doc()
        check(live_switches(p) == start and after.get("active") == before.get("active"), "undo (restore --with-meta): switches and active back")

        # 4. meta set from C++, read by Python
        p.cpp("set", "Bravo", "--name", "  Bravo X  ", "--category", "AUDIO", "--tags", "a, b,A", "--note", "hello")
        s = p.py("meta", "show", "Bravo")
        check((s.get("display_name"), s.get("display_source"), s.get("category"), s.get("tags"), s.get("note")) ==
              ("Bravo X", "meta", "audio", ["a", "b"], "hello"), "C++ meta set read by Python")
        p.cpp("set", "Bravo", "--name", "", "--tags", "", "--note", "", "--category", "")
        check("Bravo" not in p.doc()["mods"], "C++ meta set: everything cleared drops the entry")
        p.cpp("set", "Charlie", "--category", "Brand New", "--order", "12")
        check("Brand New" in p.py("meta", "categories")["categories"] and "Charlie=12" in p.ini(),
              "C++ meta set: a new category, --order writes [priority]")
        check("error" in p.cpp("set", "Nope", "--name", "x", ok=False), "meta set: an unknown folder is refused")
        check("error" in p.cpp("set", "../x", "--name", "x", ok=False), "meta set: a path is refused")
        same_list(p, "after C++ meta set")

        # 5. profiles from C++
        p.cpp("new", "Third")
        check("error" in p.cpp("new", "third", ok=False), "new: the same name (any case) is refused")
        check("error" in p.cpp("new", "", ok=False) and "error" in p.cpp("new", "x" * 81, ok=False), "new: bad names refused")
        p.cpp("rename", "Third", "Fourth")
        p.cpp("save", "Fourth")
        names = [x["name"] for x in p.py("profile", "list")["profiles"]]
        check(names == ["Current", "Vanilla", "Ordered", "Fourth"] and p.doc()["active"] == "Fourth", "new / rename / save from C++")
        p.cpp("delete", "Fourth")
        check(p.doc()["active"] is None and "Fourth" not in [x["name"] for x in p.doc()["profiles"]], "delete from C++")

        # 6. export / import both ways
        exp_c, exp_p = os.path.join(work, "c.json"), os.path.join(work, "p.json")
        p.cpp("export", exp_c)
        r = p.py("import", exp_c, "--dry-run")
        check(r.get("mods") == [] and r.get("profiles_added") == [] and r.get("profiles_replaced") == [],
              "Python reads C++'s export: nothing new")
        p.py("export", exp_p)
        fresh = Pair(exe, os.path.join(work, "three"))
        make_mods(fresh.root)
        r = fresh.cpp("import", exp_p)
        check(r.get("profiles_added") == 3 and r.get("mods") == len(p.doc()["mods"]) and r.get("snapshot"),
              "C++ imports Python's export (snapshot first)")
        check(fresh.doc()["mods"] == p.doc()["mods"] and fresh.doc()["active"] is None, "import: entries merged, active unchanged")
        check("error" in fresh.cpp("export", os.path.join(work, "x.zip"), ok=False), "export .zip refused in C++ (tools/mods.py's)")
        p.py("export", os.path.join(work, "p.zip"))
        check("error" in fresh.cpp("import", os.path.join(work, "p.zip"), ok=False), "import .zip refused in C++ with a message")

        # 7. keep 20
        for i in range(24):
            fresh.cpp("take", "t%d" % i)
        check(len(os.listdir(os.path.join(fresh.base, "mods_snapshots"))) == 20 and
              len(fresh.py("snapshot", "list")["snapshots"]) == 20, "snapshots: the newest 20 kept")

        # 8. a newer version is never written; a corrupt file moved aside
        d = fresh.doc()
        d["version"] = 2
        fresh.write_doc(d)
        with open(fresh.meta, "rb") as f:
            raw = f.read()
        r = fresh.cpp("new", "X", ok=False)
        with open(fresh.meta, "rb") as f:
            check("error" in r and "meta_version" in r["error"] and f.read() == raw, "version 2: refused, file untouched")
        check(fresh.cpp("list")["writable"] is False, "version 2: read only")
        with open(fresh.meta, "w") as f:
            f.write("{not json")
        r = fresh.cpp("list")
        aside = [n for n in os.listdir(fresh.base) if n.startswith("mods_meta.json.corrupt-")]
        check(r["warning"] and len(aside) == 1 and not os.path.exists(fresh.meta), "corrupt: moved aside, an empty one used")
        rows_c = described_rows(r)
        check(len(rows_c) == 6 and rows_c[0]["display_source"] in ("folder", "mod.ini", "index"), "corrupt: the mods still listed")

        # 9. the mod folders themselves: never renamed, created or changed (only modmanager.ini)
        names = sorted(n for n in os.listdir(p.root))
        check(names == sorted(["Alpha", "Bravo", "Charlie", INDEXED, "Delta", "Écho üml", "_install", ".hidden",
                               "modmanager.ini"]), "mods folder: the same folders, nothing created")
    finally:
        if keep:
            print("kept", work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("mod_meta_check: %d checks, %d failed" % (counted[0], len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
