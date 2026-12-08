#!/usr/bin/env python3
"""The desktop Mods page's profile bar, clicked in a real launcher run, with the results read from the disk.

Runs GTASALauncher hidden (--screenshot, never a window) on a scratch mods folder with three made-up mods (no real mod, no
game file), a scratch data home and HOME. Each step is one run whose finger script clicks the profile bar's buttons by their
labels: a run that only looks comes first (--hits, tools/launcher_hits.py) and finds where the button is after the clicks
before it; the folder is put back after each look, so only the last run of a step changes anything.

  * New profile, type a name, Save profile: mods_meta.json holds it with the mods that are on, made active
  * a mod's switch off, then a second profile
  * Switch to it (asks, then switches): modmanager.ini turns the mod back on, the profile is active
  * Switch, then Undo in the same run: back to how it was (the mod off, the other profile active)
  * Save the mods that are on: the profile's list follows the switches
  * Rename (typed), Delete (asks, then deletes)
  * Export... / Import... (SA_LAUNCHER_PICK_FILE answers the file panel a screenshot run never opens): the export holds
    the profiles, the import brings a deleted one back

Usage:  python3 tools/launcher_mod_profiles_check.py [path/to/GTASALauncher]
Exit code 0 when everything holds. SA_KEEP_SCRATCH=1 keeps the scratch folder after a failure.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402  Checks: the ok / FAIL lines
import launcher_hits as lh  # noqa: E402

EXE = lh.launcher_exe()
MODS = ("Alpha Car", "Beta Car", "Gamma Car")
ACTIVE = "● "  # the bar marks the active profile
check = gamectl.Checks()
failures = check.fails


class Page:
    """The Mods page of a desktop launcher on work/data/mods (mods_meta.json beside it)."""

    def __init__(self, work):
        self.work = work
        self.data = os.path.join(work, "data")
        self.mods = os.path.join(self.data, "mods")
        self.runs = 0
        for m in MODS:
            os.makedirs(os.path.join(self.mods, m))
            with open(os.path.join(self.mods, m, "car.dff"), "w") as f:
                f.write(m * 50)

    def run(self, name, script, wait, pick=None):
        self.runs += 1
        extra = {"SA_MODS_DIR": self.mods}
        if pick:
            extra["SA_LAUNCHER_PICK_FILE"] = pick
        env = lh.scratch_env(os.path.join(self.work, "env"), **extra)
        hits = os.path.join(self.work, name + ".hits")
        cmd = [EXE, "--screenshot", os.path.join(self.work, name + ".png"), "--screen", "mods", "--wait", str(wait), "--hits", hits]
        if script:
            cmd += ["--touch-script", script]
        r = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=300, cwd=self.work)
        if r.returncode != 0:
            failures.append(f"{name}: the launcher failed ({r.returncode}): {r.stderr.strip()[:200]}")
            return []
        return lh.read_hits(hits) if os.path.isfile(hits) else []

    def look(self, name, script, wait):
        """A run whose effects are undone: the data folder is put back as it was."""
        keep = self.data + ".keep"
        shutil.copytree(self.data, keep, symlinks=True)
        try:
            return self.run(name, script, wait)
        finally:
            shutil.rmtree(self.data)
            os.rename(keep, self.data)

    def step(self, name, actions, wait=3.0, pick=None):
        """Clicks `actions` in one run: a label (str), (label, nth), ("text", TEXT) or ("profile", NAME). Every click is
        found by a look at the page after the ones before it; False (and a failure) when one is not on the page."""
        script, t = "", 1.0
        for i, a in enumerate(actions):
            if isinstance(a, tuple) and a[0] == "text":
                script = lh.join(script, "t:%s@%g" % (a[1], t))
                t += 0.4
                continue
            hits = self.look("%s-look%d" % (name, i), script, t + 0.3)
            if isinstance(a, tuple) and a[0] == "profile":
                h = lh.find_hit(hits, a[1], path="#mp-bar") or lh.find_hit(hits, ACTIVE + a[1], path="#mp-bar")
                what = "the profile " + a[1]
            else:
                label, nth = a if isinstance(a, tuple) else (a, 0)
                h = lh.find_hit(hits, label, nth=nth)
                what = repr(label) + (" #%d" % (nth + 1) if nth else "")
            if h is None:
                check(False, f"{name}: {what} is on the page (and takes a click)")
                return False
            script = lh.join(script, lh.tap(*lh.center(h), t, hover=True))
            t += 0.5
        self.run(name, script, max(wait, t + 1.0), pick)
        return True

    def meta(self):
        p = os.path.join(self.data, "mods_meta.json")
        if not os.path.isfile(p):
            return {}
        with open(p, encoding="utf-8") as f:
            return json.load(f)

    def profile(self, name):
        return next((p for p in self.meta().get("profiles", []) if p.get("name") == name), None)

    def enabled(self, mod):
        """The mod's switch as modmanager.ini says ([enabled] NAME=0 is off; no line is on)."""
        p = os.path.join(self.mods, "modmanager.ini")
        if not os.path.isfile(p):
            return True
        section = ""
        with open(p, encoding="utf-8") as f:
            for line in f:
                s = line.strip()
                if s.startswith("["):
                    section = s.lower()
                elif section == "[enabled]" and "=" in s and s.split("=", 1)[0].strip().lower() == mod.lower():
                    return s.split("=", 1)[1].strip() not in ("0", "false", "no", "off")
        return True


