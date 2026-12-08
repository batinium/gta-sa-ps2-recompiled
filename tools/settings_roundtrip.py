#!/usr/bin/env python3
"""Every setting keeps what the player chose: sa.ini -> the game -> sa.ini -> the game again (hidden runs, scratch files only).

    python3 tools/settings_roundtrip.py --exe build/sa --iso ISO --data SCRATCH_DATA_DIR [--port 47940] [--report FILE]

The registry comes from `sa --dump-settings-json`, so a new setting is covered without touching this file. Six games are started (A, B, C, D, G, H),
each with its own scratch sa.ini (SA_SETTINGS_INI; SA_SETTINGS_WRITE=1 lets a hidden run write it; the player's sa.ini is never read):

  A  every setting set to a value that is not its default, in the file -> `settings` over the control channel must report the same
     value (a key that comes back as the default was reset or refused at load; the game's note is printed for settings whose
     effective value may differ, e.g. Model memory).
  B  an empty file; every setting changed with `setting KEY VALUE` (the menu's own path: validate, save, apply) -> `quit` -> the file
     must hold every changed value (a changed value that is not in the file was lost).
  C  the file of B, started again: every value must come back (the second half of the round trip).
  D  a file from before defaults.version: settings never chosen keep their old default, the first save writes the mark.
  E  a new install (empty file) on this computer: the first-install defaults of defaults.version 5 (registry only, no game).
  F  a file written by the previous build (defaults.version=2): the keys whose default changed in 3 keep their old default, the
     version-2 keys (Match window ...) are not handed back (registry only).
  G  that file, one setting changed with `setting`, quit: the change is kept, the mark becomes 4 and the old values are written.
  H  an sa.ini that only holds the disc path (what a phone's launcher writes before the first run): it counts as a new install, so
     every setting starts at its first-install default (registry, then a game); one change and quit writes only iso, the mark and
     that change (no legacy values, no other keys).

Settings that are not saved (`transient`: debug.overlay_page) are left out of A-C; the stats overlay switch (graphics.perf_overlay) is
a normal A-C setting. A separate step in B / C checks the page: `setting` changes it live and it follows the stats overlay switch,
the file never holds it, a file that holds it is ignored, and a restart is back at Off.

Keys the check cannot drive (key bindings, whose values collide in a group) are only loaded in A and listed. Settings an environment
variable sets in these runs are reported as 'env'. Exit code 1 when a value was lost, reset or changed.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from doctor import total_ram  # noqa: E402

RS = "\x1e"
UNSAFE = {"display.window"}  # full screen / windowed: a test run does not touch the window
PAGES = ["off", "perf", "target", "info", "boxes"]
# the game keeps one in-between mechanism: when both are set, Frame generation (MetalFX 2x) wins and Frame interpolation is turned
# off ("frame generation on: frame interpolation off"). The round trip drives Frame interpolation; Frame generation is covered
# (chosen in sa.ini, exclusive both ways) by tools/framegen_check.py.
EXCLUSIVE_LEFT_OUT = {"display.framegen"}
TRANSIENT = {"debug.overlay_page"}  # never saved or loaded (Spec.transient); driven in its own step
DEFAULTS_VERSION = 5  # the mark this build writes (settings::profiles::kDefaultsVersion, src/settings/profiles.h)


def desktop_ram_default():
    """game.ram_mb on a new desktop install (sa_limits.cpp defaultRamMb): 256 MB with 7.5 GB of RAM or more, else 128."""
    return 256 if total_ram() >= (7680 << 20) else 128


def registry(exe, ini, env):
    out = os.path.join(os.path.dirname(ini), "registry.json")
    e = dict(env)
    e["SA_SETTINGS_INI"] = ini
    subprocess.run([exe, "--dump-settings-json", out], env=e, check=True, timeout=60)
    with open(out, encoding="utf-8") as f:
        return json.load(f)["settings"]


def other_value(s):
    """A valid value that is not the default (None: cannot be chosen here)."""
    d = s["default"]
    if s["type"] == "toggle":
        return 1 - d
    if s["type"] == "choice":
        vals = [c["value"] for c in s["choices"] if c["value"] != d]
        return vals[-1] if vals else None  # the last one: the biggest / most unusual
    if s["type"] == "integer":
        for v in (s["max"], s["min"], (s["min"] + s["max"]) // 2):
            if v != d:
                return v
    return None


class Game(gamectl.HiddenGame):
    """The game run in place (its folder, `iso .`) on `ini` (written back: SA_SETTINGS_WRITE); `unset` = your variables
    left out (main: every SA_* but SA_BUILD_DIR). Started and answering when made; stop: quit, 20 s, kill."""

    def __init__(self, exe, iso, data, ini, port, log, unset):
        super().__init__(exe, iso, data, port, copy_data=False, copy_exe=False, args=[iso, "."], log=log, unset=unset,
                         stop="wait", grace=20, env={"PS2X_CONTROL": "1", "SA_SETTINGS_INI": ini, "SA_SETTINGS_WRITE": "1"})
        if not self.wait(600):
            self.proc.kill()
            raise RuntimeError("the game did not answer (" + log + ")")
        time.sleep(3)

    def settings(self):
        reply = self.send("settings")
        out = {}
        for rec in reply.split(RS)[1:]:
            f = rec.split("\t")
            out[f[0]] = {"value": int(f[1]), "default": int(f[2]), "env": f[3] == "1", "note": f[4] if len(f) > 4 else ""}
        return out

    def page(self):
        """The debug overlay page the game is on now (`dbg state`; the `settings` value of the page is only refreshed by the menu)."""
        t = self.send("dbg state")
        return PAGES.index(t.split()[1].split("=")[1]) if t.startswith("ok page=") else -1



def read_ini(path):
    out = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            t = line.strip()
            if t and t[0] not in "#;" and "=" in t:
                k, v = t.split("=", 1)
                out[k.strip()] = v.strip()
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--iso", required=True)
    ap.add_argument("--data", required=True, help="a scratch copy of a data folder (cache/ with the staged ELF)")
    ap.add_argument("--port", type=int, default=47940)
    ap.add_argument("--report")
    a = ap.parse_args()
    exe = os.path.abspath(a.exe)
    work = tempfile.mkdtemp(prefix="sa_roundtrip_")
    env = dict(os.environ)
    for k in list(env):
        if k.startswith("SA_") and k not in ("SA_BUILD_DIR",):
            del env[k]
    unset = [k for k in os.environ if k not in env]  # the same variables, left out of the game runs
    findings = []
    notes = []

    ini_a = os.path.join(work, "a.ini")
    open(ini_a, "w").close()
    reg = registry(exe, ini_a, env)
    specs = [s for s in reg if s["type"] != "action" and not s.get("hidden") and not s.get("transient")]  # transient: env.txt rows (Overrides page), not in sa.ini
    want = {}
    for s in specs:
        v = other_value(s)
        if v is not None:
            want[s["key"]] = v
    for s in specs:
        if s["key"] in TRANSIENT or s["key"] in EXCLUSIVE_LEFT_OUT:
            want.pop(s["key"], None)
    for s in specs:  # a hidden test run must never show a window or leave the desktop alone
        if s["key"] in UNSAFE or s.get("env") == "SA_FULLSCREEN":
            want.pop(s["key"], None)
    skipped = [s["key"] for s in specs if s["key"] not in want]
    print("%d settings in the registry, %d with a value to test, %d skipped (%s)" % (len(specs), len(want), len(skipped), ", ".join(skipped[:8])))

    # A: ini -> game. The file carries this build's mark, like every sa.ini the game writes: without it the file is from
    # before defaults.version 4 (the ram default changed there), and its game.ram_mb=128 (the value A picks) is dropped as the old pinned default.
    with open(ini_a, "w") as f:
        f.write("defaults.version=%d\n" % DEFAULTS_VERSION)
        for k, v in want.items():
            f.write("%s=%d\n" % (k, v))
        f.write("debug.overlay_page=3\n")  # not a saved setting: must be ignored at load
    g = Game(exe, a.iso, a.data, ini_a, a.port, os.path.join(work, "a.log"), unset)
    try:
        got = g.settings()
        page_a = g.page()
    finally:
        g.stop()
    if want.get("graphics.perf_overlay") == 1 and not got["graphics.perf_overlay"]["env"] and page_a != 1:
        findings.append(("A", "debug.overlay_page", "stats overlay on in the file, the page is %d at start (expected 1)" % page_a))
    r = got.get("debug.overlay_page")
    if r is None:
        findings.append(("A", "debug.overlay_page", "not in the game's registry"))
    elif not r["env"] and r["value"] != 0:
        findings.append(("A", "debug.overlay_page", "a line in sa.ini was loaded (page %d), the page is not saved" % r["value"]))
    for k, v in want.items():
        r = got.get(k)
        if k.startswith("touch."):
            continue  # kept in touch_controls.json (a test run writes none), not in sa.ini
        if r is None:
            findings.append(("A", k, "not in the game's registry"))
        elif r["env"]:
            notes.append("A %s: set by its environment variable in this run" % k)
        elif r["value"] != v:
            findings.append(("A", k, "ini %d -> game %d (default %d)" % (v, r["value"], r["default"])))
        if r and r["note"] and not r["env"]:
            notes.append("A %s=%d note: %s" % (k, v, r["note"]))

    # B: the menu's path -> ini
    ini_b = os.path.join(work, "b.ini")
    open(ini_b, "w").close()
    g = Game(exe, a.iso, a.data, ini_b, a.port + 1, os.path.join(work, "b.log"), unset)
    changed = {}
    try:
        fresh = g.settings()
        envset = {k for k, r in fresh.items() if r["env"]}
        for s in specs:  # an empty file is a new install: every setting starts at its (new) default
            r = fresh.get(s["key"])
            if r and not r["env"] and s["type"] != "key" and r["value"] != s["default"]:
                findings.append(("B", s["key"], "empty file: game starts at %d, default %d" % (r["value"], s["default"])))
        for k, v in want.items():
            if s_is_key(reg, k) or k in envset:
                continue
            reply = g.send("setting %s %d" % (k, v))
            if reply != "ok %d" % v:
                findings.append(("B", k, "setting %d -> '%s'" % (v, reply)))
            else:
                changed[k] = v
        time.sleep(1)
        live = g.settings()
        for k, v in changed.items():
            if live.get(k, {}).get("value") != v:
                findings.append(("B", k, "set %d, the game reports %s" % (v, live.get(k, {}).get("value"))))
        # the debug overlay page: live only, never in the file; it and the stats overlay switch are one overlay (the page is read
        # with `dbg state`: the `settings` value of a switch the game flipped itself is only refreshed by the open menu)
        if "debug.overlay_page" in fresh and "debug.overlay_page" not in envset and "graphics.perf_overlay" not in envset:
            if changed.get("graphics.perf_overlay") == 1 and g.page() != 1:
                findings.append(("B", "debug.overlay_page", "stats overlay on, the page is %d (expected 1, Performance)" % g.page()))
            for page in (3, 4, 2, 0):
                reply = g.send("setting debug.overlay_page %d" % page)
                time.sleep(0.5)
                now = g.page()
                if reply != "ok %d" % page or now != page:
                    findings.append(("B", "debug.overlay_page", "setting %d -> '%s', `dbg state` reports page %d" % (page, reply, now)))
            g.send("setting debug.overlay_page 1")
            time.sleep(0.5)
            if g.page() != 1:
                findings.append(("B", "debug.overlay_page", "Performance: `dbg state` reports page %d" % g.page()))
            g.send("setting graphics.perf_overlay 0")  # the stats overlay switch off: the page goes off with it
            time.sleep(1)
            if g.page() != 0:
                findings.append(("B", "graphics.perf_overlay", "switched off, the page is still %d" % g.page()))
            g.send("setting graphics.perf_overlay 1")
            time.sleep(1)
            if g.page() != 1:
                findings.append(("B", "graphics.perf_overlay", "switched on, the page is %d (expected 1)" % g.page()))
            changed["graphics.perf_overlay"] = 1  # ends on, as chosen in A-C: the restart (C) starts with the Performance page
    finally:
        g.stop()
    ini = read_ini(ini_b)
    for k, v in changed.items():
        if ini.get(k) != str(v):
            findings.append(("B", k, "changed to %d, sa.ini has %s" % (v, ini.get(k, "no line"))))
    if "debug.overlay_page" in ini:
        findings.append(("B", "debug.overlay_page", "written to sa.ini (%s), the page is not saved" % ini["debug.overlay_page"]))

    # C: the saved file -> game again
    g = Game(exe, a.iso, a.data, ini_b, a.port + 2, os.path.join(work, "c.log"), unset)
    try:
        got = g.settings()
        page_c = g.page()
    finally:
        g.stop()
    for k, v in changed.items():
        r = got.get(k)
        if k.startswith("touch."):
            continue
        if r and not r["env"] and r["value"] != v:
            findings.append(("C", k, "saved %d -> after restart %d" % (v, r["value"])))
    exp = 1 if changed.get("graphics.perf_overlay") == 1 else 0
    if not got.get("graphics.perf_overlay", {}).get("env") and page_c != exp:
        findings.append(("C", "debug.overlay_page", "after restart the page is %d, expected %d (stats overlay %s)" % (page_c, exp, changed.get("graphics.perf_overlay"))))

    # D: a file from before defaults.version (a disc path and one unrelated setting): settings that never were chosen keep their old default
    # (Spec.legacyDefault), the others their default; the first save adds the mark and the legacy values stay in the file
    legacy = {s["key"]: s["legacyDefault"] for s in specs if s.get("legacyDefault", -1) >= 0}
    ini_d = os.path.join(work, "d.ini")
    d_line = next((k for k in want if k not in legacy and k != "graphics.perf_overlay" and not k.startswith("touch.")), None)
    with open(ini_d, "w") as f:  # a disc path alone is a new install now (case H): the old file needs a real, unrelated line
        f.write("iso=unrelated\n%s=%d\n" % (d_line, want[d_line]))
    g = Game(exe, a.iso, a.data, ini_d, a.port + 3, os.path.join(work, "d.log"), unset)
    try:
        got = g.settings()
        for s in specs:
            r = got.get(s["key"])
            if not r or r["env"] or s["type"] == "key":
                continue
            exp = legacy.get(s["key"], s["default"])
            if s["key"] == d_line:
                exp = want[d_line]
            if r["value"] != exp:
                findings.append(("D", s["key"], "old sa.ini: game starts at %d, expected %d" % (r["value"], exp)))
        # a save (any change) must keep the legacy values and write the mark
        other = next((s for s in specs if s["key"] not in legacy and s["key"] in want and s["key"] not in envset and s["key"] != d_line), None)
        if other:
            g.send("setting %s %d" % (other["key"], want[other["key"]]))
            time.sleep(1)
    finally:
        g.stop()
    ini = read_ini(ini_d)
    if ini.get("defaults.version") != str(DEFAULTS_VERSION):
        findings.append(("D", "defaults.version", "not written to the old file (has %s)" % ini.get("defaults.version", "no line")))
    for k, v in legacy.items():
        if v != next(s["default"] for s in specs if s["key"] == k) and ini.get(k) != str(v) and k not in envset:
            findings.append(("D", k, "legacy value %d lost on save (sa.ini has %s)" % (v, ini.get(k, "no line"))))

    # E / F (registry dumps load the file the way the game does; no game needed)
    new_desktop = {"display.frame_cap": 0, "display.vsync": 1, "display.scale": 2, "display.aniso": 2, "display.msaa": 1,
                   "graphics.lod_distance": 125, "graphics.view_distance": 125, "graphics.model_memory_auto": 1, "game.ram_mb": desktop_ram_default(), "graphics.model_memory": 24,
                   "display.skip_intro": 1, "display.aspect": 0, "display.hud": 2, "graphics.motion_blur": 0,
                   "game.realistic_spawning": 0, "controls.auto_lock": 0}
    if sys.platform.startswith("win") or sys.platform in ("darwin",) or sys.platform.startswith("linux"):
        ini_e = os.path.join(work, "e.ini")  # a new install: an empty file (ini_a holds the A values, not a new install)
        open(ini_e, "w").close()
        reg_e = {s["key"]: s for s in registry(exe, ini_e, env) if s["type"] != "action"}
        for k, s in reg_e.items():
            if s["type"] != "key" and not s.get("overridden") and s["value"] != s["default"]:
                findings.append(("E", k, "empty file: starts at %d, default %d" % (s["value"], s["default"])))
        for k, v in new_desktop.items():
            if k in reg_e and not reg_e[k].get("overridden") and reg_e[k]["value"] != v:
                findings.append(("E", k, "new install starts at %d, expected %d" % (reg_e[k]["value"], v)))
        ini_f = os.path.join(work, "f.ini")
        with open(ini_f, "w") as f:
            f.write("defaults.version=2\niso=unrelated\n")
        reg_f = {s["key"]: s for s in registry(exe, ini_f, env) if s["type"] != "action"}
        for k, s in reg_f.items():
            if s.get("overridden") or s["type"] == "key":
                continue
            exp = s["legacyDefault"] if s.get("changedIn", 2) > 2 and s["legacyDefault"] >= 0 else s["default"]
            if s["value"] != exp:
                findings.append(("F", k, "version-2 file: starts at %d, expected %d" % (s["value"], exp)))
        if reg_f["game.ram_mb"]["value"] != 64:
            findings.append(("F", "game.ram_mb", "a version-2 file did not keep 64 MB"))
        if reg_f["display.frame_cap"]["value"] != 30 or reg_f["display.scale"]["value"] != 1:
            findings.append(("F", "display.frame_cap", "a version-2 file did not keep 30 fps / 1x"))
        # H: an sa.ini that only holds the disc path is a new install too (the phone's launcher writes it before the first run)
        ini_h = os.path.join(work, "h.ini")
        with open(ini_h, "w") as f:
            f.write("iso=/scratch/disc.iso\n")
        reg_h = {s["key"]: s for s in registry(exe, ini_h, env) if s["type"] != "action"}
        for k, s in reg_h.items():
            if s.get("overridden") or s["type"] == "key":
                continue
            if s["value"] != s["default"]:
                findings.append(("H", k, "iso-only file: starts at %d, first-install default %d" % (s["value"], s["default"])))
        g = Game(exe, a.iso, a.data, ini_h, a.port + 5, os.path.join(work, "h.log"), unset)
        try:
            got = g.settings()
            for k, r in got.items():
                if not r["env"] and k in reg_h and reg_h[k]["type"] != "key" and r["value"] != r["default"]:
                    findings.append(("H", k, "iso-only file, game starts at %d, default %d" % (r["value"], r["default"])))
            h_key = next((s["key"] for s in specs if s["key"] in want and s["key"] not in envset and s["key"] not in TRANSIENT
                          and s["type"] != "key" and not s["key"].startswith("touch.") and s["key"] != "graphics.perf_overlay"), None)
            if h_key and g.send("setting %s %d" % (h_key, want[h_key])) != "ok %d" % want[h_key]:
                findings.append(("H", h_key, "the change was refused"))
            time.sleep(1)
        finally:
            g.stop()
        ini = read_ini(ini_h)
        extra = sorted(k for k in ini if k not in ("iso", "defaults.version", h_key))
        if extra:
            findings.append(("H", ",".join(extra[:6]), "unexpected keys written to an iso-only file after one change (%d)" % len(extra)))
        if ini.get("defaults.version") != str(DEFAULTS_VERSION):
            findings.append(("H", "defaults.version", "has %s, expected %d" % (ini.get("defaults.version", "no line"), DEFAULTS_VERSION)))
        if ini.get("iso") != "/scratch/disc.iso":
            findings.append(("H", "iso", "the disc path was changed: %s" % ini.get("iso", "no line")))
        if h_key and ini.get(h_key) != str(want[h_key]):
            findings.append(("H", h_key, "the change is not in the file (%s)" % ini.get(h_key, "no line")))
        # G
        shutil.copy(ini_f, os.path.join(work, "g.ini"))
        g = Game(exe, a.iso, a.data, os.path.join(work, "g.ini"), a.port + 4, os.path.join(work, "g.log"), unset)
        try:
            g.send("setting display.scale 4")
            time.sleep(1)
            got = g.settings()
            if got["display.scale"]["value"] != 4 and not got["display.scale"]["env"]:
                findings.append(("G", "display.scale", "a change was overridden: %d" % got["display.scale"]["value"]))
        finally:
            g.stop()
        ini = read_ini(os.path.join(work, "g.ini"))
        if ini.get("defaults.version") != str(DEFAULTS_VERSION):
            findings.append(("G", "defaults.version", "has %s, expected %d" % (ini.get("defaults.version", "no line"), DEFAULTS_VERSION)))
        if ini.get("display.scale") != "4":
            findings.append(("G", "display.scale", "the change is not in the file (%s)" % ini.get("display.scale", "no line")))
        if ini.get("display.frame_cap") != "30":
            findings.append(("G", "display.frame_cap", "old value 30 not written (%s)" % ini.get("display.frame_cap", "no line")))

    lines = ["%s  %-34s %s" % f for f in findings] or ["every setting kept its value in all runs"]
    lines += [""] + sorted(set(notes))
    text = "\n".join(lines)
    print(text)
    if a.report:
        with open(a.report, "w") as f:
            f.write(text + "\n")
    shutil.rmtree(work, ignore_errors=True) if not findings else print("files kept in " + work)
    return 1 if findings else 0


def s_is_key(reg, key):
    return any(s["key"] == key and s["type"] == "key" for s in reg)


if __name__ == "__main__":
    sys.exit(main())
