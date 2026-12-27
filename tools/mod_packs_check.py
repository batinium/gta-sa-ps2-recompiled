#!/usr/bin/env python3
"""Checks the mod pack recipes (launcher/data/mod_packs/*.json, docs/MOD_PACKS.md) and the two readers of them: tools/mod_packs.py and
the launcher's C++ (`GTASALauncher --modpacks-test`) must give the same answers on the same made-up zips and folders.

  * every shipped recipe passes the rules; the generated launcher/model/mod_packs_data.h and the published list are current; the pack's statuses agree with
    docs/MOD_INDEX.md (the pack is named there with its version, and a recipe never says "works" for what the index calls broken)
  * rules that must refuse: a link that is not https, a link with a user name, javascript:, a key that could hold code or a command,
    a status that is not one of the four, "Works" with a part that does not work, a not-yet part that is not left off, a path in a part
    name, an unknown key, a guess for a size (a string), no way to recognise it
  * recognition by names inside (a hash is never used): the big pack, the same with a wrapper folder, a renamed file, a folder
    instead of a zip, another game folder zip, a plain mod, a cut-off zip; RoSA alone in every shape it comes in (one flat folder,
    three parts, loose files, a folder in a folder, a .7z), and never one for the other; Python and C++ agree on every one
  * the Downloads help finds a file by NAME only, in a fake folder (SA_MODS_DOWNLOADS), never opens ~/Downloads

    python3 tools/mod_packs_check.py [path/to/GTASALauncher]
    python3 tools/mod_packs_check.py --game bully [path/to/BullyLauncher] [--file ARCHIVE ...]
        another game's catalogue: its rules, its header, its index page, and the launcher reads every entry; each --file (a real
        mod's archive) is recognised by the same entry in Python and C++. The made-up vectors above are San Andreas' recipes'
"""
import copy
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mod_packs  # noqa: E402
import launcher_hits  # noqa: E402

ROOT = os.path.dirname(HERE)
failures = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures.append(what)


def zipped(path, names):
    with zipfile.ZipFile(path, "w") as z:
        for n in names:
            z.writestr(n, b"x")


def archive_writer():
    """The command that writes a .7z here (archive and what goes in follow), or None. tar only where it is libarchive's."""
    for exe in ("7zz", "7z", "7za"):
        if shutil.which(exe):
            return [exe, "a", "-bd"]
    tar = shutil.which("bsdtar") or (shutil.which("tar") if sys.platform in ("darwin", "win32") else None)
    return [tar, "-a", "-cf"] if tar else None


