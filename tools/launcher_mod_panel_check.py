#!/usr/bin/env python3
"""A mod's details in the launcher's Mods page (its keys, who wins, the order by hand, untested add-ons), used in real hidden runs with
the results read from the disk.

Every step is one launcher run (--screenshot, never a window) on a scratch mods folder of made-up mods; where to click comes from a look
at the page first (tools/launcher_hits.py), keys are the "k:" steps of --touch-script. The player's own folders are never read.

  * a key cap: click, press K, modkeys.ini has it; F5 is refused and the cap goes on waiting; Esc and a click elsewhere change nothing
    (and Esc closes nothing else); the key of a game control is taken; Reset, Reset all; the pad's buttons as a combination; on a phone
    the cap opens the buttons at once
  * which one wins: one click turns the two round in modmanager.ini and the others stay, also more than 46 mods in one write
  * a single file against another mod's whole gta3.img: it wins from the earlier place too, the reason is on the page, and a click keeps
    the player's choice ([wins] in modmanager.ini), also back again
  * a row dragged by its grip, and moved with Enter, the arrows and Enter; a filter hides the grips
  * an untested add-on's switch in its pack's card

Usage:  python3 tools/launcher_mod_panel_check.py [--keep DIR] [path/to/GTASALauncher]
--keep DIR: the pictures stay in DIR. Exit code 0 when everything holds. SA_KEEP_SCRATCH=1 keeps the scratch folder after a failure.
"""
import glob
import os
import shutil
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import launcher_hits as lh  # noqa: E402

KEEP = lh.pop_option(sys.argv, "--keep")
import launcher_mod_profiles_check as base  # noqa: E402  Page: a desktop launcher on a scratch mods folder
import mods as mods_tool  # noqa: E402  read_state: modmanager.ini

check, failures = base.check, base.failures
VK_ESC, VK_ENTER, VK_UP, VK_DOWN, VK_TAB = 27, 13, 38, 40, 9

SETTINGS = ("Settings", "#mod-settings")  # the title bar has a Settings too


