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
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import launcher_hits as lh  # noqa: E402

EXE = lh.launcher_exe()
FOLDER = "BASLUS-20946GTA50000"
fails = []


def check(cond, what):
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        fails.append(what)


def run(work, name, script, pick, wait, native=True, phone=False):
    """One screenshot run of the Saves sheet on the scratch data folder; the widgets it drew."""
    extra = {"SA_NATIVE_SAVES": "1"} if native else {}
    env = lh.scratch_env(os.path.join(work, "env"), SA_DATA_DIR=os.path.join(work, "data"), SA_LAUNCHER_PICK_FILE=pick or "", **extra)
    hits = os.path.join(work, name + ".hits")
    size = "390x844" if phone else "900x1900"
    args = ["--screenshot", os.path.join(work, name + ".png"), "--screen", "sheet:saves", "--size", size, "--wait", str(wait),
            "--hits", hits] + (["--touch-script", script] if script else [])
    if phone:
        # The desktop binary lists the card through tasks_tools. Keep that
        # capability while exercising the same narrow touch layout as Android.
        args += ["--touch"]
    proc = subprocess.run([EXE] + args, env=env, capture_output=True, text=True, timeout=300, cwd=work)
    check(proc.returncode == 0, "%s: the launcher ran (%d) %s" % (name, proc.returncode, proc.stderr.strip()[:200]))
    return lh.read_hits(hits) if proc.returncode == 0 and os.path.isfile(hits) else []


def phone_rows(work):
    # The second import backed up the card. Scroll to that backup and the autosave just above it.
    script = lh.join(*(lh.drag_script((195, 705), (195, 180), t) for t in (1.5, 2.6, 3.7)))
    hits = run(work, "phone_rows", script, None, 5.1, phone=True)
    for labels in (("Delete", "Export"), ("Restore",)):
        # Only the quick save has Delete. Match by path so a card file's Export cannot stand in for it.
        anchor = lh.find_hit(hits, labels[0])
        row = [h for h in hits if anchor and h.path == anchor.path]
        meta = lh.find_hit(row, "#save-meta", enabled=False)
        actions = [lh.find_hit(row, label) for label in labels]
        check(meta and meta.w >= 230 and meta.h >= 34 and
              all(a and a.h >= 40 and a.y >= meta.y + meta.h for a in actions) and
              all(not lh.hits_overlap(a, b) for i, a in enumerate(actions) for b in actions[:i]),
              "390x844: %s below two readable lines, without overlap (%r)" % ("/".join(labels), row))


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
        # a compressed .zip of a save: the launcher of every system unpacks it (built without zlib, it refuses)
        zipped = os.path.join(work, "saves.zip")
        with zipfile.ZipFile(zipped, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("2  Home Invasion.b", bytes(save[:9] + b"Home Invasion\0\0\0" + save[25:]))
        run(work, "import_zip", lh.tap(*lh.center(lh.find_hit(after, "Import a PS2 or PC save")), 1.5, hover=True), zipped, 5.0)
        check(os.path.isfile(os.path.join(card, "2  Home Invasion.b")), "a compressed .zip of a save is imported")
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
        as_zip = lh.find_hit(opened, "As a zip (the save folder)")
        if as_zip is not None:
            run(work, "zip", lh.join(lh.tap(*lh.center(lh.find_hit(after, "Export")), 1.5, hover=True), lh.tap(*lh.center(as_zip), 3.0, hover=True)), out, 5.5)
        card_btn = lh.find_hit(after, "Export as a memory card image (.ps2)")
        if card_btn is not None:
            run(work, "card", lh.tap(*lh.center(card_btn), 1.5, hover=True), out, 5.0)
            made = [n for n in os.listdir(out) if n.endswith(".ps2")]
            check(len(made) == 1 and os.path.getsize(os.path.join(out, made[0])) == 8388608, "the card image button wrote an 8 MB .ps2: %r" % made)
        # each export, imported into an empty card: the same bytes; and the card they came from is as it was
        names = {f: open(os.path.join(card, f), "rb").read() for f in os.listdir(card) if f.endswith(".b")}
        exports = [os.path.join(out, n) for n in sorted(os.listdir(out))]
        check(sorted(e.rsplit(".", 1)[1] for e in exports) == ["ps2", "psu", "zip"], "one export of each kind: %r" % [os.path.basename(e) for e in exports])
        kept = os.path.join(work, "data")
        for e in exports:
            os.rename(kept, kept + ".full")
            os.makedirs(kept)
            run(work, "back", lh.tap(*lh.center(h), 1.5, hover=True), e, 5.0)
            got = {f: open(os.path.join(card, f), "rb").read() for f in (os.listdir(card) if os.path.isdir(card) else []) if f.endswith(".b")}
            want = 2 if e.endswith(".ps2") else 1
            check(len(got) == want and all(names.get(f) == b for f, b in got.items()), "%s comes back with the same bytes (%d saves)" % (os.path.splitext(e)[1], len(got)))
            shutil.rmtree(kept)
            os.rename(kept + ".full", kept)
        check(names["1  Into the Country.b"] == bytes(save), "the imported save is the file that was given, byte for byte")
        # the quick saves and autosaves: listed with what they are, taken out, deleted after a question
        folder = os.path.join(work, "data", "mc0", "quicksaves")
        os.makedirs(folder)
        save[-4:] = sum(save[:-4]).to_bytes(4, "little")
        auto = os.path.join(folder, "auto-20261215-120000.sav")
        with open(auto, "wb") as f:
            f.write(bytes(save) + b"\nSA-QUICKSAVE 1\nkind=auto\ntime=1765800000\ntitle=Into the Country\nplace=Ganton\n")
        phone_rows(work)
        shown = run(work, "quick", "", None, 2.5)
        delete = lh.find_hit(shown, "Delete")
        check(delete is not None, "the autosave's row has Delete")
        if delete is not None:
            asked = run(work, "quick_ask", lh.tap(*lh.center(delete), 1.5, hover=True), None, 2.8)
            check(os.path.isfile(auto) and lh.find_hit(asked, "Cancel") is not None, "Delete asks first")
            yes = lh.find_all(asked, "Delete")
            run(work, "quick_delete", lh.join(lh.tap(*lh.center(delete), 1.5, hover=True), lh.tap(*lh.center(yes[-1]), 3.0, hover=True)), None, 4.5)
            check(not os.path.exists(auto), "... and the answer Delete deletes it")
    finally:
        if not os.environ.get("KEEP"):
            shutil.rmtree(work, ignore_errors=True)
        else:
            print("kept", work)
    print("[saves-launcher] %d failed" % len(fails))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
