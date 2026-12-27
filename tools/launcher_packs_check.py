#!/usr/bin/env python3
"""The launcher's Mods > Mod packs page, pressed for real in a hidden run (--screenshot, never a window): a made-up copy of a known pack with
a RoSA folder whose .img is over 1 GB (tools/mods_bigzip_check.py), both installers (tools/mods.py and --native-mods).

  * every pack is a closed row; a press, Enter on the focused row or a file dropped on the window opens one; a press closes it again
  * choosing the zip: the page knows the pack, says what it writes and what is free, and has a switch for the RoSA part
  * Install: every part is there, the big .img whole; the game's own files are not
  * a computer with 8 GB of memory, or a disk without room: the switch starts off and the part is left out
  * the switch pressed on without room: Install cannot be pressed
  * Cancel stays in one place while the install runs, and in the middle of the big file leaves nothing but the mods that were there
  * the HD texture pack by itself: every shape it comes in is installed under its name, what the game cannot use is named; a .7z too;
    installed after the big pack it takes the place of the one that came with it

    python3 tools/launcher_packs_check.py [path/to/GTASALauncher] [--keep DIR]     DIR keeps the pictures
About 1.2 GB of disk is used for a moment, in a scratch folder. The player's own mods and settings are not read.
"""
import glob
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402  Checks: the ok / FAIL lines
import launcher_hits as lh  # noqa: E402
import mod_packs_check  # noqa: E402  archive_writer
import mods  # noqa: E402  mod_ini
import mods_bigzip_check as big  # noqa: E402

SIZE = "1000x2600"  # tall enough for the whole page: nothing scrolls, so a button stays where the first run found it
CHOOSE, INSTALL = "Choose a file...", "Install"
TDE, ROSA = "tde-20th-anniversary", "rosa-project-evolved"
PARTS = ["CLEO scripts", "Proper Vehicles Retex", "RoSA Project Evolved v9", "Small Car"]


class Page:
    """One launcher run on the page: presses by label, the pictures and the widgets of its last one."""

    def __init__(self, exe, work, native, pack, keep):
        self.exe, self.work, self.native, self.pack, self.keep = exe, work, native, pack, keep
        self.mods = os.path.join(work, "mods")

    def fresh(self):
        shutil.rmtree(os.path.join(self.work, "mods-removed"), ignore_errors=True)
        return big.fresh_mods(self.work)[1]

    def run(self, name, taps, wait=3.0, every=0, script="", **env):
        """`taps`: [(hit, second)]; `script`: --touch-script steps before them. Returns the widgets of the last picture."""
        out, hits = os.path.join(self.work, name + ".png"), os.path.join(self.work, name + ".hits")
        e = lh.scratch_env(os.path.join(self.work, "env"), SA_MODS_DIR=self.mods, SA_LAUNCHER_PICK_FILE=self.pack, SDL_VIDEODRIVER="dummy")
        e.update(env)
        cmd = [self.exe, "--screenshot", out, "--screen", "mods:packs", "--size", SIZE, "--wait", str(wait), "--hits", hits]
        if every:
            cmd += ["--every", str(every)]
        if self.native:
            cmd.append("--native-mods")
        if taps or script:
            cmd += ["--touch-script", lh.join(*(([script] if script else []) + [lh.tap(*lh.center(h), t, hover=True) for h, t in taps]))]
        r = subprocess.run(cmd, env=e, capture_output=True, text=True, errors="replace", timeout=900, cwd=self.work)
        if self.keep:
            for p in glob.glob(os.path.join(self.work, name + "*.png")):
                shutil.copy2(p, os.path.join(self.keep, ("native_" if self.native else "python_") + os.path.basename(p)))
        return lh.read_hits(hits) if r.returncode == 0 and os.path.isfile(hits) else []

    def installed(self):
        return sorted(n for n in os.listdir(self.mods) if os.path.isdir(os.path.join(self.mods, n)) and n != "Old Car" and not n.startswith("."))


