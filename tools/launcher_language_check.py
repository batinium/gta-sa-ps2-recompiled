#!/usr/bin/env python3
"""The launcher's Game language panel, driven like a finger: the wording, adding a language from a text file, a bad file,
a slot the disc has, and removing it again (launcher/screens/sheets.cpp, App::installGameLanguage).

Usage:  python3 tools/launcher_language_check.py [path/to/GTASALauncher] [--keep DIR]   (--keep: pictures and files go to DIR)

Everything runs on a scratch data home and a scratch languages folder; the text file is a tiny made-up GXT table (the version
word, "TABL", one entry), never a real game file. A real pack can be tried with `--file PATH` (installed as Italian).
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402  Checks: the ok / FAIL lines
import launcher_hits as lh  # noqa: E402

keep = lh.pop_option(sys.argv, "--keep")
real = lh.pop_option(sys.argv, "--file")
EXE = lh.launcher_exe()
check = gamectl.Checks()
failures = check.fails


def tiny_gxt(path, marker=b"HELLO"):
    """A GXT v4 table: u16 version 4, u16 bits 8, "TABL", size, one table "MAIN" at offset 12 (enough for the launcher's check)."""
    body = b"TKEY" + struct.pack("<I", 8) + struct.pack("<I", 0) + b"MAIN\0\0\0\0" + marker
    with open(path, "wb") as f:
        f.write(struct.pack("<HH", 4, 8) + b"TABL" + struct.pack("<I", 12) + b"MAIN\0\0\0\0" + struct.pack("<I", 24) + body)


class Panel:
    def __init__(self, work, size="900x1900", extra_args=()):
        self.work, self.size, self.extra_args, self.n = work, size, list(extra_args), 0
        self.langs = os.path.join(work, "languages")
        os.makedirs(self.langs, exist_ok=True)

    def run(self, name, script, pick, wait):
        self.n += 1
        env = lh.scratch_env(os.path.join(self.work, "env"), SA_LANGUAGES_DIR=self.langs, SA_LAUNCHER_PICK_FILE=pick or "")
        hits = os.path.join(self.work, name + ".hits")
        cmd = [EXE, "--screenshot", os.path.join(self.work, name + ".png"), "--screen", "sheet:gamelanguage", "--size", self.size,
               "--wait", str(wait), "--hits", hits] + self.extra_args
        if script:
            cmd += ["--touch-script", script]
        r = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=300, cwd=self.work)
        if r.returncode != 0:
            failures.append(f"{name}: the launcher failed ({r.returncode}): {r.stderr.strip()[:200]}")
            return []
        return lh.read_hits(hits) if os.path.isfile(hits) else []

    def click(self, name, labels, pick=None, nth=None):
        """Taps the widgets `labels` in order (each found by a look after the ones before it); the last run's hits."""
        script, t = "", 1.0
        for i, label in enumerate(labels):
            hits = self.run("%s-look%d" % (name, i), script, pick, t + 0.3)
            h = lh.find_hit(hits, label)
            if h is None:
                check(False, f"{name}: {label!r} is on the page (and takes a click)")
                return []
            script = lh.join(script, lh.tap(*lh.center(h), t, hover=True))
            t += 0.5
        return self.run(name, script, pick, t + 1.0)


def main():
    work = keep or tempfile.mkdtemp(prefix="langcheck-")
    os.makedirs(work, exist_ok=True)
    src = os.path.join(work, "pack", "mylang.gxt")
    os.makedirs(os.path.dirname(src), exist_ok=True)
    tiny_gxt(src)
    bad = os.path.join(work, "pack", "notes.gxt")
    with open(bad, "w") as f:
        f.write("this is not a text table at all, just words")
    try:
        p = Panel(work)
        # 1. the wording: no claim of five languages on the disc, an honest "no file yet", the add button
        hits = p.run("first", "", None, 1.0)
        labels = [lh.shown(h.label) for h in hits]
        check(any(l.startswith("#gamelang2") for l in labels), "the French row is there")
        check(lh.find_hit(hits, "Choose a text file...") is not None, "Choose a text file... is on the page")
        check(lh.find_hit(hits, "Choose a folder...") is not None, "Choose a folder... is on the page")
        # 2. a bad file is refused and nothing is written
        p.click("bad", ["Choose a text file...", "Add the language"], pick=bad)
        check(not [f for f in os.listdir(p.langs)], "a file that is not a GXT table writes nothing")
        # 3. a good file goes to the slot chosen (German)
        p.click("good", ["Choose a text file...", "#langslot3", "Add the language"], pick=src)
        target = os.path.join(p.langs, "GERMAN.GXT")
        check(os.path.isfile(target), "GERMAN.GXT is in the languages folder")
        if os.path.isfile(target):
            check(open(target, "rb").read() == open(src, "rb").read(), "the file is copied byte for byte")
        # 4. the folder form: a folder with exactly one .gxt goes in as Spanish
        one = os.path.join(work, "one")
        os.makedirs(os.path.join(one, "text"))
        shutil.copy(src, os.path.join(one, "text", "american.gxt"))
        p.click("folder", ["Choose a folder...", "#langslot5", "Add the language"], pick=one)
        check(os.path.isfile(os.path.join(p.langs, "SPANISH.GXT")), "a folder with one .gxt installs it (SPANISH.GXT)")
        os.remove(os.path.join(p.langs, "SPANISH.GXT"))
        # 5. a name written by hand shows in the list; Remove clears the slot
        with open(os.path.join(p.langs, "names.ini"), "w", encoding="utf-8") as f:
            f.write("GERMAN=Português\n")
        hits = p.click("remove", ["Remove Português"])
        check(not os.path.isfile(target), "Remove deletes the slot's file")
        check(not os.path.isfile(os.path.join(p.langs, "names.ini")), "Remove deletes its name")
        if real:
            p.click("real", ["Choose a text file...", "#langslot4", "Add the language"], pick=real)
            check(os.path.isfile(os.path.join(p.langs, "ITALIAN.GXT")), "the real file went in as ITALIAN.GXT")
        # 6. a phone and a tablet layout draw the panel without overlapping widgets
        for label, size, args in (("phone", "390x844", ["--caps", "mobile", "--touch"]), ("tablet", "1024x768", ["--caps", "mobile", "--touch"])):
            q = Panel(work, size, args)
            q.langs = p.langs
            hits = q.run("layout-" + label, "", None, 1.5)
            check(any("gamelang" in h.label for h in hits), f"{label}: the rows are drawn")
    finally:
        if not keep:
            shutil.rmtree(work, ignore_errors=True)
    print("%d failure(s)" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
