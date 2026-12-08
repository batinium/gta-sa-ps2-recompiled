#!/usr/bin/env python3
"""The Android adaptive icon, drawn from the launcher's own icon (launcher/make_icon.py), no extra art:

    python3 tools/android_icon.py RES      writes RES/drawable-nodpi/ic_launcher_foreground.png (108 dp at xxxhdpi, the icon
                                           inside the 66 dp safe zone) and RES/values/ic_launcher_background.xml

The XML that ties them together (mipmap-anydpi-v26/ic_launcher.xml) is static, in android/app/src/main/res.
tools/android.py runs this before every APK build, next to make_icon.py --android (the plain PNGs for older launchers).
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CANVAS = 432  # 108 dp at xxxhdpi
INNER = 264   # 66 dp: what every launcher mask keeps


def png(size, rgba):
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import pngio  # the PNG writer (tools/pngio.py)
    rows = b"".join(b"\x00" + rgba[y * size * 4:(y + 1) * size * 4] for y in range(size))
    return pngio.encode(size, size, rows, colour=6)


def made_foreground(res):
    """The picture tools/make_icon.py made from the player's disc, as the adaptive foreground: the whole 108 dp canvas
    (launchers show its middle 72 dp), the background colour its edge. False when there is none."""
    src = os.path.join(ROOT, "build", "icon", "icon_1024.png")
    if not os.path.isfile(src):
        return False
    try:
        from PIL import Image
    except ImportError:
        return False
    folder = os.path.join(res, "drawable-nodpi")
    os.makedirs(folder, exist_ok=True)
    Image.open(src).convert("RGB").resize((CANVAS, CANVAS), Image.LANCZOS).save(os.path.join(folder, "ic_launcher_foreground.png"))
    os.makedirs(os.path.join(res, "values"), exist_ok=True)
    with open(os.path.join(res, "values", "ic_launcher_background.xml"), "w", encoding="utf-8", newline="\n") as f:
        f.write('<?xml version="1.0" encoding="utf-8"?>\n<resources>\n    <color name="ic_launcher_background">#101010</color>\n</resources>\n')
    return True


def write(res):
    if made_foreground(res):
        return
    sys.path.insert(0, os.path.join(ROOT, "launcher"))
    import make_icon
    px = make_icon.render(INNER, pixels_only=True)
    # the background: the icon's own edge colour, a little inside the rounded corner
    o = (INNER // 10 * INNER + INNER // 2) * 4
    bg = px[o:o + 3] if px[o + 3] else b"\x10\x14\x20"
    pad = (CANVAS - INNER) // 2
    out = bytearray(CANVAS * CANVAS * 4)
    for y in range(INNER):
        start = ((y + pad) * CANVAS + pad) * 4
        out[start:start + INNER * 4] = px[y * INNER * 4:(y + 1) * INNER * 4]
    folder = os.path.join(res, "drawable-nodpi")
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "ic_launcher_foreground.png"), "wb") as f:
        f.write(png(CANVAS, bytes(out)))
    os.makedirs(os.path.join(res, "values"), exist_ok=True)
    with open(os.path.join(res, "values", "ic_launcher_background.xml"), "w", encoding="utf-8", newline="\n") as f:
        f.write('<?xml version="1.0" encoding="utf-8"?>\n<resources>\n    <color name="ic_launcher_background">#%02x%02x%02x</color>\n</resources>\n'
                % tuple(bg))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    write(sys.argv[1])
