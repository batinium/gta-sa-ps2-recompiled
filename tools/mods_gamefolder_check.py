#!/usr/bin/env python3
"""Desktop check (no game, no disc) of installing a whole PC game folder: a zip or folder such as the 20th Anniversary pack
holds the game's own audio / models / data and programs next to modloader/ and CLEO/. Only the two mod places may be taken:
each folder of modloader/ one mod (the pack's modloader.ini priority kept), CLEO/ one more, nothing of the game's own files,
no .asi / .dll / .exe, and the install says what it left out. Synthetic files only.

    python3 tools/mods_gamefolder_check.py

Exits non-zero on a failure.
"""
import shutil
import atexit
import os
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mods  # noqa: E402

GAME = {
    "gta_sa.exe": b"MZ",
    "readme.txt": b"the game's readme",
    "audio/SFX/GENRL": b"x" * 40,
    "audio/CONFIG/a.dat": b"y",
    "models/gta3.img": b"z" * 50,
    "data/gta.dat": b"IDE DATA/MAPS/x.ide\n",
    "movies/logo.mpg": b"m",
    "scripts/x.scm": b"s",
    "modloader/modloader.ini": b"[Folder.Config]\nProfile = Default\n[Profiles.Default.Priority]\nCars = 62\nBig Pack = 30\nnothere = 70\n",
    "modloader/Cars/car.dff": b"d",
    "modloader/Cars/car.txd": b"t",
    "modloader/Cars/plug.asi": b"MZ",
    "modloader/Big Pack/big.img": b"B" * 3000,
    "modloader/Big Pack/small.txd": b"t",
    "modloader/.data/plugins/std.dll": b"MZ",
    "modloader/.data/text/menu.fxt": b"T",
    "modloader/Weapons/ak.dff": b"d",
    "modloader/Fixes/core.img": b"I",  # a pack folder with its own archive next to sub folders is ONE mod
    "modloader/Fixes/Extra A/a.dff": b"d",
    "modloader/Fixes/Extra B/b.dff": b"d",
    "CLEO/Scripts/a.cs": b"c",
    "CLEO/Plug.cleo": b"MZ",
}
# script sets in CLEO/: only "Town Life" is a mod of its own (docs/MODS.md "A whole PC game folder")
CLEO_SETS = {
    "gta_sa.exe": b"MZ", "audio/a.dat": b"a", "models/m.dat": b"b",
    "modloader/Town Life/map.dff": b"d", "modloader/Town Life/map.txd": b"t",
    "CLEO/menu.cs": b"menu CLEO\\menu.ini Helped\\x.cs", "CLEO/menu.ini": b"k=1", "CLEO/cleo_text/menu.fxt": b"A B",
    "CLEO/cleo_saves/cs0.sav": b"s", "CLEO/Scripts/loose.cs": b"c",
    "CLEO/Town Life/LS/one.cs": b"CLEO/Town Life/life.ini", "CLEO/Town Life/life.ini": b"x=1", "CLEO/Town Life/root.cs3": b"c",
    "CLEO/Helped/x.cs": b"c",                                   # a script outside names it
    "CLEO/Twin/t.cs": b"c", "CLEO/twin.cs": b"c",               # a script outside has its name
    "CLEO/Reader/r.cs": b"reads cleo\\MENU.ini",                # reads a file that lies loose in CLEO/
    "CLEO/Data/table.dat": b"1", "CLEO/Sounds/a.mp3": b"2",     # no script of its own
}
failures = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures.append(what)


def write_tree(base, files):
    for rel, data in files.items():
        p = os.path.join(base, *rel.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)


def files_below(root):
    return sorted(os.path.relpath(os.path.join(d, f), root).replace(os.sep, "/") for d, _, fs in os.walk(root) for f in fs
                  if not d.startswith(os.path.join(root, ".staging")))


def installed(files, wrapper, as_zip):
    """Installs the synthetic game folder as a zip or a folder into a fresh mods folder; returns (root, mods made, notes)."""
    work = tempfile.mkdtemp(prefix="gamefolder_")
    atexit.register(shutil.rmtree, work, True)
    root = os.path.join(work, "mods")
    os.environ["SA_MODS_DIR"] = root
    src = os.path.join(work, "src")
    if as_zip:
        path = os.path.join(work, "pack.zip")
        with zipfile.ZipFile(path, "w") as z:
            for rel, data in files.items():
                z.writestr((wrapper + "/" if wrapper else "") + rel, data)
    else:
        write_tree(os.path.join(src, *wrapper.split("/")) if wrapper else src, files)
        path = os.path.join(src, wrapper.split("/")[0]) if wrapper else src
    mods.NOTES[:] = []
    made, _packs, _q, _w = mods.install(path)
    return root, made, list(mods.NOTES)