def write_mod(root, mod, files):
    for rel, text in files.items():
        p = os.path.join(root, mod, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(text)


def fixture(root):
    """Made-up mods: one with four keys, one that shares a key with it, three that replace the same file, a pack with add-ons."""
    write_mod(root, "Garage Menu", {
        "mod.ini": "name=Garage menu\nauthor=Somebody\nversion=1.2\ndescription=Opens your garage anywhere.\nkeys=F9:Open the garage, J:Call the mechanic\n",
        "garage.lua": 'keys.on("F9", function() end)\nkeys.on("J", function() end)\nkeys.on("T", function() end)\nkeys.on("G", function() end)\n',
        "readme_modbay.txt": "Garage menu\nPress T to sell the car you sit in.\n"})
    write_mod(root, "Night Radio", {"mod.ini": "name=Night radio\nauthor=Someone else\n", "radio.lua": 'keys.on("L", function() end)\n'})
    for name, title in (("Sky A", "Clear sky"), ("Sky B", "Summer sky"), ("Sky C", "Storm sky")):
        write_mod(root, name, {"mod.ini": "name=%s\nauthor=Somebody\n" % title, "particle.txd": name * 40})
    for part in ("", " - LOD Trees", " - Urbanize", " - BDL Map Compatibility", " - Sidewalk Weeds Compatibility"):
        name = "Project Props 4" + part
        write_mod(root, name, {"mod.ini": "name=%s\nauthor=user-grinch\npack=Project Props\npack_id=project-props\npack_version=4.2\n" % name,
                           "props%d.dff" % len(part): name * 40})
    with open(os.path.join(root, "modmanager.ini"), "w", encoding="utf-8") as f:
        f.write("[enabled]\n" + "".join("Project Props 4 - %s=0\n" % p for p in
                                         ("LOD Trees", "Urbanize", "BDL Map Compatibility", "Sidewalk Weeds Compatibility")))


class Panel(base.Page):
    """Page with its own mods, key presses and the launcher's options."""

    def __init__(self, work, make=fixture):
        self.work, self.data, self.mods, self.runs = work, os.path.join(work, "data"), os.path.join(work, "data", "mods"), 0
        self.seen = {}
        self.args = ["--size", "1100x700"]
        os.makedirs(self.mods)
        make(self.mods)

    def run(self, name, script, wait, pick=None, args=()):
        hits = os.path.join(self.work, name + ".hits")
        png = os.path.join(self.work, name + ".png")
        cmd = [base.EXE, "--screenshot", png, "--screen", "mods", "--wait", str(wait), "--hits", hits, *(args or self.args)]
        if script:
            cmd += ["--touch-script", script]
        # SA_HOME below data: modkeys.ini is put back after a look too
        env = lh.scratch_env(os.path.join(self.data, "env"), SA_MODS_DIR=self.mods)
        r = base.subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=300, cwd=self.work)
        check(r.returncode == 0, f"{name}: the launcher runs ({r.stderr.strip()[:200]})") if r.returncode else None
        return lh.read_hits(hits) if os.path.isfile(hits) else []

    def look(self, name, script, wait):
        """A look at the same files with the same clicks is the same page: taken once."""
        files = sorted(glob.glob(os.path.join(self.data, "**", "mod*.ini"), recursive=True))
        key = (script, tuple(self.args), tuple(open(f, encoding="utf-8").read() for f in files))
        if key not in self.seen:
            self.seen[key] = super().look(name, script, wait)
        return self.seen[key]

    def steps(self, name, actions, wait=0.8):
        """One run of clicks (a label, or (label, path) with the last part of its path), "k:VK" keys and "wait"; the hits after it."""
        script, t = "", 1.2
        for i, a in enumerate(actions):
            if isinstance(a, str) and a.startswith("k:"):
                script = lh.join(script, "%s@%g" % (a, t))
                t += 0.3
                continue
            if callable(a):
                part, t = a(self.look("%s-look%d" % (name, i), script, t + 0.2), t)
                script = lh.join(script, part)
                continue
            label, path = a if isinstance(a, tuple) else (a, None)
            hits = self.look("%s-look%d" % (name, i), script, t + 0.2)
            h = lh.find_hit(hits, label, path=path)
            if h is None:
                check(False, f"{name}: {label!r} is on the page")
                return []
            script = lh.join(script, lh.tap(*lh.center(h), t, hover=True))
            t += 0.5
        return self.run(name, script, t + wait)

    def rules(self):
        """{asked key: chosen key} of modkeys.ini."""
        out = {}
        for p in glob.glob(os.path.join(self.data, "env", "**", "modkeys.ini"), recursive=True):
            with open(p, encoding="utf-8") as f:
                for line in f:
                    k, eq, v = line.strip().partition(" = ")
                    if eq and k.startswith("modkey."):
                        out[k.split("|")[3][:-2]] = v
        return out

    def order(self):
        saved = {k: int(v) for k, v in mods_tool.read_state(self.mods)["priority"]}
        names = [n for n in os.listdir(self.mods) if os.path.isdir(os.path.join(self.mods, n)) and not n.startswith(("_", "."))]
        check(len(set(saved.values())) == len(saved), "no two mods have the same priority")
        return sorted(names, key=lambda n: (saved.get(n, 50), n.lower()))


def open_mod(page, name):
    """The clicks that open a mod's Settings."""
    def click(hits, t):
        rows = [h for h in hits if h.label in ("#row", "#pack")]
        tops = [n for n in page.order() if not n.startswith("Project Props 4 -")]
        i = tops.index(name)
        check(len(rows) == min(len(tops), len(rows)) > i, "a row for every mod and pack in view (%d, %d)" % (len(rows), len(tops)))
        return lh.tap(round(rows[i].x + 200), round(rows[i].y + 12), t, hover=True), t + 0.5
    return click