def rosa_folder(tmp):
    """A made-up RoSA, unpacked, in a folder of its own: returns the folder it lies in."""
    top = os.path.join(tmp, "seven")
    for n in ("RoSA Project Evolved/Files/rosa_a.img", "RoSA Project Evolved/Files/txdp.ide"):
        p = os.path.join(top, "unpacked rosa", *n.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        open(p, "wb").write(b"x")
    return top


def check_published(game):
    """The list "Refresh catalogue" fetches: made of the entries as they are, for this game, with the serial built into the launcher; and
    a launcher that reads it out of the public repository asks for the right file."""
    cat = mod_packs.games.load(game)["catalogue"]
    if not mod_packs.SITE:
        return
    site, now = os.path.relpath(mod_packs.SITE, ROOT).replace(os.sep, "/"), mod_packs.published()
    text = open(mod_packs.SITE, encoding="utf-8").read()
    check(mod_packs.site_text() == text, "%s is current, and publishing it again changes nothing" % site)
    check(now.get("game", "sa") == game, "%s says whose it is" % site)
    check("kBundledSerial = %d;" % now["serial"] in open(mod_packs.HEADER, encoding="utf-8").read(), "the launcher has its serial")
    home = mod_packs.SITE
    with tempfile.TemporaryDirectory(prefix="sa-packs-site-") as tmp:
        mod_packs.SITE = os.path.join(tmp, "catalogue.json")
        with open(mod_packs.SITE, "w", encoding="utf-8") as f:
            f.write(text.replace('"recipes": [', '"recipes": [{"id": "gone"}' + ("," if now["recipes"] else "")))
        changed = json.loads(mod_packs.site_text())
        check(changed["serial"] > now["serial"] and changed["game"] == game and changed["recipes"] == now["recipes"], "other entries: a higher serial")
        mod_packs.SITE = home
    descriptor = {"bully": "games/bully/launcher.h", "stories": "games/stories/launcher/game.h"}.get(game)
    if descriptor:
        url = "https://raw.githubusercontent.com/%s/main/%s" % (mod_packs.games.load(game)["repository"], site)
        check('"%s"' % url in open(os.path.join(ROOT, *descriptor.split("/")), encoding="utf-8").read(), "the launcher asks for " + url)
    check(bool(cat.get("categories")), "every entry needs a category")


def check_other_game(game):
    """A game's own catalogue (not San Andreas'): its rules, header and index, and Python and C++ agree on the real archives given."""
    files = []
    while "--file" in sys.argv:
        files.append(launcher_hits.pop_option(sys.argv, "--file"))
    recipes = mod_packs.load_all()
    if (mod_packs.games.load(game).get("catalogue") or {}).get("may_be_empty") and not recipes:
        print("note %s has no entry yet: its page says so" % game)
    else:
        check(len(recipes) >= 1, "%s has at least one entry" % game)
    for n, r in recipes:
        check(not mod_packs.validate_recipe(r, n), "%s passes the rules %s" % (n, mod_packs.validate_recipe(r, n)))
    check(mod_packs.recipes_header_text() == open(mod_packs.HEADER, encoding="utf-8").read(), "%s is current" % os.path.relpath(mod_packs.HEADER, ROOT))
    check_published(game)
    index = open(mod_packs.INDEX, encoding="utf-8").read() if mod_packs.INDEX else ""
    for n, r in recipes:
        check(r["name"] in index and (r["version"] or "") in index, "%s is named in %s (with its version)" % (r["id"], os.path.relpath(mod_packs.INDEX or "-", ROOT)))
    py = {}
    for f in files:
        names = mod_packs.names_of(f)
        size = os.path.getsize(f) if os.path.isfile(f) else None
        for _, r in recipes:
            py[(r["id"], f)] = mod_packs.match(r, names, size, f)[0] if names is not None else "no"
        check(any(v == "sure" for (i, p), v in py.items() if p == f), "Python: %s is surely one entry" % os.path.basename(f))
    name = mod_packs.games.load(game)["launcher"]
    mac = os.path.join(ROOT, name + ".app", "Contents", "MacOS", name)
    default = mac if os.path.isfile(mac) else os.path.join(ROOT, name + (".exe" if os.name == "nt" else ""))
    exe = launcher_hits.launcher_exe(sys.argv if any(not a.startswith("--") for a in sys.argv[1:]) else [sys.argv[0], default])
    if os.path.isfile(exe):
        with tempfile.TemporaryDirectory(prefix="sa-packs-check-") as tmp:
            env = dict(os.environ, SA_HOME=tmp, SDL_VIDEODRIVER="dummy")
            out = subprocess.run([exe, "--modpacks-test"] + files, capture_output=True, text=True, env=env, timeout=120).stdout
        check("recipe-problem" not in out, "the launcher reads every entry")
        check(all("recipe: %s " % r["id"] in out for _, r in recipes), "the launcher lists every entry of %s" % game)
        check(not any(l.startswith("recipe: ") and l.split()[1] not in {r["id"] for _, r in recipes} for l in out.splitlines()), "and no other game's")
        cpp = {(l.split(" ", 3)[1], l.split(" ", 3)[3]): l.split(" ", 3)[2] for l in out.splitlines() if l.startswith("match: ")}
        check(cpp == py, "C++ gives the same answer as Python on every file (%s)" % sorted(set(cpp.items()) ^ set(py.items())))
    else:
        print("NOT RUN: the C++ side, %s is not built" % exe)
    print("all passed" if not failures else "%d FAILED" % len(failures))
    return 1 if failures else 0


def main():
    if "--game" in sys.argv:
        game = launcher_hits.pop_option(sys.argv, "--game")
        mod_packs.select_game(game)
        if game != "sa":
            return check_other_game(game)
    recipes = mod_packs.load_all()
    check(len(recipes) >= 1, "there is at least one recipe")
    for n, r in recipes:
        problems = mod_packs.validate_recipe(r, n)
        check(not problems, "%s passes the rules %s" % (n, problems))
    check(mod_packs.recipes_header_text() == open(mod_packs.HEADER, encoding="utf-8").read(), "mod_packs_data.h is current")
    check_published("sa")
    check(mod_packs.site_text() == open(mod_packs.SITE, encoding="utf-8").read(), "site/catalogue.json is current (python3 tools/mod_packs.py publish)")
    index = open(mod_packs.INDEX, encoding="utf-8").read()
    for n, r in recipes:
        check(r["name"] in index and (r["version"] or "") in index, "%s is named in docs/MOD_INDEX.md (with its version, when the recipe has one)" % r["id"])
        check(mod_packs.badge(r) != "works" or all(p["status"] == "works" or mod_packs.optional_off(p, r) for p in r["parts"]), "%s: the badge is not better than its parts" % r["id"])
        fixes = [p for p in r["parts"] if p.get("match") == "Proper Fixes"]
        if r["id"] == "tde-20th-anniversary":
            check(fixes and fixes[0]["status"] == "partly" and not fixes[0].get("leave_off"), "Proper Fixes is installed switched on (saves load with it)")
            rosa = [p for p in r["parts"] if p.get("match") == "RoSA"]
            check(rosa and rosa[0].get("choice") and rosa[0]["unpacked_mb"] > 10000, "RoSA is the player's choice, with its size")
            check(mod_packs.badge(r) == "works_in_part", "this pack says Works in part, not Works")

    # rules that must refuse
    base = next(r for _, r in recipes if r["id"] == "tde-20th-anniversary")

    def refused(change, what):
        r = copy.deepcopy(base)
        change(r)
        check(bool(mod_packs.validate_recipe(r)), "refused: " + what)

    refused(lambda r: r.update(page="http://example.com/x"), "an http link")
    refused(lambda r: r.update(page="https://user:pw@example.com/x"), "a link with a user name")
    refused(lambda r: r.update(page="javascript:alert(1)"), "javascript:")
    refused(lambda r: r.update(page="https://example.com/a b"), "a link with a space")
    refused(lambda r: r.update(page="https://localhost/x"), "a host without a dot")
    refused(lambda r: r.update(command="rm -rf ~"), "an unknown key (a command)")
    refused(lambda r: r.pop("category"), "an entry of San Andreas without a category")
    refused(lambda r: r.update(category="Maps / World"), "a category by its label, not its key")
    refused(lambda r: r.update(category=["maps"]), "a category that is no text")
    refused(lambda r: r["parts"][0].update(note="run `x`"), "code in a note")
    refused(lambda r: r["parts"][2].update(status="supported"), "a status that is not one of the four")
    refused(lambda r: r["parts"][0].update(status="not_yet"), "a part that does not work yet and is not left off")
    refused(lambda r: r["parts"][0].update(match="../Proper Fixes"), "a path in a part name")
    refused(lambda r: r.update(download_mb="about 9000"), "a size that is a guess in words")
    refused(lambda r: r.update(download_mb=0), "a size of zero")
    refused(lambda r: r["recognise"].update(folder_names=[], file_names=[]), "no name to recognise it by")
    refused(lambda r: r["recognise"].update(folder_names=["Has/Slash"]), "a folder name with a path in it")
    refused(lambda r: r.update(page=None, page_note=None), "no link and no note")
    refused(lambda r: r["parts"][2].update(choice=True), "a part to choose that does not say what it takes")
    refused(lambda r: r["parts"][-1].update(choice=True, unpacked_mb=10), "a choice about everything else")
    refused(lambda r: r["parts"][1].update(memory_mb="16 GB"), "a part's memory in words")

    refused(lambda r: r["parts"][0].update(only_with="Urbanize", status="works", leave_off=False), "only_with on a part that is not left off")
    refused(lambda r: r["parts"][0].update(only_with="Urbanize", status="works", leave_off=True, main=True), "only_with on a main part")
    refused(lambda r: r["parts"][0].update(only_with="Urbanize", status="partly", leave_off=True, main=False), "only_with on a part that works in part")
    refused(lambda r: r["parts"][0].update(only_with="", status="works", leave_off=True, main=False), "only_with without a name")
    refused(lambda r: r["parts"][-1].update(only_with="Urbanize", leave_off=True, main=False, status="works"), "only_with about everything else")

    def all_works(r):
        for p in r["parts"]:
            p.update(status="works", leave_off=False)
        r["never_installed"] = []
    r = copy.deepcopy(base)
    all_works(r)
    check(mod_packs.badge(r) == "works" and not mod_packs.validate_recipe(r), "a pack whose parts all work may say Works")
    r["parts"][1]["status"] = "not_yet"
    r["parts"][1]["leave_off"] = True
    check(mod_packs.badge(r) == "works_in_part", "...and not once a part does not")
    addon = lambda **kw: lambda r: (all_works(r), r["parts"][1].update(dict(main=False, leave_off=True, status="untested"), **kw))
    r = copy.deepcopy(base)
    addon()(r)
    check(mod_packs.badge(r) == "works" and not mod_packs.validate_recipe(r), "an untested add-on that is off at first does not hold back Works")
    refused(addon(status="works"), "a working part that is left off for no reason")
    r = copy.deepcopy(base)
    addon(status="works", only_with="Urbanize")(r)
    check(mod_packs.badge(r) == "works" and not mod_packs.validate_recipe(r), "a working part that is only for use with another mod may be left off")
    refused(addon(leave_off=False), "Works with an untested add-on that is switched on")
    refused(addon(status="not_yet"), "Works with an add-on that is known not to work")
    refused(addon(status="partly"), "Works with an add-on that works in part")
    r = copy.deepcopy(base)
    all_works(r)
    r["parts"][1].update(status="not_yet", leave_off=True)
    r["parts"] = [dict(p, status="not_yet", leave_off=bool(p["match"])) for p in r["parts"]]
    check(mod_packs.badge(r) == "not_yet", "a pack with no working part says Not yet")

    # recognition: Python and C++ on the same files
    exe = launcher_hits.launcher_exe()
    with tempfile.TemporaryDirectory(prefix="sa-packs-check-") as tmp:
        game = ["gta_sa.exe", "audio/a.dat", "models/gta3.img", "data/gta.dat"]
        tde = game + ["modloader/Proper Fixes/a.dff", "modloader/Proper Vehicles Retex/b.dff", "modloader/RoSA Project Evolved/c.txd", "CLEO/a.cs"]
        vectors = {
            "TDE.zip": tde,
            "TDE wrapped.zip": ["GTA SA/" + n for n in tde],
            "renamed.zip": tde,
            "other game folder.zip": game + ["modloader/Cars/a.dff", "modloader/Bikes/b.dff", "CLEO/a.cs"],
            "plain mod.zip": ["Cool Car/car.dff", "Cool Car/car.txd"],
            "True Definitive Edition 2.0.2.zip": game + ["modloader/Cars/a.dff", "CLEO/a.cs"],
            "name only.zip": ["Cool Car/car.dff"],
            "a.zip": ["RoSA Project Evolved/rosa_evolved_a.img", "RoSA Project Evolved/txdp.ide", "RoSA Project Evolved/readme.txt"],
            "b.zip": ["RoSA Project Evolved v9/%s/Files/models/%s" % f for f in
                      (("Exterior", "rosa_evolved_a.img"), ("Interior", "proper_interior_retex.img"), ("Cutscene", "proper_cutscene_retex.img"))],
            "c.zip": ["Exterior/Files/a.img", "Interior/Files/b.img", "Cutscene/Files/c.img"],
            "d.zip": ["RoSA Project Evolved 2021/Files/%s" % f for f in ("road1.txd", "road1.dff", "wall.txd")],
            "e.zip": ["Mods/1 - RoSA Project Evolved/Files/%s" % f for f in ("gta3.img", "rosa_a.img", "rosa_b.img", "txdp.ide", "x.asi")],
            "rosa-project-evolved-2021-uluchshennye_1735400294_160803.zip": ["Textures/road1.txd", "Textures/wall.txd"],
            "prosa.zip": ["Prosa Car/car.dff", "Prosa Car/car.txd"],
            "two mods.zip": ["RoSA Project Evolved/rosa_evolved_a.img", "Cool Car/car.dff"],
        }
        paths = []
        for n, names in vectors.items():
            p = os.path.join(tmp, n)
            zipped(p, names)
            paths.append(p)
        folder = os.path.join(tmp, "unpacked")
        for n in tde:
            fp = os.path.join(folder, *n.split("/"))
            os.makedirs(os.path.dirname(fp), exist_ok=True)
            open(fp, "wb").write(b"x")
        paths.append(folder)
        cut = os.path.join(tmp, "cut.zip")
        open(cut, "wb").write(open(os.path.join(tmp, "TDE.zip"), "rb").read()[:60])
        paths.append(cut)
        packer = archive_writer()
        if packer:
            sevenzip = os.path.join(tmp, "f.7z")
            subprocess.run(packer + [sevenzip, "unpacked rosa"], cwd=rosa_folder(tmp), check=True, capture_output=True)
            paths.append(sevenzip)
        else:
            print("skip the .7z: no 7-Zip and no tar that writes one")
        py = {}
        for p in paths:
            names = mod_packs.names_of(p)
            size = os.path.getsize(p) if os.path.isfile(p) else None
            for _, r in recipes:
                py[(r["id"], p)] = mod_packs.match(r, names, size, p)[0] if names is not None else "no"
        want = {"TDE.zip": "sure", "TDE wrapped.zip": "sure", "renamed.zip": "sure", "other game folder.zip": "no", "plain mod.zip": "no",
                "True Definitive Edition 2.0.2.zip": "likely", "name only.zip": "no", "unpacked": "sure", "cut.zip": "no"}
        rosa = {"a.zip": "sure", "b.zip": "sure", "c.zip": "sure", "d.zip": "sure", "e.zip": "sure", "f.7z": "sure",
                "rosa-project-evolved-2021-uluchshennye_1735400294_160803.zip": "likely"}
        rid = base["id"]
        for p in paths:
            n = os.path.basename(p)
            check(py[(rid, p)] == want.get(n, "no"), "Python: %s is %s" % (n, want.get(n, "no")))
            check(py[("rosa-project-evolved", p)] == rosa.get(n, "no"), "Python: %s is %s for RoSA" % (n, rosa.get(n, "no")))
        if os.path.isfile(exe):
            home = os.path.join(tmp, "home")
            os.makedirs(home)
            env = dict(os.environ, SA_HOME=home, SDL_VIDEODRIVER="dummy")
            out = subprocess.run([exe, "--modpacks-test"] + paths, capture_output=True, text=True, env=env, timeout=120).stdout
            cpp = {}
            for line in out.splitlines():
                if line.startswith("match: "):
                    _, rest = line.split(": ", 1)
                    i, m, p = rest.split(" ", 2)
                    cpp[(i, p)] = m
                if line.startswith("recipe-problem"):
                    check(False, "the launcher refused a shipped recipe: " + line)
            check(all(cpp.get(k) == v for k, v in py.items()) and len(cpp) == len(py), "C++ gives the same answer as Python on every file")
            for k in py:
                if cpp.get(k) != py[k]:
                    print("   differs: %s python=%s c++=%s" % (k, py[k], cpp.get(k)))
            want_with = {"%s|%s|%s|%s" % (r["id"], p["match"], p["status"], p["only_with"]) for _, r in recipes for p in r["parts"] if p.get("only_with")}
            check({l[len("only-with: "):] for l in out.splitlines() if l.startswith("only-with: ")} == want_with, "C++ reads the same only_with parts as Python (%d)" % len(want_with))
            check("recipe: %s works_in_part" % rid in out, "C++ badge for the pack is works_in_part")
            check([l for l in out.splitlines() if l.startswith("category: ")] == ["category: %s %s" % (r["id"], r["category"]) for _, r in recipes], "C++ knows every entry's category")
            # the Downloads help: names only, in a fake folder
            dl = os.path.join(tmp, "dl")
            os.makedirs(dl)
            for n in ("True Definitive Edition v2.0.2.zip", "holiday.zip", "tde notes.txt", "cool car.zip", "TDE 20th Anniversary.7z"):
                open(os.path.join(dl, n), "wb").write(b"not even an archive")
            out = subprocess.run([exe, "--modpacks-test", "--downloads", dl], capture_output=True, text=True, env=env, timeout=120).stdout
            got = sorted(l.split(" ", 2)[2] for l in out.splitlines() if l.startswith("downloads: "))
            check(got == ["TDE 20th Anniversary.7z", "True Definitive Edition v2.0.2.zip"], "Downloads: only archives with the pack's name in theirs (%s)" % got)
            pyl = sorted(os.path.basename(x) for x in mod_packs.find_in_downloads(dl, base))
            check(pyl == got, "Downloads: Python and C++ agree")
        else:
            print("skip C++ side: %s is not built" % exe)
    print("all passed" if not failures else "%d FAILED" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
