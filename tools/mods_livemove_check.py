#!/usr/bin/env python3
"""Hidden-run check of live entry moves (CARS10, src/game/sa_imgmove.h): a car mod turned on at runtime whose CARLOGIC stand-in
is bigger than the disc's gta3.img entry (HD GTA Vehicles copcarla: 87 sectors, the disc's entry 84) is served WHOLE, not cut
to the old size. Starts the game hidden on its own control port with a scratch copy of the data and of ONE car mod folder,
the mod turned OFF at boot (never your running game, no window):

  1 before: the car's CStreamingInfo position word (`carlogic dump CAR`) is the disc entry's
  2 `mods enable MOD`: the entry moved behind the archive, the game's position word points there with the stand-in's size
    (`mods list`: livemove_done / livemove_missing)
  3 spawn, `trainer modreload ID` (the game loads the stand-in): the collision the game read is the stand-in's whole one
    (guest tris == the host's served faces) and the car is drawn as the PC model without a hold

    python3 tools/mods_livemove_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> \\
        --mods "<mods dir>/HD Universe GTA Vehicles - HD GTA Vehicles" [--car copcarla:596] [--port 49160] [--shots DIR]

Exits non-zero on a failure. `--set SA_MODS_LIVEMOVE=0` shows the old cut (fails at 2 and 3).
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402


def clone_tree(src, dst):
    """A copy of a folder; APFS clones on macOS (an HD pack is ~700 MB)."""
    if sys.platform == "darwin" and subprocess.call(["cp", "-cR", src, dst]) == 0:
        return
    shutil.copytree(src, dst)


def guest_of(dump):
    """(position word, tris or None) of the guest part of `carlogic dump`."""
    m = re.search(r"stream [0-9a-f]{8} [0-9a-f]{8} ([0-9a-f]{8})", dump)
    t = re.search(r"colData [0-9a-f]+ spheres \d+ boxes \d+ tris (\d+)", dump)
    return (int(m.group(1), 16) if m else None), (int(t.group(1)) if t else None)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 49160, mods=True)
    ap.add_argument("--car", default="copcarla:596", help="NAME:ID, the model the mod replaces and its vehicle model id")
    ap.add_argument("--set", nargs="*", default=[], metavar="K=V", help="environment for the game (SA_MODS_LIVEMOVE=0: the old cut)")
    ap.add_argument("--shots", help="save a screenshot per step here")
    a = ap.parse_args()
    car, vid = a.car.split(":", 1)
    if len(a.mods) != 1:
        sys.exit("one car mod folder (--mods)")
    check, mod = gamectl.Checks(), os.path.basename(a.mods[0].rstrip("/"))

    work = tempfile.mkdtemp(prefix="livemove_")
    data = os.path.join(work, "data")
    os.makedirs(data)
    for name in os.listdir(a.data):  # the data copy without mods / recordings / backups / captures
        if not any(re.fullmatch(p.replace("*", ".*"), name) for p in gamectl.SKIP_DATA):
            clone_tree(os.path.join(a.data, name), os.path.join(data, name))
    os.makedirs(os.path.join(data, "mods"))
    clone_tree(a.mods[0], os.path.join(data, "mods", mod))
    with open(os.path.join(data, "mods", "modmanager.ini"), "w") as fh:  # off at boot: the disc's entries are what the game read
        fh.write("[enabled]\n%s=0\n" % mod)

    try:
        with gamectl.HiddenGame(a.exe, os.path.abspath(a.iso), data, a.port, env=dict(kv.split("=", 1) for kv in a.set), keep=a.keep, copy_data=False, work=work, timeout=120) as g:
            def step(command, settle, shot=None):
                r = g.send(command)
                time.sleep(settle)
                if shot and a.shots:
                    os.makedirs(a.shots, exist_ok=True)
                    g.send("screenshot " + os.path.join(os.path.abspath(a.shots), shot + ".png"))
                return r

            if not g.wait(900):
                sys.exit("game did not answer")
            if not g.wait_player(500):
                sys.exit("no player")
            step("trainer tp 2495 -1665 13.4", 10)  # Grove Street, outdoors
            before, _ = guest_of(g.send("carlogic dump " + car))
            check(before is not None, "1 before: %s position word %s (%s sectors at %s)" % (
                car, "%08x" % before if before is not None else "?", before >> 20 if before else "?", before & 0xFFFFF if before else "?"))

            check(step("mods enable " + mod, 8).startswith("ok"), "mods enable " + mod)
            lst = g.send("mods list")
            f = gamectl.reply_fields(lst.split(" ;; ")[0])
            print("     " + " ".join("%s=%s" % (k, v) for k, v in f.items() if k.startswith("livemove")), flush=True)
            dump = g.send("carlogic dump " + car)
            after, _ = guest_of(dump)
            host = re.search(r"\| (\d+) bytes \|", dump)
            faces = re.search(r"host served col: .*?\((\d+) spheres (\d+) boxes (\d+) faces\)", dump)
            need = (int(host.group(1)) + 2047) // 2048 if host else None
            check(need is not None and faces is not None, "2 the host serves a stand-in (%s sectors, %s faces)" % (need, faces.group(3) if faces else "?"))
            check(f.get("livemove") == "on" and int(f.get("livemove_done", "0")) >= 1 and f.get("livemove_missing") == "0",
                  "2 mod on: a live move was applied by the game thread (done=%s missing=%s)" % (f.get("livemove_done"), f.get("livemove_missing")))
            check(after is not None and after != before and need is not None and (after >> 20) >= need,
                  "2 the game's position word now has the stand-in's size (%s -> %s)" % (
                      "%08x" % before if before is not None else "?", "%08x" % after if after is not None else "?"))

            step("trainer veh " + vid, 8)
            g.send("trainer eject")
            time.sleep(2)
            r = g.send("trainer modreload " + vid)
            print("     modreload: " + r[:160], flush=True)
            check(r.startswith("ok"), "3 trainer modreload %s (the game loads the stand-in)" % vid)
            time.sleep(8)
            step("moddraw", 0, "3_reloaded")
            _, tris = guest_of(g.send("carlogic dump " + car))
            check(faces is not None and tris == int(faces.group(3)),
                  "3 the game read the whole stand-in: its collision has the served faces (guest %s, host %s)" % (tris, faces.group(3) if faces else "?"))
            models = g.send("moddraw models")
            held = re.findall(r"held:%s\((\w+)\)" % re.escape(car), models)
            pc = len(re.findall(r";; %s \(" % re.escape(car), models))
            check(pc >= 1 and not held, "3 drawn as the PC model, no hold (pc=%d held=%s)" % (pc, held))
    finally:
        if not a.keep:
            shutil.rmtree(work, ignore_errors=True)
        else:
            print("scratch: " + work)
    if check.fails:
        sys.exit("FAILED: %d" % len(check.fails))
    print("all ok")


if __name__ == "__main__":
    main()
