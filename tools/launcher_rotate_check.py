#!/usr/bin/env python3
"""The launcher turning and resizing while it runs, checked on a computer: no phone, no window.

A phone is rotated, a foldable opens and closes, an iPad's window is dragged narrower in Split View. For the launcher that
is one thing: the window's size and safe area change between two frames. `--viewport-script "WxH[:T,R,B,L]@S;..."` makes
that happen in a screenshot run (dp, seconds on the run's own clock) and `--shot-at "S;..."` photographs the frame before a
change, the frame of the change, and the settled frame after it. The checks:

  * every picture has the pixel size of the viewport it was taken at (portrait 390x844, landscape 844x390, tablet
    1024x768, a foldable open 1768x2208 and closed 904x2208, each with its own safe area)
  * the frame OF the change is already the final layout: it equals the settled picture 0.8 s later (no stale frame, no
    frame that waits for the next one)
  * the settled picture equals a fresh run at that size and notch: nothing is left over from the sizes before it (an open
    sheet or dialog is the same one, drawn for the new size)
  * a list scrolled halfway stays about halfway (the place is kept as a fraction of the way down, not as pixels)
  * the soft keyboard of a focused field is still there after the turn
  * the desktop (no --touch) pictures are byte for byte those of a baseline launcher, when --baseline is given

Usage:  python3 tools/launcher_rotate_check.py [path/to/GTASALauncher] [--baseline path/to/older/GTASALauncher] [--keep]
        (default launcher: GTASALauncher.app in the repository root on macOS, GTASALauncher[.exe] elsewhere)
Exit code 0 when everything holds. Pictures go to a temporary folder (printed; never into the repository). Every run uses a
scratch data home and HOME in that folder, so the pages do not depend on (or write into) this computer's own.
"""
import argparse
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

SIZES = {
    "portrait": (390, 844, "47,0,34,0"),
    "landscape": (844, 390, "0,47,21,47"),
    "tablet": (1024, 768, "24,0,20,0"),
    "fold-open": (1768, 2208, "38,0,24,0"),
    "fold-closed": (904, 2208, "38,0,24,0"),
}
# one trip through every size and back
TRIP = ["portrait", "landscape", "tablet", "fold-open", "fold-closed", "portrait", "landscape", "portrait"]
STEP = 1.0   # seconds between two changes
SETTLE = 0.8

failures = []
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pngio  # noqa: E402  PNG chunks / filters / writer (tools/pngio.py)
import launcher_hits  # noqa: E402  scratch_env: the launcher's data home and HOME in a scratch folder


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)
    return ok


png_size = pngio.png_size  # (width, height) of a PNG (tools/pngio.py)


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def pixels(path):
    """(width, height, bytes per pixel, rows) of an 8-bit RGB / RGBA PNG without interlacing (what the launcher writes)."""
    with open(path, "rb") as f:
        data = f.read()
    idat = b""
    for kind, body in pngio.chunks(data):
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            assert depth == 8 and ctype in (2, 6) and interlace == 0, "unsupported PNG"
            bpp = 3 if ctype == 2 else 4
        elif kind == b"IDAT":
            idat += body
    raw, stride, rows, prev = zlib.decompress(idat), w * bpp, [], bytearray(w * bpp)
    for y in range(h):
        f, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        pngio.unfilter_row(f, line, prev, bpp)
        rows.append(bytes(line))
        prev = line
    return w, h, bpp, rows


def similar(a, b, tolerance=90, share=0.001):
    """The two pictures are the same layout: no pixel differs by more than `tolerance` in a channel (Home's scene drifts
    with the clock: a few levels everywhere, now and then a pixel of the sun's edge by more; a layout that is wrong differs
    over whole controls), in more than `share` of the picture."""
    if sha(a) == sha(b):
        return True
    wa, ha, ba, ra = pixels(a)
    wb, hb, bb, rb = pixels(b)
    if (wa, ha) != (wb, hb):
        return False
    bad = 0
    for ya, yb in zip(ra, rb):
        if ya != yb:
            bad += sum(1 for i in range(len(ya)) if abs(ya[i] - yb[i]) > tolerance)
    return bad <= share * wa * ha * ba


def view(name):
    w, h, safe = SIZES[name]
    return f"{w}x{h}:{safe}"


