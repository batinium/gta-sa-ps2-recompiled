#!/usr/bin/env python3
"""Hidden-run check of the mod lists' packs, the in-game profiles and the per-mod settings (docs/MODS.md "Packs", docs/MOD_PROFILES.md,
docs/MODS.md "Per-mod settings"): ONE game run, a scratch copy of the data, a few synthetic mods made here (a pack of three, a solo mod,
a data mod, the two settings examples, four zips). Silent (PS2X_AUDIO_SIM) and hidden; never your running game.

    python3 tools/mods_phase2_live.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> [--port 47961] [--keep]

Exits non-zero on a failure.
"""
import json
import os
import re
import shutil
import sys
import tempfile
import time
import zipfile
from argparse import ArgumentParser, RawDescriptionHelpFormatter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

G = None
check = gamectl.Checks()


def cmd(c, timeout=30.0):
    return G.send(c, timeout)


def frames(n=6):
    time.sleep(0.06 * n)


def press(key, n=1):
    for _ in range(n):
        cmd("press " + key + " 120")
        frames(4)


def mods_page_rows():
    """The visible page's rows: [(kind, label, value)] from `trainer rows`."""
    cmd("trainer rows")  # the first ask arms the dump; it is of the frame after
    time.sleep(0.4)
    r = cmd("trainer rows")
    out = []
    for line in r.split("\x1e")[1:]:  # the first record is the header (page title); a row each after it
        p = line.split("\t")
        if len(p) >= 3:
            out.append((p[0], p[1], p[2]))
    return out


def find_row(label):
    rs = mods_page_rows()
    for i, (_, l, v) in enumerate(rs):  # an exact label first ("Settings" is also how "Settings gauge" starts)
        if l.lower() == label.lower():
            return i, v
    for i, (_, l, v) in enumerate(rs):
        if l.lower().startswith(label.lower()):
            return i, v
    return -1, ""


def value_of(label):
    return find_row(label)[1]


def open_mods():
    cmd("trainer open mods")
    time.sleep(0.6)
    cmd("trainer tab content")
    time.sleep(0.8)


def goto(path):
    cmd("trainer goto " + path)
    time.sleep(1.5)


def select_and(path, label, key="Enter"):
    """Opens the page `path` of the Mods tab afresh (the selection is on its first row), moves Down to the row `label` and presses `key`."""
    open_mods()
    goto(path)
    i, _ = find_row(label)
    if i < 0:
        check(False, "row %r exists on %s (rows: %s)" % (label, path, [l for _, l, _ in mods_page_rows()][:14]))
        return False
    press("Down", i)
    press(key)
    time.sleep(0.8)
    return True


def mod_state(name):
    r = cmd("mods report " + name)
    m = re.search(r"mod %s (on|off)" % re.escape(name), r)
    return m.group(1) if m else "?"


