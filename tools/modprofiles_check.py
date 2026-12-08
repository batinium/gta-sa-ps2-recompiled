#!/usr/bin/env python3
"""The game's profile layer (src/game/sa_modprofiles.cpp: what F5 > Mods > Profile calls) against tools/mod_profiles.py: both on the
same scratch mods folder, each reading what the other wrote. The layer sits on launcher/model/mod_meta.cpp (the launcher's model of the
same file, itself checked by tools/mod_meta_check.py), so this proves the game does not invent a second format. Standard library and a
C++ compiler only; everything happens in a temporary folder.

    python3 tools/modprofiles_check.py

Checks: profiles made by Python are listed by the game; a preview names the changes Python's --dry-run names; the same switch from both
sides gives the same modmanager.ini byte for byte ([allow] kept) and the game's snapshot is listed (and restored) by Python; the game's
new / save / rename / delete are seen by Python; a file from a newer version is never written. Exits non-zero on a difference.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import mod_meta_check  # noqa: E402  (its scratch mods folder)

ROOT = headless.ROOT
SOURCES = ["tests/modprofiles/modprofiles_cli.cpp", "src/game/sa_modprofiles.cpp", "launcher/model/mod_meta.cpp",
           "src/game/sa_mod_install.cpp", "src/platform/touch/touch_json.cpp"]
DEPS = ["src/game/sa_modprofiles.h", "launcher/model/mod_meta.h", "src/util/*.h", "src/game/sa_mod_install.h", "src/game/sa_modmgr_meta.h"]
failures = []
counted = [0]


def check(ok, what):
    counted[0] += 1
    if not ok:
        failures.append(what)
        print("FAIL ", what)
    return ok


class Side:
    def __init__(self, exe, base):
        self.exe, self.base = exe, base
        self.root = os.path.join(base, "mods")
        self.env = {k: v for k, v in os.environ.items() if k not in ("SA_MODS_META", "SA_MODS_DIR", "SA_SETTINGS_INI")}
        self.env["SA_MODS_DIR"] = self.root

    def py(self, *args):
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "mods.py"), "--json", *args], env=self.env, capture_output=True, text=True,
                           cwd=ROOT, timeout=120)
        if r.returncode != 0:
            return {"error": r.stderr}
        return json.loads(r.stdout[:r.stdout.rfind("}") + 1]) if "{" in r.stdout else {}

    def game(self, *args):
        r = subprocess.run([self.exe, self.root, *args], env=self.env, capture_output=True, text=True, timeout=60)
        out = {"code": r.returncode, "lines": r.stdout.splitlines()}
        for line in out["lines"][:1]:  # the first line is `key=value ...`
            for part in line.split(" "):
                if "=" in part:
                    k, v = part.split("=", 1)
                    out[k] = v
        out["folders"] = [l[7:] for l in out["lines"] if l.startswith("folder=")]
        out["message"] = next((l[8:] for l in out["lines"] if l.startswith("message=")), "")
        return out

    def ini(self):
        with open(os.path.join(self.root, "modmanager.ini"), encoding="utf-8") as f:
            return f.read()

    def switches(self):
        return [(m["folder"], m["enabled"], m["priority"]) for m in self.py("meta", "list").get("mods", [])]


def main():
    if "-h" in sys.argv or "--help" in sys.argv:
        print(__doc__)
        return 0
    exe = headless.build_test("modprofiles_check", SOURCES, deps=DEPS, flags=("-std=c++20", "-O1", "-Wall", "-Wno-deprecated-declarations"),
                              includes=["launcher"], label="modprofiles-check")
    work = tempfile.mkdtemp(prefix="sa_modprofiles_")
    try:
        p = Side(exe, os.path.join(work, "one"))
        os.makedirs(p.root)
        mod_meta_check.make_mods(p.root)
        start = p.switches()
        p.py("profile", "new", "Current")
        p.py("profile", "new", "Vanilla", "--empty")
        o = p.game("overview")
        check(o["code"] == 0 and o.get("usable") == "1" and o.get("writable") == "1", "the game reads Python's file")
        check("profile=Current active=0 mods=%d missing=0" % sum(on for _, on, _ in start) in o["lines"], "overview: Current, its mods counted")
        check("profile=Vanilla active=0 mods=0 missing=0" in o["lines"], "overview: Vanilla is empty")

        q = Side(exe, os.path.join(work, "two"))
        shutil.copytree(p.base, q.base)
        pv = p.game("preview", "Vanilla")
        qv = q.py("profile", "switch", "Vanilla", "--dry-run")
        check(sorted(pv["folders"]) == sorted(c["folder"] for c in qv["changes"]), "preview: the same folders as Python's --dry-run")
        check(not os.path.isdir(os.path.join(p.base, "mods_snapshots")), "preview writes no snapshot")
        sw = p.game("switch", "Vanilla")
        q.py("profile", "switch", "Vanilla")
        check(sw["code"] == 0 and p.ini() == q.ini(), "switch Vanilla: modmanager.ini byte for byte the same")
        check("Alpha=cleo_globals" in p.ini(), "switch: [allow] kept")
        check(all(not on for _, on, _ in p.switches()), "switch Vanilla: every mod off")
        snaps = p.py("snapshot", "list")["snapshots"]
        check(len(snaps) == 1 and snaps[0]["id"] == sw["snapshot"], "Python lists the game's snapshot")
        check(p.py("profile", "list").get("active") == "Vanilla", "Python reads the game's active profile")
        back = p.game("switch", "Current")
        check(back["code"] == 0 and p.switches() == start, "switch back from the game: the switches as at the start")

        # new / save / rename / delete, seen by Python
        n = p.game("new", "Mine")
        names = [x["name"] for x in p.py("profile", "list")["profiles"]]
        check(n["code"] == 0 and "Mine" in names and p.py("profile", "list").get("active") == "Mine", "new: Python lists it and it is active")
        check(p.game("new", "Mine")["code"] == 1, "new: a second 'Mine' is refused")
        p.py("disable", "Alpha")
        sv = p.game("save", "Mine")
        check(sv["code"] == 0, "save runs")
        shown = p.py("profile", "show", "Mine")
        check(sv["code"] == 0 and all(m["folder"] != "Alpha" or not m.get("enabled", True) for m in shown.get("mods", [])), "save: Python's show has the mods that were on")
        check(p.game("rename", "Mine", "Mine 2")["code"] == 0 and "Mine 2" in [x["name"] for x in p.py("profile", "list")["profiles"]], "rename: Python sees it")
        check(p.game("delete", "Mine 2")["code"] == 0 and "Mine 2" not in [x["name"] for x in p.py("profile", "list")["profiles"]], "delete: gone for Python")
        check(p.game("switch", "Nope")["code"] == 1, "an unknown profile is refused")

        # snapshots across: the game restores one Python made, Python one the game made
        before = p.switches()
        p.py("snapshot", "take", "--reason", "by python")
        sid = p.py("snapshot", "list")["snapshots"][-1]["id"]
        p.py("profile", "switch", "Vanilla")
        dry = p.game("restore", sid, "--dry-run")
        check(dry["code"] == 0 and not dry.get("snapshot"), "restore --dry-run takes no snapshot")
        check(p.game("restore", sid)["code"] == 0 and p.switches() == before, "the game restores Python's snapshot")
        ov = p.game("overview")
        check(any(l.startswith("snapshot=") for l in ov["lines"]), "overview lists snapshots")

        # a file from a newer version is not written
        meta = os.path.join(p.base, "mods_meta.json")
        with open(meta, encoding="utf-8") as f:
            d = json.load(f)
        d["version"] = 99
        with open(meta, "w", encoding="utf-8") as f:
            json.dump(d, f)
        raw = open(meta, "rb").read()
        check(p.game("overview").get("writable") == "0", "a newer file: not writable")
        check(p.game("switch", "Vanilla")["code"] == 1 and open(meta, "rb").read() == raw, "a newer file is never written")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("modprofiles_check: %d checks, %d failed" % (counted[0], len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