def key_caps(page):
    start = [open_mod(page, "Garage Menu"), SETTINGS]
    cap = lambda n: lambda hits, t: (lh.tap(*lh.center(lh.find_all(hits, "#cap")[n]), t, hover=True), t + 0.5)  # noqa: E731
    hits = page.steps("keys", start)
    check(len(lh.find_all(hits, "#cap")) == 4, "keys: four caps, one per key")
    check(not lh.find_all(hits, "#reset") and not lh.find_all(hits, "Reset all"), "keys: nothing to reset yet")
    check(not lh.find_all(hits, "<") and not lh.find_all(hits, ">"), "keys: no stepping")
    page.steps("keys-waiting", start + [cap(2)], 0.2)
    page.steps("keys-esc", start + [cap(0), "k:%d" % VK_ESC])
    check(page.rules() == {}, "keys: Esc changes nothing")
    page.steps("keys-elsewhere", start + [cap(0), SETTINGS, SETTINGS, "k:75"])
    check(page.rules() == {}, "keys: a click elsewhere ends the waiting")
    hits = page.steps("keys-refused", start + [cap(0), "k:116"], 0.2)
    check(page.rules() == {} and bool(lh.find_all(hits, "#pad")), "keys: F5 is refused and the cap still waits")
    page.steps("keys-k", start + [cap(0), "k:116", "k:75"])
    check(list(page.rules().values()) == ["K"], "keys: K is taken after it (%s)" % page.rules())
    hits = page.steps("keys-horn", start + [cap(1), "k:72"])
    check(sorted(page.rules().values()) == ["H", "K"], "keys: the horn's key is accepted")
    check(len(lh.find_all(hits, "#reset")) == 2 and bool(lh.find_all(hits, "Reset all")), "keys: two are changed: two resets and Reset all")
    page.steps("keys-reset", start + [lambda hits, t: (lh.tap(*lh.center(lh.find_all(hits, "#reset")[0]), t, hover=True), t + 0.5)])
    check(list(page.rules().values()) == ["H"], "keys: one is reset")
    page.steps("keys-pad", start + [cap(0), "#pad", "#l1", "#cross", "Use these buttons"])
    check(sorted(page.rules().values()) == ["H", "pad:cross+l1"], "keys: L1 + Cross (%s)" % page.rules())
    page.steps("keys-all", start + ["Reset all"])
    check(page.rules() == {}, "keys: all are reset")


def winners(page):
    before = page.order()
    check(before[-3:] == ["Sky A", "Sky B", "Sky C"], "order: by name at first")
    hits = page.steps("winner", [open_mod(page, "Sky A")])
    check(len(lh.find_all(hits, "This mod")) == 2, "winner: a choice for each of the two mods with the same file")
    check(not lh.find_all(hits, "Earlier") and not lh.find_all(hits, "Later"), "winner: no stepping buttons")
    page.steps("winner-a", [open_mod(page, "Sky A"), "This mod"])
    now = page.order()
    check(now.index("Sky B") < now.index("Sky A") < now.index("Sky C"), "winner: A wins over B, still loses to C (%s)" % now[-3:])
    check([n for n in now if not n.startswith("Sky")] == [n for n in before if not n.startswith("Sky")], "winner: the others stay")
    hits = page.steps("no-winner", [open_mod(page, "Night Radio")])
    check(not lh.find_all(hits, "This mod"), "winner: nothing for a mod that shares no file")


def archive_mods(root):
    """Big Fixes brings a whole gta3.img, A Car one model of it on its own."""
    write_mod(root, "A Car", {"mod.ini": "name=A car\nauthor=Somebody\n", "cheetah.dff": "d" * 60})
    write_mod(root, "Big Fixes", {"mod.ini": "name=Big fixes\nauthor=Somebody\n"})
    with open(os.path.join(root, "Big Fixes", "gta3.img"), "wb") as f:
        f.write(b"VER2" + struct.pack("<I", 1) + struct.pack("<IHH24s", 1, 1, 0, b"cheetah.dff") + b"\0" * 4056)


def whole_archive(page):
    chosen = lambda: mods_tool.read_state(page.mods)["wins"]  # noqa: E731
    hits = page.steps("archive", [open_mod(page, "Big Fixes")])
    check(len(lh.find_all(hits, "This mod")) == 1, "archive: a choice against the mod with the single file")
    page.steps("archive-same", [open_mod(page, "A Car"), "This mod"])
    check(not chosen(), "archive: the single file wins already, a click on it changes nothing (%s)" % (chosen(),))
    page.steps("archive-chosen", [open_mod(page, "Big Fixes"), "This mod"])
    check([tuple(p) for p in chosen()] == [("Big Fixes", "A Car")], "archive: the player's choice is kept (%s)" % (chosen(),))
    page.steps("archive-back", [open_mod(page, "A Car"), "This mod"])
    check([tuple(p) for p in chosen()] == [("A Car", "Big Fixes")], "archive: and turned round again (%s)" % (chosen(),))