def on_list(prof):
    return sorted(prof.get("enabled", [])) if prof else None


def main():
    if not os.path.isfile(EXE):
        print("no launcher at", EXE, "(python3 tools/build.py --launcher)")
        return 2
    work = tempfile.mkdtemp(prefix="sa_mod_profiles_")
    page = Page(work)
    try:
        if page.step("new1", ["New profile", ("text", "Set One"), "Save profile"]):
            one = page.profile("Set One")
            check(on_list(one) == sorted(MODS), "New profile: 'Set One' holds the three mods that are on (%s)" % on_list(one))
            check(page.meta().get("active") == "Set One", "New profile: it is active")

        if page.step("gamma-off", [("#on", 2)]):
            check(not page.enabled("Gamma Car"), "the third row's switch: Gamma Car is off in modmanager.ini")
        if page.step("new2", ["New profile", ("text", "Set Two"), "Save profile"]):
            check(on_list(page.profile("Set Two")) == ["Alpha Car", "Beta Car"], "New profile: 'Set Two' holds the two that are on")
            check(page.meta().get("active") == "Set Two", "New profile: 'Set Two' is active")

        if page.step("switch", [("profile", "Set One"), "Switch to it", "Switch to Set One"]):
            check(page.enabled("Gamma Car"), "Switch to it: Gamma Car is on again in modmanager.ini")
            check(page.meta().get("active") == "Set One", "Switch to it: 'Set One' is active")

        if page.step("undo", [("profile", "Set Two"), "Switch to it", "Switch to Set Two", "Undo: Switched to Set Two"]):
            check(page.enabled("Gamma Car"), "Undo: the switch to 'Set Two' is undone (Gamma Car on again)")
            check(page.meta().get("active") == "Set One", "Undo: 'Set One' is active again")

        if page.step("save", [("#on", 0), ("profile", "Set One"), "Save the mods that are on"]):
            check(on_list(page.profile("Set One")) == ["Beta Car", "Gamma Car"],
                  "Save the mods that are on: 'Set One' follows the switches (%s)" % on_list(page.profile("Set One")))

        if page.step("rename", [("profile", "Set Two"), "Rename", ("text", " renamed"), "Rename"]):
            check(page.profile("Set Two") is None and page.profile("Set Two renamed") is not None, "Rename: 'Set Two' is now 'Set Two renamed'")

        export = os.path.join(work, "export.json")
        if page.step("export", ["Export..."], pick=export):
            doc = json.load(open(export, encoding="utf-8")) if os.path.isfile(export) else {}
            names = sorted(p.get("name") for p in doc.get("meta", {}).get("profiles", []))
            check(doc.get("format") == "sa-mods-meta-export" and names == ["Set One", "Set Two renamed"],
                  "Export...: the file holds both profiles (%s)" % names)

        if page.step("delete", [("profile", "Set Two renamed"), "Delete", "Delete"]):
            check(page.profile("Set Two renamed") is None and page.profile("Set One") is not None, "Delete: the profile is gone, the other stays")
            check(all(os.path.isdir(os.path.join(page.mods, m)) for m in MODS), "Delete: no mod folder was touched")

        if page.step("import", ["Import..."], pick=export):
            check(page.profile("Set Two renamed") is not None, "Import...: the deleted profile is back")
    finally:
        print("%d launcher runs" % page.runs)
        if failures and os.environ.get("SA_KEEP_SCRATCH"):
            print("pictures and hit lists kept in", work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("FAILED" if failures else "all ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