def run_case(name, wrapper, as_zip, expect=("Big Pack", "CLEO scripts", "Cars", "Fixes", "Weapons")):
    root, made, notes = installed(GAME, wrapper, as_zip)
    files = files_below(root)
    names = sorted(made)
    check(names == sorted(expect), "%s: mods made = %s (got %s)" % (name, ", ".join(sorted(expect)), names))
    check(not [f for f in files if f.lower().split("/")[-1] in ("gta_sa.exe", "genrl", "gta.dat", "gta3.img", "logo.mpg", "x.scm")],
          "%s: none of the PC game's own files copied" % name)
    check(not [f for f in files if f.endswith((".asi", ".dll", ".exe", ".cleo"))], "%s: no .asi / .dll / .exe / .cleo copied" % name)
    check(not [f for f in files if "menu.fxt" in f or "/.data/" in f], "%s: Mod Loader's own .data folder left out" % name)
    check("Cars/car.dff" in files and "CLEO scripts/Scripts/a.cs" in files, "%s: the mods' files are there" % name)
    check("Fixes/core.img" in files and "Fixes/Extra A/a.dff" in files, "%s: a folder with its own .img and sub folders stays one mod" % name)
    ini = open(os.path.join(root, "Cars", "mod.ini")).read()
    check("priority=62" in ini, "%s: modloader.ini priority written to the mod (Cars = 62)" % name)
    check("priority" not in open(os.path.join(root, "Weapons", "mod.ini")).read(), "%s: a folder modloader.ini does not name keeps the default" % name)
    text = " | ".join(notes)
    check("audio" in text and "models" in text and "data" in text, "%s: says the PC game's folders were left out (%s)" % (name, text[:120]))
    check("PC plug-ins" in text, "%s: says PC plug-ins were left out" % name)
    return text


def main():
    for wrapper in ("Fake Game 20th Anniversary", ""):
        run_case("zip %s" % (wrapper or "(no wrapper)"), wrapper, True)
    run_case("folder", "Outer/Fake Game 20th Anniversary", False)
    root, made, _ = installed(GAME, "Fake Game 20th Anniversary", False)
    check("priority=30" in open(os.path.join(root, "Big Pack", "mod.ini")).read(), "folder: the big part keeps its pack priority 30")
    # a pack that is not a game folder is laid out as before
    plain = {"modloader/modloader.ini": b"[Profiles.Default.Priority]\nA = 80\n", "modloader/A/a.dff": b"d", "modloader/B/b.dff": b"d"}
    root, made, notes = installed(plain, "", True)
    check(sorted(made) == ["A", "B"] and "priority=80" in open(os.path.join(root, "A", "mod.ini")).read(),
          "a plain modloader/ zip: one mod per folder, priority from modloader.ini (%s)" % sorted(made))
    check(not any(n.startswith("Left out") for n in notes), "a plain modloader/ zip leaves nothing out")
    loose = {"models/a.dff": b"d", "data/b.dat": b"x", "readme.txt": b"r"}
    root, made, notes = installed(loose, "Some Mod", True)
    check(len(made) == 1 and "models/a.dff" in files_below(os.path.join(root, made[0])) and not notes,
          "a normal mod zip with models/ and data/ is one mod, nothing left out (%s)" % made)
    for as_zip in (True, False):
        how = "zip" if as_zip else "folder"
        root, made, _ = installed(CLEO_SETS, "Fake Game", as_zip)
        files = files_below(root)
        check(sorted(made) == ["CLEO scripts", "Town Life", "Town Life - CLEO scripts"], "%s: a script set in CLEO/ is a mod of its own (%s)" % (how, sorted(made)))
        check({"Town Life - CLEO scripts/Town Life/LS/one.cs", "Town Life - CLEO scripts/Town Life/life.ini", "Town Life - CLEO scripts/Town Life/root.cs3"} <= set(files),
              "%s: the set keeps its folder inside the mod (its scripts name CLEO/<set>/...)" % how)
        check({"CLEO scripts/" + f for f in ("menu.cs", "menu.ini", "cleo_text/menu.fxt", "Scripts/loose.cs", "Helped/x.cs", "Twin/t.cs", "twin.cs", "Reader/r.cs",
                                              "Data/table.dat", "Sounds/a.mp3")} <= set(files), "%s: folders that belong to the other scripts stay with them" % how)
    mods.PACK.update({"id": "town-pack", "name": "Town Pack", "leave_off": ["Town Life"]})
    try:
        root, made, _ = installed(CLEO_SETS, "Fake Game", True)
        off = sorted(k for k, v in mods.read_state(root)["enabled"] if v == "0")
        check(off == ["Town Life", "Town Life - CLEO scripts"], "a recipe that leaves the set off switches its scripts off too (%s)" % off)
    finally:
        mods.PACK.clear()
    alone = {k: v for k, v in CLEO_SETS.items() if not k.startswith("CLEO/") or k.startswith("CLEO/Town Life/")}
    root, made, _ = installed(alone, "Fake Game", True)
    check(sorted(made) == ["CLEO scripts", "Town Life"], "a CLEO/ that holds one set only is not split (%s)" % sorted(made))
    print("%d failure(s)" % len(failures) if failures else "all passed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