def moving(page):
    tops = [n for n in page.order() if not n.startswith("Project Props 4 -")]

    def drag(hits, t):
        grips = lh.find_all(hits, "#grip")
        check(len(grips) == len(tops), "grips: one per row (%d)" % len(grips))
        (x, y), end = lh.center(grips[0]), grips[2]
        return lh.join("m:%d,%d@%g" % (x, y, t - 0.1), lh.drag_script((x, y), (x, round(end.y + end.h - 4)), t)), t + 1.2
    page.steps("drag", [drag])
    now = [n for n in page.order() if n in tops]
    check(now == tops[1:3] + [tops[0]] + tops[3:], "grips: the first row is put after the third (%s)" % now)
    page.steps("drag-half", [lambda hits, t: (lh.join("m:%d,%d@%g" % (*lh.center(lh.find_all(hits, "#grip")[0]), t - 0.1),
                                                     lh.drag_script(lh.center(lh.find_all(hits, "#grip")[0]), (560, 420), t, 1.2).rsplit(";", 1)[0]), t + 1.3)], 0)
    hits = page.look("grip-look", "", 1.5)
    labels = [h.label for h in hits if h.on]
    tabs = ["k:%d" % VK_TAB] * (labels.index("#grip") + 1)
    page.steps("keys-move", tabs + ["k:%d" % VK_ENTER, "k:%d" % VK_DOWN, "k:%d" % VK_ENTER])
    check([n for n in page.order() if n in tops] == [now[1], now[0]] + now[2:], "grips: Enter, Down, Enter moves a row one down (%s)" % page.order())
    page.steps("keys-move-esc", tabs + ["k:%d" % VK_ENTER, "k:%d" % VK_DOWN, "k:%d" % VK_ESC])
    check([n for n in page.order() if n in tops] == [now[1], now[0]] + now[2:], "grips: Esc puts it back")


def addons(page):
    pack = [open_mod(page, "Project Props 4")]
    hits = page.steps("addons", pack)
    # Sidewalk Weeds is "not yet" in the catalogue: named among the parts that are off, without a switch
    check(len([h for h in hits if h.label.startswith("#on") and "#addon" in h.path]) == 3, "add-ons: three small switches in the pack's card")
    page.steps("addon-on", pack + [("#onLOD Trees", "#addon")])
    check(page.enabled("Project Props 4 - LOD Trees") and not page.enabled("Project Props 4 - Urbanize"), "add-ons: its switch turns on just that one")


def phone_caps(page):
    page.args = ["--caps", "mobile", "--touch", "--viewport", "390x844", "--safe-area", "47,0,34,0"]
    cap = lambda hits, t: (lh.tap(*lh.center(lh.find_all(hits, "#cap")[0]), t), t + 0.5)  # noqa: E731
    start = [open_mod(page, "Garage Menu"), SETTINGS]
    page.steps("phone-keys", start)
    hits = page.steps("phone-waiting", start + [cap, "#r1", "#triangle"])
    check(bool(lh.find_all(hits, "Use these buttons")), "phone: the cap opens the pad's buttons")


def many(page):
    page.steps("many", [open_mod(page, "Mod 01"), "This mod"])
    now = page.order()
    check(now.index("Mod 01") == now.index("Mod 60") + 1 == 59, "many: 60 mods, the first one wins over the last (%s)" % now[-3:])


def main():
    if not os.path.isfile(base.EXE):
        print("no launcher at", base.EXE, "(python3 tools/build.py --launcher)")
        return 2
    work = tempfile.mkdtemp(prefix="sa_mod_panel_")

    def sixty(root):
        for i in range(1, 61):
            write_mod(root, "Mod %02d" % i, {"same.dff" if i in (1, 60) else "own%d.dff" % i: "x" * 60})
    try:
        for part in (key_caps, winners, moving, addons, phone_caps):
            part(Panel(os.path.join(work, part.__name__)))
        whole_archive(Panel(os.path.join(work, "archive"), archive_mods))
        many(Panel(os.path.join(work, "many"), sixty))
    finally:
        if KEEP:
            os.makedirs(KEEP, exist_ok=True)
            for p in glob.glob(os.path.join(work, "*", "*.png")):
                if "-look" not in p:
                    shutil.copy2(p, KEEP)
        if failures and os.environ.get("SA_KEEP_SCRATCH"):
            print("kept", work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("launcher_mod_panel_check:", "%d FAILED" % len(failures) if failures else "all ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