def read_text(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def mk_mod(root, folder, files, ini):
    d = os.path.join(root, folder)
    os.makedirs(d)
    open(os.path.join(d, "mod.ini"), "w").write(ini)
    for name, data in files.items():
        os.makedirs(os.path.dirname(os.path.join(d, name)), exist_ok=True)
        open(os.path.join(d, name), "wb").write(data)
    return d


def mk_zip(path, entries):
    with zipfile.ZipFile(path, "w") as z:
        for n, d in entries.items():
            z.writestr(n, d)


def packs_section(work, data):
    print("-- packs")
    open_mods()
    i, v = find_row("Retro Pack")
    check(i >= 0 and v == "all 3 on", "a pack of three is ONE group row: 'Retro Pack' value %r" % v)
    check(find_row("Retro - Alpha")[0] < 0, "closed: its parts are not listed")
    check(find_row("Solo Car")[0] >= 0, "a mod without a pack stays a plain row")
    goto("Retro Pack")  # selects the group row and opens it
    check(find_row("Retro - Alpha")[0] > find_row("Retro Pack")[0] >= 0 and find_row("Retro - Charlie")[0] >= 0, "open: the three parts follow the group row")
    press("Left")  # the group switch: every part
    check(value_of("Retro Pack") == "all 3 off" and [mod_state(n) for n in ("Retro - Alpha", "Retro - Bravo", "Retro - Charlie")] == ["off"] * 3, "Left on the group row switches every part off (%s)" % value_of("Retro Pack"))
    press("Right")
    check(value_of("Retro Pack") == "all 3 on" and mod_state("Retro - Bravo") == "on", "Right switches them on again")
    # several archives dropped at once: one question, one name, pack= on both
    a, b = os.path.join(work, "DropA.zip"), os.path.join(work, "DropB.zip")
    cmd("mods drop %s|%s" % (a, b))
    time.sleep(1.5)
    st = cmd("textform state")
    check("open=1" in st and "KEEP THESE 2 MODS" in st, "two archives dropped together ask once: %s" % st)
    cmd("textform set 0 Drop Pack")
    frames(6)
    cmd("textform save")
    for _ in range(60):
        time.sleep(1.0)
        if os.path.isdir(os.path.join(data, "mods", "DropA")) and os.path.isdir(os.path.join(data, "mods", "DropB")):
            break
    check("pack=Drop Pack" in read_text(os.path.join(data, "mods", "DropA", "mod.ini")) and "pack=Drop Pack" in read_text(os.path.join(data, "mods", "DropB", "mod.ini")), "Keep together: both mod.ini files got pack=Drop Pack")
    cmd("mods reload")
    open_mods()
    check(value_of("Drop Pack") == "all 2 on", "the new pack is one group row: %r" % value_of("Drop Pack"))
    # cancelled: installed apart, no pack
    cmd("mods drop %s|%s" % (os.path.join(work, "DropC.zip"), os.path.join(work, "DropD.zip")))
    time.sleep(1.5)
    check("open=1" in cmd("textform state"), "the question again")
    cmd("textform cancel")
    for _ in range(60):
        time.sleep(1.0)
        if os.path.isdir(os.path.join(data, "mods", "DropC")) and os.path.isdir(os.path.join(data, "mods", "DropD")):
            break
    check(os.path.isdir(os.path.join(data, "mods", "DropC")) and "pack=" not in read_text(os.path.join(data, "mods", "DropC", "mod.ini")), "Cancel installs them apart, no pack=")
    cmd("trainer close")


def profiles_section(data):
    print("-- profiles")
    meta = os.path.join(os.path.dirname(os.path.join(data, "mods")), "mods_meta.json")
    cmd("mods reload")
    open_mods()
    check(find_row("Profile: none")[0] >= 0, "the Mods tab has a 'Profile: none' row: %s" % [l for _, l, _ in mods_page_rows()][:10])
    goto("Profile")
    check(find_row("Save the mods that are on")[0] >= 0, "the profiles page opens")
    select_and("Profile", "Save the mods that are on")
    time.sleep(1.0)
    check("open=1" in cmd("textform state"), "'new profile' opens the name form")
    cmd("textform set 0 All on")
    frames(6)
    cmd("textform save")
    time.sleep(1.5)
    doc = json.loads(read_text(meta) or "{}")
    names = [p.get("name") for p in doc.get("profiles", [])]
    check("All on" in names and doc.get("active") == "All on", "mods_meta.json has the profile 'All on', active: %s" % doc.get("active"))
    n_all = len([p for p in doc.get("profiles", []) if p.get("name") == "All on"][0].get("enabled", [])) if "All on" in names else 0
    check(n_all >= 7, "it holds the mods that were on (%d)" % n_all)
    # a leaner set: the data mod and a solo mod off
    cmd("mods disable White infernus")
    cmd("mods disable Solo Car")
    cmd("mods reload")
    check("restart needed" in cmd("mods report"), "switching a data mod off: restart needed")
    select_and("Profile", "Save the mods that are on")
    time.sleep(1.0)
    cmd("textform set 0 Lean")
    frames(6)
    cmd("textform save")
    time.sleep(1.5)
    doc = json.loads(read_text(meta) or "{}")
    lean = [p for p in doc.get("profiles", []) if p.get("name") == "Lean"]
    check(lean and "Solo Car" not in lean[0].get("enabled", []) and doc.get("active") == "Lean", "'Lean' left out the two mods that were off")
    # switch to All on through its page
    open_mods()
    goto("Profile/All on")
    check(find_row("Switch to it")[0] >= 0, "a profile's page has 'Switch to it': %s" % [l for _, l, _ in mods_page_rows()])
    check("on" in value_of("Switch to it"), "its row says what changes: %r" % value_of("Switch to it"))
    select_and("Profile/All on", "Switch to it")
    time.sleep(2.0)
    check(mod_state("Solo Car") == "on" and mod_state("White infernus") == "on", "switch: the profile's mods are on (%s, %s)" % (mod_state("Solo Car"), mod_state("White infernus")))
    check("restart needed" not in cmd("mods report"), "back to the boot set: no restart needed")
    snaps = os.path.join(os.path.dirname(meta), "mods_snapshots")
    check(os.path.isdir(snaps) and len(os.listdir(snaps)) >= 1, "a snapshot was taken before the switch")
    # and to Lean: the data mod goes off: restart needed, marked
    select_and("Profile/Lean", "Switch to it")
    time.sleep(2.0)
    check(mod_state("Solo Car") == "off" and mod_state("White infernus") == "off", "switch to Lean: both off again")
    check("restart needed" in cmd("mods report"), "switching a data mod off by profile: restart needed")
    open_mods()
    goto("/")
    check(find_row("Restart now")[0] >= 0, "the Mods tab offers Restart now: %s" % [l for _, l, _ in mods_page_rows()][:14])
    # snapshots page and restore
    goto("Profile/Restore a snapshot")
    check(len([r for r in mods_page_rows() if r[0] == "I"]) >= 2, "the snapshots page lists the snapshots (%d)" % len([r for r in mods_page_rows() if r[0] == "I"]))
    press("Enter")  # newest: puts the switches of before the Lean switch back
    time.sleep(2.0)
    check(mod_state("Solo Car") == "on", "restoring the newest snapshot puts Solo Car back on (%s)" % mod_state("Solo Car"))
    cmd("trainer close")


def settings_section(data):
    print("-- settings")
    mod = "Settings gauge"  # the name in the menus (mod.ini)
    fold = "SettingsGauge"  # the folder: what `lua exec` / `lua log` call it
    cmd("mods reload")
    out = cmd("lua list")
    if fold not in out:
        cmd("lua reload")
        time.sleep(2.0)
        out = cmd("lua list")
    check(fold in out and "running" in out, "the settings-gauge script runs: %s" % out[:200])
    api = cmd("lua exec %s return game.api" % fold)
    check("0.4" in api, "game.api is 0.4: %s" % api)
    check(cmd("lua exec %s return tostring(settings.get('opacity'))" % fold).find("150") >= 0, "settings.register in Lua: opacity default 150")
    open_mods()
    goto(mod)
    check(find_row("Settings")[0] >= 0 and value_of("Settings") == "5", "the mod's page has a Settings row (5 settings): %r" % value_of("Settings"))
    goto("/")
    open_mods()
    goto("%s/Settings" % mod)
    labels = [l for _, l, _ in mods_page_rows()]
    check(labels[:5] == ["Show the gauge", "Units", "Size", "Show / hide key", "Background"] and "Restore the defaults" in labels, "the page lists them in order: %s" % labels)
    ini = os.path.join(data, "mods", fold, "settings.ini")
    select_and("%s/Settings" % mod, "Show the gauge")  # Enter flips the switch
    check("show=0" in read_text(ini), "a switch writes settings.ini (show=0): %r" % read_text(ini))
    check(cmd("lua exec %s return tostring(settings.get('show'))" % fold).find("false") >= 0, "settings.get('show') is false (a boolean)")
    check("setting show = false" in cmd("lua log " + fold), "on_setting_changed reached the script: %s" % cmd("lua log " + fold)[-200:])
    select_and("%s/Settings" % mod, "Units")
    check("units=mph" in read_text(ini) and cmd("lua exec %s return settings.get('units')" % fold).find("mph") >= 0, "a choice steps: units=mph")
    select_and("%s/Settings" % mod, "Size", "Right")
    check("size=110" in read_text(ini) and cmd("lua exec %s return math.type(settings.get('size'))" % fold).find("integer") >= 0, "a number steps (Right): size=110, an integer")
    # a key: Enter, then press K
    select_and("%s/Settings" % mod, "Show / hide key")
    check(value_of("Show / hide key") == "press a key...", "a key row waits for a key: %r" % value_of("Show / hide key"))
    press("K")
    frames(8)
    check("hotkey=K" in read_text(ini), "the key is saved: %r" % read_text(ini))
    mk = cmd("modkeys rescan")
    check("Settings: Show / hide key" in mk and "setting" in mk and ";SettingsGauge;" in mk, "the key is claimed on the Mod keys page: %s" % mk[:300])
    # Lua side: set, event
    check(cmd("lua exec %s return tostring(settings.set('size', 150))" % fold).find("true") >= 0 and "size=150" in read_text(ini), "settings.set from Lua writes the file")
    # restore defaults
    select_and("%s/Settings" % mod, "Restore the defaults")
    check("show=1" in read_text(ini) and "units=km/h" in read_text(ini) and "size=100" in read_text(ini), "Restore the defaults: %r" % read_text(ini))
    # the ini-driven mod: the value is written into the mod's own ini, the rest of the file kept
    mod2 = "Settings for an ini mod"
    cmd("mods reload")
    open_mods()
    goto("%s/Settings" % mod2)
    check(find_row("Glow")[0] >= 0, "the settings.json mod has a Settings page: %s" % [l for _, l, _ in mods_page_rows()])
    own = os.path.join(data, "mods", mod2, "GlowMod.ini")
    before = read_text(own)
    select_and("%s/Settings" % mod2, "Glow")  # toggle: Glow = 1 -> 0
    after = read_text(own)
    check("Glow = 0" in after and after.replace("Glow = 0", "Glow = 1") == before, "a mapped setting is written into the mod's own ini, one line, nothing else changed: %r" % after[:200])
    check(not os.path.exists(os.path.join(data, "mods", mod2, "settings.ini")), "nothing in settings.ini for a mapped setting")
    cmd("trainer close")


def main():
    global G
    ap = ArgumentParser(description=__doc__, formatter_class=RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47961, keep=True)
    ap.add_argument("--only", default="packs,profiles,settings")
    a = ap.parse_args()
    only = set(a.only.split(","))
    if gamectl.available(a.port):
        sys.exit("port %d already answers: another game is there; pick a free --port" % a.port)
    work = tempfile.mkdtemp(prefix="mods_phase2_")
    src = os.path.join(work, "src_mods")
    os.makedirs(src)
    dff = b"\0" * 64
    for n, car in (("Alpha", "cadrona"), ("Bravo", "infernus"), ("Charlie", "bobcat")):
        mk_mod(src, "Retro - " + n, {car + ".dff": dff}, "name=Retro - %s\nauthor=Tester\npack=Retro Pack\n" % n)
    mk_mod(src, "Solo Car", {"stallion.dff": dff}, "name=Solo Car\nauthor=Tester\n")
    shutil.copytree(os.path.join(ROOT, "examples", "mods", "white-infernus"), os.path.join(src, "White infernus"))
    open(os.path.join(src, "White infernus", "mod.ini"), "w").write("name=White infernus\n")
    shutil.copytree(os.path.join(ROOT, "examples", "mods", "settings-gauge"), os.path.join(src, "SettingsGauge"))  # a folder name without spaces: `lua exec` takes the first word as the mod
    shutil.copytree(os.path.join(ROOT, "examples", "mods", "settings-for-ini"), os.path.join(src, "Settings for an ini mod"))
    for z, car in (("DropA", "cadrona"), ("DropB", "infernus"), ("DropC", "bobcat"), ("DropD", "stallion")):
        mk_zip(os.path.join(work, z + ".zip"), {"%s/%s.dff" % (z, car): dff})
    mods = [os.path.join(src, d) for d in sorted(os.listdir(src))]
    G = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=mods, env={"SA_UI_HELP_PANEL": "1", "PS2X_CAPTURE_SIZE": "1280x1900"}, keep=a.keep, work=os.path.join(work, "game"), kept_note="scratch:")
    try:
        if not G.wait(300.0):
            sys.exit("game did not answer")
        if not G.wait_player(420):
            sys.exit("the game never got a player ped")
        time.sleep(3)
        data = G.data
        for name, fn in (("packs", lambda: packs_section(work, data)), ("profiles", lambda: profiles_section(data)), ("settings", lambda: settings_section(data))):
            if name in only:
                try:
                    fn()
                except Exception as e:  # keep the game for the next section
                    check(False, "%s section stopped: %r" % (name, e))
    finally:
        G.stop()
        shutil.rmtree(work, ignore_errors=True) if not a.keep else print("kept:", work)
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
