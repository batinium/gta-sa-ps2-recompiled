#!/usr/bin/env python3
"""The F2 settings menu's categories (src/settings/settings_layout.cpp, docs/UX_MENUS.md): reads `sa --dump-settings-json`
(no window, no disc, no game run) and checks the layout against the registry.

    python3 tools/f2_layout_check.py [--exe build/sa] [--baseline OLD_SA_EXE] [--table FILE]
    python3 tools/f2_layout_check.py --exe build/stories/vcs     (GTA Stories; build/stories/lcs/lcs too)
    python3 tools/f2_layout_check.py --exe build/bully/bully --disc ISO     (Bully reads its disc first)

  - every setting has an entry in the layout table (a new setting needs one line there), each key is listed once;
  - every category is one of the fixed eight (Customize screen first, Support last); sub-categories other than Advanced hold at most 8 rows; Advanced rows have a group;
  - a second place of a row is on another page than its home, or in the group of another device, and the menu's own way in to the button editor is there: Move and resize buttons is
    the first row of Customize screen's first group (page, row: two steps on a phone);
  - every group of Controls and Customize screen says which device it is for (kDevices), or is one of EVERY_DEVICE: a new group that only a
    keyboard needs would else stand in a phone's list; a phone's Controls has at most 6 groups before anything is connected;
  - a category's row labels are unique (two rows named alike are told apart);
  - no help or note names a key ("F3", "Enter"): a phone has none, and the menu adds the word for the device used last;
  - every label, help, button and choice is a text the language files can have (tools/i18n_game.py collect());
  - --baseline: an older build's registry: every key it had is still there with the same type, default and range, so a saved
    sa.ini loads the same (the roundtrip of the values is tools/settings_roundtrip.py);
  - --table FILE writes the old -> new table (markdown).
Exit code 1 on a finding.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile

import i18n_game

ALIAS = {"Display": "Display", "Image": "Graphics", "Sound": "Audio", "Game": "Gameplay", "Keyboard & mouse": "Controls",
         "Controllers": "Controls", "Touch controls": "Controls", "Keyboard": "Controls", "Gamepad": "Controls", "Enhancements": "Gameplay",
         "Interface": "General", "Language": "General", "Profiles": "General",
         "System": "General", "Recording": "General", "Expert": "Support", "Overrides": "Support"}  # an old page -> the category that carries its name on
CATEGORIES = ["Customize screen", "Display", "Graphics", "Audio", "Controls", "Gameplay", "General", "Support"]
# the same in every language: names of graphics cards, renderers and languages, upscaler names, key combinations
NAMES_ONLY = {"display.gpu", "ui.language"}
RENDERERS = {"D3D11", "Vulkan", "Metal"}  # rhi::backendName
SAME_EVERYWHERE = re.compile(r"MetalFX|(Ctrl|Alt|Shift)\+")

KEY_NAME = re.compile(r"\b(F\d\d?|Enter|Esc|Backspace)\b")

# groups of Controls and Customize screen that are for whatever a player has
EVERY_DEVICE = {("Customize screen", "HUD"), ("Customize screen", "Move HUD parts"), ("Controls", "Gyro aiming"), ("Controls", "Menus")}
PHONE_GROUPS = 6

# more than 8 rows on purpose: Support is closed and holds lists of counters and switches for bug reports; the audit keeps the
# HUD parts' edge and reset rows with the parts, the walk key and its mode with the movement keys, the turn signals with the vehicle keys, the tools' keys with the menu keys and the gang's two keys with the actions (9 or 10 each)
LONGER = {("Support", "Capacity in use"): 17, ("Support", "Overrides"): 16, ("Customize screen", "Move HUD parts"): 10, ("Controls", "Movement keys"): 10, ("Controls", "Vehicle keys"): 9, ("Controls", "Action keys"): 9, ("Controls", "Menu and tool keys"): 9}
# a fold that has one row on some builds (the menu shows a one-row sub-category as a plain row): Frame generation on a Windows
# build without the GPU upscalers
ONE_ROW_OK = {("Display", "Frame generation")}


def dump(exe, env_extra=None, disc=None):
    with tempfile.TemporaryDirectory() as d:
        ini = os.path.join(d, "sa.ini")
        open(ini, "w").close()
        out = os.path.join(d, "reg.json")
        env = dict(os.environ, SA_SETTINGS_INI=ini, VCS_SETTINGS_INI=ini, VCS_DATA_DIR=d, SA_DATA_DIR=d, BULLY_DATA_DIR=d)
        env.update(env_extra or {})
        subprocess.run([exe] + ([disc] if disc else []) + ["--dump-settings-json", out], env=env, check=True, timeout=120)
        with open(out, encoding="utf-8") as f:
            return json.load(f)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default="build/sa")
    ap.add_argument("--baseline")
    ap.add_argument("--table")
    ap.add_argument("--disc", help="the game's disc image, for a game that reads it first")
    a = ap.parse_args()
    reg = dump(a.exe, disc=a.disc)
    new = reg["settings"]
    ours = reg.get("game", "sa") == "sa"  # the other games have lists of PS2 buttons, for keys and for a pad: their own sizes and names
    bad = []

    keys = [s["key"] for s in new]
    for k in sorted({k for k in keys if keys.count(k) > 1}):
        bad.append("key registered twice: " + k)
    for s in new:
        if not s.get("f2Mapped") and not s.get("hidden"):  # a hidden row (a partner key, a control name) is never listed
            bad.append("no layout entry: %s (%s / %s, label %s)" % (s["key"], s["page"], s["section"], s["label"]))
        if s["f2Category"] not in CATEGORIES:
            bad.append("%s: category %r is not one of the fixed list" % (s["key"], s["f2Category"]))
        if s["f2Sub"] == "Advanced" and not s["f2Group"]:
            bad.append("%s: an Advanced row needs a group" % s["key"])
    for s in new:  # (Alt+Enter is a window's and the keyboard and mouse groups have keys: not for a phone)
        if not s.get("hidden") and s["f2Device"] != "keys" and (key := KEY_NAME.search(s["help"].replace("Alt+Enter", ""))):
            bad.append("%s: its help names the key %s; say what it does, the menu adds the key for the device in use" % (s["key"], key.group(0)))
    # the second places, the devices
    listed = [s for s in new if not s.get("hidden")]
    device = {(s["f2Category"], s["f2Sub"]): s["f2Device"] for s in listed}
    for s in listed:
        for p in s["f2Also"]:
            other = device.get((p["category"], p["sub"]), s["f2Device"])  # (the touch stick's and the pad's row on Controls: a phone alone lists one)
            if p["category"] == s["f2Category"] and other == s["f2Device"] or p["category"] not in CATEGORIES:
                bad.append("%s: a second place on %s (its home is on %s)" % (s["key"], p["category"], s["f2Category"]))
        group = s["f2Group"] if s["f2Sub"] == "Advanced" else s["f2Sub"]
        if s["f2Category"] in ("Controls", "Customize screen") and not s["f2Device"] and (s["f2Category"], group) not in EVERY_DEVICE:
            bad.append("%s > %s: for which device? A line in kDevices (settings_layout.cpp), or in EVERY_DEVICE here" % (s["f2Category"], group))
    edit = [s for s in listed if s["key"] == "touch.edit"]
    if [(s["f2Category"], s["f2Sub"], s["f2Device"]) for s in edit] != [("Customize screen", "On-screen buttons", "touch")]:
        bad.append("touch.edit is not in Customize screen > On-screen buttons")
    phone = {s["f2Sub"] for s in listed if s["f2Category"] == "Controls" and s["f2Device"] in ("", "touch")}
    computer = {s["f2Sub"] for s in listed if s["f2Category"] == "Controls" and s["f2Device"] != "touch"}
    print("groups of Controls: phone %d, computer %d, with every device %d" % (len(phone), len(computer), len(phone | computer)))
    if len(phone) > PHONE_GROUPS:
        bad.append("Controls on a phone has %d groups: %s" % (len(phone), ", ".join(sorted(phone))))
    # sub-category sizes and labels
    sub = {}
    labels = {}
    for s in new:
        if s.get("hidden"):
            continue
        sub.setdefault((s["f2Category"], s["f2Sub"]), []).append(s["key"])
        labels.setdefault(s["f2Category"] if ours else (s["f2Category"], s["f2Sub"], s["f2Group"]), {}).setdefault(s["f2Label"] or s["label"], []).append(s["key"])
    for (c, sb), ks in sub.items():
        if ours and sb != "Advanced" and len(ks) < 2 and len([1 for (c2, _) in sub if c2 == c]) > 1 and (c, sb) not in ONE_ROW_OK:
            bad.append("%s > %s holds one row (a fold of one row: put it in another one)" % (c, sb))
        most = LONGER.get((c, sb), 8) if ours else 17
        if sb != "Advanced" and len(ks) > most:
            bad.append("%s > %s holds %d rows (at most %d)" % (c, sb, len(ks), most))
    for c, d in labels.items():
        for lab, ks in d.items():
            if len(ks) > 1:
                bad.append("%s: label %r is used by %s" % (c if ours else " > ".join(filter(None, c)), lab, ", ".join(ks)))
    # every text of a row is one the translations know (tools/i18n_game.py collect()); a hidden row is never drawn
    known = dict(i18n_game.collect())
    for folder in i18n_game.OWN:
        if not ours:
            known.update(i18n_game.collect_own(os.path.join(i18n_game.ROOT, folder), known))
    for s in new:
        texts = [s["f2Category"], s["f2Sub"], s["f2Group"], s["f2Label"]]
        if ours:  # (the others put many of their row texts together as they run)
            texts += [s["label"], s["help"], s["button"], s["lockedNote"]] + [c["label"] for c in s.get("choices") or []]
        for t in texts:
            if not s.get("hidden") and s["key"] not in NAMES_ONLY and t and t not in known and t not in RENDERERS and i18n_game.text_ok(t, False) and not SAME_EVERYWHERE.match(t):
                bad.append("%s: the language files cannot have %r (see TABLES in tools/i18n_game.py)" % (s["key"], t))
    now = {s["key"]: s for s in new}
    if a.baseline:
        base = {s["key"]: s for s in dump(a.baseline, disc=a.disc)["settings"]}
        for k, o in base.items():
            s = now.get(k)
            if not s:
                bad.append("baseline key gone: " + k)
                continue
            for f in ("type", "default", "min", "max", "choices"):
                if o.get(f) != s.get(f):
                    bad.append("%s: %s differs from the baseline" % (k, f))
    # moved: listed in a different category than the one its old page became; renamed: another row label
    moved = [s for s in new if s["f2Category"] != ALIAS.get(s["page"], s["page"])]
    resub = [s for s in new if s["f2Category"] == ALIAS.get(s["page"], s["page"]) and s["f2Sub"] != s["section"]]
    renamed = [s for s in new if s["f2Label"] and s["f2Label"] != s["label"]]
    print("settings: %d, in the layout table: %d, moved to another category: %d, same category but another sub-category: %d, renamed: %d"
          % (len(new), sum(1 for s in new if s["f2Mapped"]), len(moved), len(resub), len(renamed)))
    hidden = [s["key"] for s in new if s.get("hidden") and s.get("f2Mapped")]
    if hidden and ours:
        bad.append("hidden rows are in the layout table (take them out): " + ", ".join(hidden))
    for c in CATEGORIES:
        subs = {}
        for s in new:
            if s["f2Category"] == c and not s.get("hidden"):
                subs.setdefault(s["f2Sub"], []).append(s)
        print("%-10s %3d  %s" % (c, sum(len(v) for v in subs.values()), "; ".join("%s %d" % (k, len(v)) for k, v in subs.items())))
    if a.table:
        with open(a.table, "w", encoding="utf-8") as f:
            f.write("| key | old page > section | old label | new category > sub-category | new label | moved |\n|---|---|---|---|---|---|\n")
            for s in new:
                nl = s["f2Label"] or s["label"]
                sub_ = s["f2Sub"] + (" / " + s["f2Group"] if s["f2Group"] else "")
                mv = "category" if s in moved else ("sub-category" if s in resub else "")
                f.write("| `%s` | %s > %s | %s | %s > %s | %s | %s |\n" % (s["key"], s["page"], s["section"], s["label"].replace("|", "/"), s["f2Category"], sub_, nl.replace("|", "/"), mv))
    for b in bad:
        print("FINDING:", b)
    print("f2_layout_check:", "FAIL (%d)" % len(bad) if bad else "ok")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
