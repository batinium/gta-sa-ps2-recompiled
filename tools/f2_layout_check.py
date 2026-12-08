#!/usr/bin/env python3
"""The F2 settings menu's categories (src/settings/settings_layout.cpp, docs/UX_MENUS.md): reads `sa --dump-settings-json`
(no window, no disc, no game run) and checks the layout against the registry.

    python3 tools/f2_layout_check.py [--exe build/sa] [--baseline OLD_SA_EXE] [--table FILE]

  - every setting has an entry in the layout table (a new setting needs one line there), each key is listed once;
  - every category is one of the fixed nine; sub-categories other than Advanced hold at most 8 rows; Advanced rows have a group;
  - a category's row labels are unique (two rows named alike are told apart);
  - --baseline: an older build's registry: every key it had is still there with the same type, default and range, so a saved
    sa.ini loads the same (the roundtrip of the values is tools/settings_roundtrip.py);
  - --table FILE writes the old -> new table (markdown).
Exit code 1 on a finding.
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile

ALIAS = {"Display": "Display", "Image": "Graphics", "Sound": "Audio", "Game": "Gameplay", "Keyboard & mouse": "Controls",
         "Controllers": "Controls", "Touch controls": "Controls", "Profiles": "Profiles", "Expert": "System", "Recording": "System",
         "Overrides": "System"}  # an old page -> the category that carries its name on
CATEGORIES = ["Display", "Graphics", "Audio", "Controls", "Gameplay", "Interface", "Language", "Profiles", "System"]


def dump(exe, env_extra=None):
    with tempfile.TemporaryDirectory() as d:
        ini = os.path.join(d, "sa.ini")
        open(ini, "w").close()
        out = os.path.join(d, "reg.json")
        env = dict(os.environ, SA_SETTINGS_INI=ini)
        env.update(env_extra or {})
        subprocess.run([exe, "--dump-settings-json", out], env=env, check=True, timeout=120)
        with open(out, encoding="utf-8") as f:
            return json.load(f)["settings"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default="build/sa")
    ap.add_argument("--baseline")
    ap.add_argument("--table")
    a = ap.parse_args()
    new = dump(a.exe)
    bad = []

    keys = [s["key"] for s in new]
    for k in sorted({k for k in keys if keys.count(k) > 1}):
        bad.append("key registered twice: " + k)
    for s in new:
        if not s.get("f2Mapped"):
            bad.append("no layout entry: %s (%s / %s, label %s)" % (s["key"], s["page"], s["section"], s["label"]))
        if s["f2Category"] not in CATEGORIES:
            bad.append("%s: category %r is not one of the fixed list" % (s["key"], s["f2Category"]))
        if s["f2Sub"] == "Advanced" and not s["f2Group"]:
            bad.append("%s: an Advanced row needs a group" % s["key"])
    # sub-category sizes and labels
    sub = {}
    labels = {}
    for s in new:
        if s.get("hidden"):
            continue
        sub.setdefault((s["f2Category"], s["f2Sub"]), []).append(s["key"])
        labels.setdefault(s["f2Category"], {}).setdefault(s["f2Label"] or s["label"], []).append(s["key"])
    for (c, sb), ks in sub.items():
        if sb != "Advanced" and len(ks) > 8:
            bad.append("%s > %s holds %d rows (at most 8)" % (c, sb, len(ks)))
    for c, d in labels.items():
        for lab, ks in d.items():
            if len(ks) > 1:
                bad.append("%s: label %r is used by %s" % (c, lab, ", ".join(ks)))
    now = {s["key"]: s for s in new}
    if a.baseline:
        base = {s["key"]: s for s in dump(a.baseline)}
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
