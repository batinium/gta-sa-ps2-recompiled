#!/usr/bin/env python3
"""Hidden-run check: every new model of a mod gets its place in the streaming table, also when the look-up of its name is interrupted.

    python3 tools/newids_places_check.py --exe build/sa --iso SA.iso --data EMPTY_DIR [--port 47930] [--mods DIR] [--old]

The game reads a mod's archive (MODELS/MODADD.IMG) at the start and looks every entry up by name. An EE checkpoint inside that
look-up once lost one entry in some starts; the first street that showed the model then asked for a read of nothing for ever
("Error reading the disc"). SA_NEWIDS_CUT_TEST=1 asks for a checkpoint in every look-up, and the control command `newids` counts
the new models without a place: it must say no_place=0. Without --mods the test's own mod is made (tools/tests/make_synth_mods.py,
synth-animobjs: 24 new objects). --old: with the repair off (SA_NEWIDS_WHOLE_CALLS=0), models must be missing. Exit 1 when it is not so."""
import re
import subprocess
import sys
import tempfile
from argparse import ArgumentParser
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
from gamectl import HiddenGame  # noqa: E402


def ask_newids(o, mods, work):
    """one start on the test save; the answer of `newids`"""
    env = {"PS2X_CONTROL": "1", "SA_MODS_DIR": str(mods), "SA_NEWIDS_CUT_TEST": "1", "SA_NEWIDS_WHOLE_CALLS": "0" if o.old else "1"}
    game = HiddenGame(o.exe, o.iso, o.data, o.port, work=str(work), env=env, save="outside", timeout=60)
    try:
        game.boot(timeout=600)
        return game.send("newids")
    finally:
        game.stop()


def main():
    ap = ArgumentParser(description=__doc__.splitlines()[0])
    for need in ("--exe", "--iso", "--data"):
        ap.add_argument(need, required=True)
    ap.add_argument("--port", type=int, default=47930)
    ap.add_argument("--mods", help="a mods folder with new models")
    ap.add_argument("--old", action="store_true", help="repair off: models must be missing")
    o = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix="newids_places_") as tmp:
        mods = Path(o.mods or Path(tmp, "mods")).resolve()
        if not o.mods:
            subprocess.run([sys.executable, str(TOOLS / "tests" / "make_synth_mods.py"), str(mods), "--only", "synth-animobjs"], check=True, stdout=subprocess.DEVNULL)
        answer = ask_newids(o, mods, Path(tmp, "work"))
    print(answer[:400])
    m = re.search(r"models=([1-9]\d*) no_place=(\d+)", answer)
    if not m:
        print("newids_places: FAILED: no new models in this run")
        return 1
    lost = int(m[2])
    good = (lost > 0) == o.old
    print(f"newids_places: {'ok' if good else 'FAILED'}: {m[1]} new models, {lost} without a place" + (" (repair off)" if o.old else ""))
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