def check_backend(check, page, name):
    def say(ok, what, detail=""):
        check(ok, "%s: %s%s" % (name, what, "" if ok else " -- %s" % (detail,)))

    before = page.fresh()
    rows = page.run("0_rows", [])
    row = lh.find_hit(rows, "#row" + TDE)
    say(row is not None and lh.find_hit(rows, "#row" + ROSA) is not None, "every pack is a row", [h.label for h in rows])
    say(lh.find_hit(rows, CHOOSE) is None, "...and closed at first")
    if not row:
        return
    start = page.run("1_page", [(row, 0.5)])
    choose = lh.find_hit(start, CHOOSE)
    say(choose is not None, "a press opens it: the card has '%s'" % CHOOSE, [h.label for h in start])
    if not choose:
        return
    say(lh.find_hit(page.run("1_closed", [(row, 0.5), (row, 1.5)]), CHOOSE) is None, "...and another press closes it")
    # Enter on the focused row, with Tab from the first widget of the page
    order = [h.label for h in rows if h.on and h.label not in ("#close", "#max", "#min")]  # Windows' own title bar buttons: no Tab stop
    keys = ";".join("t:\t@%.2f" % (0.5 + 0.05 * i) for i in range(order.index("#row" + ROSA) + 1)) if "#row" + ROSA in order else ""
    enter = page.run("1_keys", [], wait=4, script=keys + ";t:\n@3")
    say(lh.find_hit(enter, CHOOSE) is not None, "Tab and Enter open a row", [h.label for h in enter])
    dropped = page.run("1_drop", [], script="f:%s@0.5" % page.pack)
    say(lh.find_hit(dropped, INSTALL) is not None and any(h.label.startswith("#include RoSA") for h in dropped),
        "a pack dropped on the window opens its own card", [h.label for h in dropped])
    say(lh.find_hit(start, INSTALL) is None, "Install is off before a file is chosen")
    chosen = page.run("2_chosen", [(row, 0.5), (choose, 1.0)])
    switch = next((h for h in chosen if h.label.startswith("#include RoSA")), None)
    install = lh.find_hit(chosen, INSTALL)
    say(switch is not None and install is not None, "the chosen pack shows the RoSA switch and Install", [h.label for h in chosen])
    if not switch or not install:
        return
    page.run("3_progress", [(row, 0.5), (choose, 1.0), (install, 2.0)], wait=4, every=0.1)
    say(page.installed() == PARTS, "Install puts every part in", page.installed())
    img = os.path.join(page.mods, "RoSA Project Evolved v9", "models", "huge.img")
    say(os.path.isfile(img) and big.same_img(img, big.BIG), "...and the .img of %d MB is whole" % (big.BIG >> 20))
    # Cancel: where the running install's pictures had it
    running = [lh.read_hits(f) for f in sorted(glob.glob(os.path.join(page.work, "3_progress-*.hits")))]
    cancels = [h for h in (lh.find_hit(r, "Cancel", path="#cancel") for r in running) if h]  # the card's own (the top of the page has one too)
    say(bool(cancels), "a running install has Cancel (%d pictures of it)" % len(cancels))
    say(len({(h.x, h.y) for h in cancels}) <= 1, "...and it stays where it is", sorted({(h.x, h.y) for h in cancels}))
    if cancels:
        before = page.fresh()
        end = page.run("4_cancelled", [(row, 0.5), (choose, 1.0), (install, 2.0), (cancels[0], 2.6)], wait=6, SA_MODS_TEST_SLOW_MS="5")
        say(big.mods_picture(page.mods) == before, "Cancel in the middle leaves only the mods that were there", big.mods_picture(page.mods))
        say(lh.find_hit(end, INSTALL) is not None, "...and the page can install again")
    page.fresh()
    page.run("6_8gb", [(row, 0.5), (choose, 1.0), (install, 2.0)], wait=4, SA_LAUNCHER_RAM_MB="8192")
    say(page.installed() == [p for p in PARTS if not p.startswith("RoSA")], "with 8 GB of memory RoSA starts switched off and is left out", page.installed())
    page.fresh()
    full = {"SA_MODS_FREE_BYTES": str(2 << 30)}  # the page says so in a line of its own: its buttons are lower
    low = lh.find_hit(page.run("7_low", [(row, 0.5)], **full), CHOOSE) or choose
    switch = next((h for h in page.run("7_low_chosen", [(row, 0.5), (low, 1.0)], **full) if h.label.startswith("#include RoSA")), switch)
    full_page = page.run("7_no_room", [(row, 0.5), (low, 1.0), (switch, 2.0)], **full)
    say(lh.find_hit(full_page, INSTALL) is None and lh.find_hit(full_page, INSTALL, enabled=False) is not None,
        "RoSA switched on without room for it: Install cannot be pressed")
    off = page.run("8_room_without", [(row, 0.5), (low, 1.0)], **full)
    say(lh.find_hit(off, INSTALL) is not None, "...and can be without RoSA")


def rosa_shapes():
    """The shapes the HD texture pack comes in, made up: name -> files."""
    root, three = "RoSA Project Evolved", "RoSA Project Evolved v9"
    return {
        "flat folder": [root + "/rosa_evolved_a.img", root + "/txdp.ide", root + "/readme.txt"],
        "three parts": [three + "/Exterior/Files/rosa_evolved_a.img", three + "/Interior/Files/proper_interior_retex.img",
                        three + "/Cutscene/Files/proper_cutscene_retex.img"],
        "2021 loose": [root + " 2021/Files/%s" % f for f in ("road1.txd", "road1.dff", "wall.txd")],
        "folder in a folder": ["Mods/1 - %s/Files/%s" % (root, f) for f in ("gta3.img", "rosa_a.img", "txdp.ide", "ImgLimitAdjuster.asi")],
        "rosa by its name only": ["Textures/road1.txd", "Textures/wall.txd"],
    }


