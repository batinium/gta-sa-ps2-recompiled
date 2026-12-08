#!/usr/bin/env python3
"""List the model ids the disc's IDE files leave free (ids 0..15079 are the PS2 game's model slots).

    python tools/sa_free_ids.py <iso>

Reads every DATA/**/*.IDE of the user's own disc image (objs, tobj, anim, cars, peds, weap, hier) and prints the used
count and the free runs, longest first. A mod that adds a model with an IDE line picks its ids from these runs.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sa_disc  # noqa: E402

SECTIONS = {"objs", "tobj", "anim", "cars", "peds", "weap", "hier"}
SLOTS = 15080


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    iso = sa_disc.IsoImage(argv[1])
    used = set()
    for entry in iso.walk():
        path = entry[0] if isinstance(entry, tuple) else entry
        if not path.upper().endswith(".IDE"):
            continue
        section = None
        for line in iso.read_file(iso.find(path)).decode("latin1").replace("\r", "").split("\n"):
            line = line.split("#")[0].strip()
            if not line:
                continue
            if line.lower() == "end":
                section = None
            elif line.lower() in SECTIONS or line.lower() in ("2dfx", "path", "txdp", "tdfx"):
                section = line.lower()
            elif section in SECTIONS:
                head = line.split(",")[0].strip()
                if head.lstrip("-").isdigit():
                    used.add(int(head))
    runs, start = [], None
    for i in range(SLOTS + 1):
        free = i < SLOTS and i not in used
        if free and start is None:
            start = i
        elif not free and start is not None:
            runs.append((i - start, start, i - 1))
            start = None
    print(f"{len(used)} ids used, max {max(used)}, {sum(r[0] for r in runs)} free below {SLOTS}")
    for n, a, b in sorted(runs, reverse=True)[:20]:
        print(f"  free {a}-{b} ({n})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
