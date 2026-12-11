#!/usr/bin/env python3
"""The Saves page's import and export buttons in the real launcher (a --screenshot run, no window): tap "Import a PS2 or PC save"
(the pick comes from SA_LAUNCHER_PICK_FILE), then look at the card on disk and at the page's answer.

    python3 tools/saves_launcher_check.py [LAUNCHER]

The saves are made up (BLOCK, the version word, zeros). tools/saves_native_check.py is the check of the import itself.
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import launcher_hits as lh  # noqa: E402

EXE = lh.launcher_exe()
FOLDER = "BASLUS-20946GTA50000"
fails = []


def check(cond, what):
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        fails.append(what)


def run(work, name, script, pick, wait, native=True):
    """One screenshot run of the Saves sheet on the scratch data folder; the widgets it drew."""
    extra = {"SA_NATIVE_SAVES": "1"} if native else {}
    env = lh.scratch_env(os.path.join(work, "env"), SA_DATA_DIR=os.path.join(work, "data"), SA_LAUNCHER_PICK_FILE=pick or "", **extra)
    hits = os.path.join(work, name + ".hits")
    args = ["--screenshot", os.path.join(work, name + ".png"), "--screen", "sheet:saves", "--size", "900x1900", "--wait", str(wait),
            "--hits", hits] + (["--touch-script", script] if script else [])
    proc = subprocess.run([EXE] + args, env=env, capture_output=True, text=True, timeout=300, cwd=work)
    check(proc.returncode == 0, "%s: the launcher ran (%d) %s" % (name, proc.returncode, proc.stderr.strip()[:200]))
    return lh.read_hits(hits) if proc.returncode == 0 and os.path.isfile(hits) else []


def main():
    work = tempfile.mkdtemp(prefix="saves-launcher-")
    try:
        os.makedirs(os.path.join(work, "data"))
        save = bytearray(202752)
        save[0:5] = b"BLOCK"
        save[5:9] = (0x641DDC4C).to_bytes(4, "little")  # the version word the game and the import check
        save[9:25] = b"Into the Country"
        raw = os.path.join(work, "1  Into the Country.b")
        open(raw, "wb").write(bytes(save))
        hits = run(work, "look", "", raw, 1.5)
        h = lh.find_hit(hits, "Import a PS2 or PC save")
        check(h is not None, "the Saves page has Import a PS2 or PC save")
        check(lh.find_hit(hits, "Import a save folder") is not None, "... and Import a save folder")
        check(lh.find_hit(hits, "Export my saves (zip)", enabled=False) is not None or lh.find_hit(hits, "Export my saves (zip)") is not None,
              "... and Export my saves")
        if h is None:
            return
        run(work, "import", lh.tap(*lh.center(h), 1.5, hover=True), raw, 5.0)
        card = os.path.join(work, "data", "mc0", FOLDER)
        check(os.path.isfile(os.path.join(card, "1  Into the Country.b")), "the tap imported the save into the card")
        check(os.path.isfile(os.path.join(card, ".ps2x-order")), "... and wrote .ps2x-order")
        # the card now lists the save: its row has Export, which opens the formats; the card image and the zip buttons are enabled
        after = run(work, "after", "", None, 2.5)
        check(lh.find_hit(after, "Export") is not None, "the save's row has Export")
        check(lh.find_hit(after, "Export as a memory card image (.ps2)") is not None, "... and the page has Export as a memory card image")
        out = os.path.join(work, "out")
        os.makedirs(out)
        opened = run(work, "formats", lh.tap(*lh.center(lh.find_hit(after, "Export")), 1.5, hover=True), out, 2.8)
        psu = lh.find_hit(opened, "As a .psu file")
        check(psu is not None and lh.find_hit(opened, "As a zip (the save folder)") is not None, "Export shows the two formats of one save")
        if psu is not None:
            exp = lh.find_hit(after, "Export")
            run(work, "psu", lh.join(lh.tap(*lh.center(exp), 1.5, hover=True), lh.tap(*lh.center(psu), 3.0, hover=True)), out, 5.5)
            made = [n for n in os.listdir(out) if n.endswith(".psu")]
            check(len(made) == 1 and os.path.getsize(os.path.join(out, made[0])) > 202752, "the tap on .psu wrote a .psu file: %r" % made)
        card_btn = lh.find_hit(after, "Export as a memory card image (.ps2)")
        if card_btn is not None:
            run(work, "card", lh.tap(*lh.center(card_btn), 1.5, hover=True), out, 5.0)
            made = [n for n in os.listdir(out) if n.endswith(".ps2")]
            check(len(made) == 1 and os.path.getsize(os.path.join(out, made[0])) == 8388608, "the card image button wrote an 8 MB .ps2: %r" % made)
    finally:
        if not os.environ.get("KEEP"):
            shutil.rmtree(work, ignore_errors=True)
        else:
            print("kept", work)
    print("[saves-launcher] %d failed" % len(fails))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
