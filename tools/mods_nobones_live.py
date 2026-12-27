#!/usr/bin/env python3
"""Hidden-run check of a map mod that calls a still object an animated one (docs/MODS_MAPS.md "Animated objects without a moving
part"). Makes a mod of your own disc's MULTIOBJ.IDE with the airport's radar as `anim` (as Proper Fixes has it), whose model on the disc has a
single frame, flies to the airport and away again a few times with the game's heap checked every frame. No mod content is used.

    python3 tools/mods_nobones_live.py --exe build/sa --iso DISC.iso --data DATA_DIR [--limit 90] [--port 48334]
    ... --no-guard     the same with SA_ANIM_NOBONES=0: passes when the heap breaks (the fault is reproduced)
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
import sa_disc  # noqa: E402
from mods_txdfile_live import made_up_mod  # noqa: E402

AIRPORT, AWAY = (1690.0, -2340.0, 14.0), (2495.0, -1667.0, 14.0)
ROUNDS = 20  # one radar in four lies so that the bits land in the next block


def radar_as_anim(iso):
    """the disc's MULTIOBJ.IDE, its line of the radar moved to a section `anim`"""
    image = sa_disc.IsoImage(iso)
    lines = image.read_file(image.find("DATA/MAPS/GENERIC/MULTIOBJ.IDE")).decode("latin1").splitlines()
    return "\n".join([x for x in lines if "ap_radar1_01" not in x] + ["anim", "1682, ap_radar1_01, ap_misc1bit, las, 299, 4", "end", ""])


def main():
    check = gamectl.Checks()
    os.environ["SA_HEAPCHECK"] = "1"
    a, g = made_up_mod(__doc__, 48334, "mods_nobones_", "SA_ANIM_NOBONES", "Radar that turns", lambda iso: {"multiobj.ide": radar_as_anim(iso)})
    with g:
        g.start()
        player = g.wait(600.0) and g.wait_player(a.limit)

        def log(word):
            with open(g.log_path, errors="replace") as f:
                return [line.strip() for line in f if word in line]

        for i in range(ROUNDS):
            for at in (AIRPORT, AWAY):
                if not log("bad size"):
                    g.send("trainer tp %g %g %g 0" % at, 60.0)
                    time.sleep(2.5)
        bad, told, walks = log("bad size"), log("has no moving part"), log("[sa-heap] ok")
        print("player=%s, heap walks told %d, broken: %s\n%s" % (player, len(walks), bad[:1], "\n".join(told)), flush=True)
        check(player and len(walks) > 5, "the game ran with its heap checked")
        if a.no_guard:
            check(bool(bad), "without the guard the heap breaks (the fault is reproduced)")
        else:
            check(any("model 1682 " in t for t in told), "the radar was made without a moving part, and the log names it")
            check(not bad, "the game's heap is whole")
    sys.exit(bool(check.fails))


if __name__ == "__main__":
    main()
