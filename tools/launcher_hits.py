#!/usr/bin/env python3
"""Where the launcher drew its widgets, for a finger script that taps a button by its label (not by a coordinate that moves
whenever the page above it changes).

`GTASALauncher --screenshot F.png ... --hits FILE` writes one line per widget of the pictured frame (launcher/ui ui::frameHits):
`path<TAB>label<TAB>x y w h<TAB>on`, in dp, the visible part only; path = the pushId labels, label = the widget's id label
("Remove", "#on", "Play#0" for an indexed id); on = it takes input in that frame.

    import launcher_hits as lh
    hits = lh.read_hits(file)
    h = lh.find_hit(hits, "Install all")        # the first enabled widget with that label (the text before "##")
    script = lh.tap(*lh.center(h), 0.6)        # "d:X,Y@T;u:X,Y@T+0.1" for --touch-script
    lh.drag_script((195, 600), (195, 250), 0.3)  # a slow finger drag (scrolls a list)
    lh.hits_overlap(a, b)                       # two widgets drawn over each other (a layout check)

Also a scratch environment for a launcher run (`scratch_env`): the data home, HOME and the default place in a scratch folder,
so a check never reads or writes the player's own launcher.ini, data home or mods.
"""
import collections
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

Hit = collections.namedtuple("Hit", "path label x y w h on")


def launcher_exe(argv=None):
    """The launcher a check runs: its first argument that is not a switch, else GTASALauncher.app in the repository root
    (macOS), else GTASALauncher[.exe] there (the path even when it is not built: the caller says so)."""
    args = [a for a in (sys.argv if argv is None else argv)[1:] if not a.startswith("--")]
    if args:
        return args[0]
    mac = os.path.join(ROOT, "GTASALauncher.app", "Contents", "MacOS", "GTASALauncher")
    return mac if os.path.isfile(mac) else os.path.join(ROOT, "GTASALauncher.exe" if os.name == "nt" else "GTASALauncher")


def pop_option(args, name):
    """`name VALUE` taken out of the argument list `args` (changed in place): VALUE, or None when `name` is not there.
    The launcher checks' hand-parsed options (--keep DIR, --same-as DIR) before the launcher path argument."""
    if name not in args:
        return None
    i = args.index(name)
    value = args[i + 1]
    del args[i:i + 2]
    return value


def read_hits(path):
    """The widgets of a --hits file, in draw order (the later one is on top)."""
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            parts = line.rstrip("\n").split("\t")
            if len(parts) != 4:
                continue
            x, y, w, h = (float(v) for v in parts[2].split())
            out.append(Hit(parts[0], parts[1], x, y, w, h, parts[3] == "1"))
    return out


def shown(label):
    """The part of an id label a widget shows (before "##")."""
    return label.split("##", 1)[0]


def find_all(hits, label, path=None, enabled=True):
    """Every widget whose shown label is `label` (or `label#N`, an indexed id), optionally under a path that contains `path`."""
    found = []
    for h in hits:
        s = shown(h.label)
        if s != label and not (s.startswith(label + "#") and s[len(label) + 1:].isdigit()):
            continue
        if path is not None and path not in h.path:
            continue
        if enabled and not h.on:
            continue
        found.append(h)
    return found


def find_hit(hits, label, path=None, nth=0, enabled=True):
    """The nth such widget (draw order), None when there is none."""
    found = find_all(hits, label, path, enabled)
    return found[nth] if len(found) > nth else None


def center(h):
    return round(h.x + h.w / 2), round(h.y + h.h / 2)


# two widgets' boxes share some area (touching edges do not count)
def hits_overlap(a, b):
    return a.x < b.x + b.w and b.x < a.x + a.w and a.y < b.y + b.h and b.y < a.y + a.h


def tap(x, y, t, hover=False):
    """A finger down at (x, y) at second t and up 0.1 s later (--touch-script). hover: a mouse click instead, the pointer
    moved there 0.1 s before (a desktop widget takes a press only once it is under the pointer: ui::interact's hot is the
    previous frame's)."""
    move = f"m:{x},{y}@{t - 0.1:g};" if hover else ""
    return f"{move}d:{x},{y}@{t:g};u:{x},{y}@{t + 0.1:g}"


def drag_script(start, end, t, seconds=0.6, steps=6):
    """A slow drag from start to end beginning at second t (slow: the list follows the finger, no fling)."""
    (x0, y0), (x1, y1) = start, end
    parts = [f"d:{x0},{y0}@{t:g}"]
    for i in range(1, steps + 1):
        k = i / steps
        parts.append(f"m:{round(x0 + (x1 - x0) * k)},{round(y0 + (y1 - y0) * k)}@{t + seconds * k:g}")
    parts.append(f"u:{x1},{y1}@{t + seconds + 0.3:g}")
    return ";".join(parts)


def join(*scripts):
    return ";".join(s for s in scripts if s)


def scratch_env(scratch, **extra):
    """os.environ with the launcher's data home, HOME and default place inside `scratch` (made here)."""
    home, fakehome, default = (os.path.join(scratch, n) for n in ("home", "fakehome", "default-home"))
    for d in (home, fakehome, default):
        os.makedirs(d, exist_ok=True)
    marker = os.path.join(home, "sa-home.json")
    if not os.path.isfile(marker):
        with open(marker, "w") as f:
            f.write("{}")
    env = dict(os.environ, SA_HOME=home, SA_HOME_DEFAULT=default, HOME=fakehome, USERPROFILE=fakehome,
               LOCALAPPDATA=os.path.join(fakehome, "AppData", "Local"), XDG_DATA_HOME=os.path.join(fakehome, ".local", "share"),
               SA_UPDATE_CHECK="0", SA_LANG="en")
    for k in ("SA_BUILD_DIR", "SA_DATA_DIR", "SA_MODS_META"):
        env.pop(k, None)
    env.update(extra)
    return env