def made_up(folder, name, files, packer=None):
    """`files` as NAME.zip, or as NAME.7z with the command `packer` (mod_packs_check.archive_writer)."""
    if not packer:
        path = os.path.join(folder, name + ".zip")
        with zipfile.ZipFile(path, "w") as z:
            for f in files:
                z.writestr(f, b"x" * 300)
        return path
    top = os.path.join(folder, "for " + name)
    for f in files:
        p = os.path.join(top, *f.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as out:
            out.write(b"x" * 300)
    path = os.path.join(folder, name + ".7z")
    subprocess.run(packer + [path] + sorted(os.listdir(top)), cwd=top, check=True, capture_output=True)
    return path


def check_rosa(check, page, name):
    """The HD texture pack alone. Every shape goes through a drop: that also finds the card."""
    def say(ok, what, detail=""):
        check(ok, "%s: %s%s" % (name, what, "" if ok else " -- %s" % (detail,)))

    def packs():
        """mod folder -> (its pack's id, its files without mod.ini)"""
        out = {}
        for n in page.installed():
            top = os.path.join(page.mods, n)
            files = sorted(os.path.relpath(os.path.join(d, f), top).replace(os.sep, "/") for d, _, fs in os.walk(top) for f in fs)
            out[n] = (mods.mod_ini(top).get("pack_id"), [f for f in files if not f.startswith(("mod.ini", "readme"))])
        return out

    files_in = page.work + "_files"  # beside the page's folder, which every fresh start empties
    packer = mod_packs_check.archive_writer()
    shapes = [(n, f, None) for n, f in rosa_shapes().items()] + ([(".7z", rosa_shapes()["three parts"], packer)] if packer else [])
    go = None
    for n, files, pack in shapes:
        where = os.path.join(files_in, "rosa " + n.strip("."))
        os.makedirs(where, exist_ok=True)
        page.pack = made_up(where, "rosa project" if "name" in n else "x", files, pack)
        page.fresh()
        drop = "f:%s@0.5" % page.pack
        card = page.run("r_chosen", [], script=drop)
        go = lh.find_hit(card, INSTALL)
        say(go is not None and go.path.startswith(ROSA), "RoSA, %s: its card has Install" % n, [h.label for h in card])
        if not go:
            continue
        page.run("r_" + n.replace(" ", "_").strip("."), [(go, 2.0)], wait=5, script=drop)
        got = packs()
        kept = sorted(f.split("/")[-1] for _, fs in got.values() for f in fs)
        want = sorted(f.split("/")[-1] for f in files if not f.endswith((".txt", ".asi")))
        say(got and all(p == ROSA for p, _ in got.values()), "...every mod of it is in the pack's group", got)
        say([k for k in kept if not k.endswith(".asi")] == want, "...with all its files", (kept, want))
    # a folder of mods that are not this pack, dropped: the card for any other pack
    page.fresh()
    other = made_up(files_in, "some cars", ["Cool Car/car.dff", "Small Car/car.dff"])
    card = page.run("r_other", [], script="f:%s@0.5" % other)
    go = lh.find_hit(card, INSTALL)
    say(go is not None and not go.path.startswith((ROSA, TDE)), "other mods open the card for any pack", go)
    # the big pack's RoSA, then RoSA itself: one of them stays
    page.fresh()
    page.pack = made_up(files_in, "True Definitive Edition small", ["Game/gta_sa.exe", "Game/audio/a.dat", "Game/models/gta3.img", "Game/data/gta.dat",
                        "Game/modloader/Proper Vehicles Retex/a.dff", "Game/modloader/Small Car/car.dff", "Game/modloader/RoSA Project Evolved v8/a.txd"])
    for name_, pack_ in (("r_big", page.pack), ("r_after", made_up(files_in, "y", rosa_shapes()["flat folder"]))):
        drop = "f:%s@0.5" % pack_
        go = lh.find_hit(page.run(name_ + "_card", [], script=drop), INSTALL)
        if go:
            page.run(name_, [(go, 2.0)], wait=5, script=drop)
    got = packs()
    say([p for n, (p, _) in got.items() if "rosa" in n.lower()] == [ROSA] and any(p == TDE for p, _ in got.values()),
        "RoSA after the big pack: there once, the rest of the pack stays", got)


def main():
    args = sys.argv[1:]
    keep = lh.pop_option(args, "--keep")
    exe = lh.launcher_exe([sys.argv[0]] + args)
    if not os.path.isfile(exe):
        print("no launcher at", exe, "(python3 tools/build.py --launcher)")
        return 2
    if keep:
        os.makedirs(keep, exist_ok=True)
    check = gamectl.Checks()
    scratch = tempfile.mkdtemp(prefix="sa_launcher_packs_")
    try:
        pack = big.game_zip(os.path.join(scratch, "True Definitive Edition made up.zip"), big.BIG, part="RoSA Project Evolved v9", more=("Proper Vehicles Retex",))
        for native in (False, True):
            name = "native" if native else "python"
            page = Page(exe, os.path.join(scratch, name), native, pack, keep)
            check_backend(check, page, name)
            check_rosa(check, page, name)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    print("[packs-page] %s" % ("all passed" if not check.fails else "%d FAILED" % len(check.fails)))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