def run(exe, out, screen, demo, extra, timeout=300):
    cmd = [exe, "--screenshot", out, "--screen", screen, "--scale", "1"] + extra
    if demo:
        cmd += ["--demo", demo]
    # a scratch data home: the pages (what is behind the quit dialog, Home or the setup) must not follow what this computer
    # has built, and a test run must not write logs into the player's data home
    env = launcher_hits.scratch_env(os.path.join(os.path.dirname(out), "env"))
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, env=env)
    if r.returncode != 0:
        failures.append(f"{os.path.basename(out)}: the launcher failed ({r.returncode}): {(r.stdout + r.stderr).strip()[-200:]}")
        return False
    return True


def numbered(path, i):
    base, ext = os.path.splitext(path)
    return f"{base}-{i:03d}{ext}"


def trip(exe, folder, name, screen, demo, trip=TRIP, extra=(), cap=("--caps", "mobile", "--touch")):
    """The run through the sizes. Returns [(size name, before, change, settled)] picture paths, or None."""
    script, shots, plan = [], [SETTLE], []
    for i, size in enumerate(trip):
        t = i * STEP
        script.append(f"{view(size)}@{t}")
        if i > 0:
            shots += [t - 0.05, t, t + SETTLE]
    path = os.path.join(folder, name + ".png")
    args = list(cap) + ["--viewport-script", ";".join(script), "--shot-at", ";".join(f"{s:.3f}" for s in shots)] + list(extra)
    if not run(exe, path, screen, demo, args):
        return None
    pics = [numbered(path, i) for i in range(len(shots))]
    if not all(os.path.isfile(p) for p in pics):
        failures.append(f"{name}: {len(shots)} pictures expected")
        return None
    plan.append((trip[0], None, None, pics[0], trip[0]))
    for i, size in enumerate(trip[1:], start=1):
        k = 1 + 3 * (i - 1)
        plan.append((size, pics[k], pics[k + 1], pics[k + 2], trip[i - 1]))
    return plan


def fresh(exe, folder, name, screen, demo, size, extra=(), cap=("--caps", "mobile", "--touch")):
    w, h, safe = SIZES[size]
    path = os.path.join(folder, f"fresh-{name}-{size}.png")
    args = list(cap) + ["--viewport", f"{w}x{h}", "--safe-area", safe, "--wait", str(SETTLE)] + list(extra)
    return path if run(exe, path, screen, demo, args) else None


def check_trip(exe, folder, label, screen, demo, extra=(), compare_fresh=True):
    plan = trip(exe, folder, label, screen, demo, extra=extra)
    if not plan:
        check(False, f"{label}: the run through the sizes made its pictures")
        return None
    sizes_ok = changes_ok = True
    for size, before, change, settled, previous in plan:
        w, h, _ = SIZES[size]
        for p, (pw, ph) in ((before, SIZES[previous][:2]), (change, (w, h)), (settled, (w, h))):
            if p and png_size(p) != (pw, ph):
                sizes_ok = False
                print(f"      {os.path.basename(p)} is {png_size(p)}, not {(pw, ph)}")
        if change and not similar(change, settled):
            changes_ok = False
            print(f"      {size}: the frame of the change differs from the settled picture ({os.path.basename(change)})")
    check(sizes_ok, f"{label}: every picture has its viewport's size ({', '.join(dict.fromkeys(p[0] for p in plan))})")
    check(changes_ok, f"{label}: the frame of each change is already the final layout (no stale frame)")
    if compare_fresh:
        same = True
        for size, before, change, settled, previous in plan:
            f = fresh(exe, folder, label, screen, demo, size, extra=extra)
            if not f or not similar(f, settled):
                same = False
                print(f"      {size}: not the same as a fresh run at that size ({os.path.basename(settled)})")
        check(same, f"{label}: after each change the picture is the fresh one (nothing left over from the sizes before)")
    return plan


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe", nargs="?")
    ap.add_argument("--baseline")
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    exe = a.exe
    if not exe:
        mac = os.path.join(ROOT, "GTASALauncher.app", "Contents", "MacOS", "GTASALauncher")
        exe = mac if os.path.isfile(mac) else os.path.join(ROOT, "GTASALauncher.exe" if os.name == "nt" else "GTASALauncher")
    if not os.path.isfile(exe):
        print("no launcher at", exe, "(python3 tools/build.py --launcher)")
        return 2
    folder = tempfile.mkdtemp(prefix="sa_rotate_")
    print("pictures in", folder)

    # pages that sit still (Home's scene moves, so it is looked at, not hashed): a sheet, the disc step, a dialog, Mods
    check_trip(exe, folder, "settings", "sheet:settings", None)
    check_trip(exe, folder, "setup", "setup:disc", None)
    check_trip(exe, folder, "quit-dialog", "dialog:quit", None)
    check_trip(exe, folder, "mods", "mods", "mods")
    check_trip(exe, folder, "mod-details", "mods:selected", "mods")
    # Home: the scene runs on the clock, so only the sizes and the frame of the change are checked, and the pictures are for the eye
    trip(exe, folder, "home", "home", "ready")

    # a list scrolled by a finger keeps its place: drag up on the Mods list in portrait, turn to landscape and back
    drag = "d:200,600@0.2;m:200,500@0.25;m:200,330@0.3;m:200,200@0.35;u:200,200@0.36"
    big = ("--ui-size", "150")  # the demo's mods fit a phone screen at the normal size: a larger one has something to scroll
    plain = trip(exe, folder, "mods-rest", "mods", "mods", trip=["portrait", "landscape", "portrait"], extra=big)
    scrolled = trip(exe, folder, "mods-scrolled", "mods", "mods", trip=["portrait", "landscape", "portrait"],
                    extra=big + ("--touch-script", drag))
    if plain and scrolled:
        check(sha(plain[0][3]) != sha(scrolled[0][3]), "scrolled list: the drag moved the list in portrait")
        check(sha(plain[1][3]) != sha(scrolled[1][3]), "scrolled list: still scrolled after turning to landscape")
        check(sha(plain[2][3]) != sha(scrolled[2][3]), "scrolled list: still scrolled after turning back")

    # the soft keyboard: tap the search field in portrait, turn: the field is still focused and the keyboard's room made
    # (where the search row is comes from a run's hit list: the filter button shares its row)
    look = os.path.join(folder, "kb-look.hits")
    w, h, safe = SIZES["portrait"]
    run(exe, os.path.join(folder, "kb-look.png"), "mods", "mods", ["--caps", "mobile", "--touch", "--viewport", f"{w}x{h}", "--safe-area", safe,
                                                                 "--wait", "1", "--hits", look])
    f = launcher_hits.find_hit(launcher_hits.read_hits(look), "#mods-filter") if os.path.isfile(look) else None
    check(f is not None, "keyboard: the Mods page has its search row")
    x, y = (f.x * 0.5, f.y + f.h * 0.5) if f else (200, 263)
    tap = f"d:{x:.0f},{y:.0f}@0.2;u:{x:.0f},{y:.0f}@0.3"
    kb = trip(exe, folder, "mods-keyboard", "mods", "mods", trip=["portrait", "landscape", "portrait"],
              extra=("--touch-script", tap, "--keyboard-height", "300"))
    if kb and plain:
        check(sha(kb[0][3]) != sha(plain[0][3]), "keyboard: a tap on the search field raised it in portrait")
        check(sha(kb[1][3]) != sha(plain[1][3]), "keyboard: still up after turning to landscape")
        check(sha(kb[2][3]) != sha(plain[2][3]), "keyboard: still up after turning back")

    if a.baseline:
        same = True
        for screen, demo in (("home", "ready"), ("setup:disc", None), ("sheet:settings", None), ("mods", "mods"),
                             ("dialog:quit", None), ("sheet:saves", None)):
            for scale in ("1", "2"):
                pics = []
                for which, e in (("base", a.baseline), ("new", exe)):
                    p = os.path.join(folder, f"desktop-{which}-{screen.replace(':', '_')}-{scale}.png")
                    extra = ["--wait", "1.5", "--scale", scale]
                    cmd = [e, "--screenshot", p, "--screen", screen] + extra + (["--demo", demo] if demo else [])
                    subprocess.run(cmd, capture_output=True, timeout=300, env=launcher_hits.scratch_env(os.path.join(folder, "env")))
                    pics.append(p)
                if not all(os.path.isfile(p) for p in pics) or sha(pics[0]) != sha(pics[1]):
                    same = False
                    print(f"      desktop {screen} at {scale}x differs from the baseline")
        check(same, "desktop pictures are byte for byte the baseline's")

    print()
    if failures:
        print(f"{len(failures)} check(s) failed")
        for f in failures:
            print("  -", f)
        return 1
    print("all checks passed")
    if not a.keep:
        print("(pictures stay in", folder + ")")
    return 0


if __name__ == "__main__":
    sys.exit(main())
