#!/usr/bin/env python3
"""The Android adaptive icon, drawn from the launcher's own icon (launcher/make_icon.py), no extra art:

    python3 tools/android_icon.py RES [--art FILE.py]   (another game's icon: launcher/make_icon.py --art)
                                           writes RES/drawable-nodpi/ic_launcher_foreground.png (108 dp at xxxhdpi, the icon
                                           inside the 66 dp safe zone) and RES/values/ic_launcher_background.xml

The v26 XML lives in android/app/src/main/res. The disc also gets a generated v33 XML for themed icons.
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


def write(res):
    sys.path.insert(0, os.path.join(ROOT, "launcher"))
    import make_icon
    disc = not make_icon.ART and not make_icon.ICON_SOURCE
    size = 288 if disc else INNER  # 72 dp view, 49.5 dp disc inside the safe zone
    if disc:
        # Real transparency keeps the cutout when Android 13 tints the monochrome layer.
        mask = make_icon.render(size, pixels_only=True, shapes=make_icon.scene(mask=True))
        bg = make_icon.DISC_BACKGROUND.to_bytes(3, "big")
        px = bytearray(make_icon.DISC_MARK.to_bytes(3, "big") + b"\0") * (size * size)
        px[3::4] = mask[::4]
    else:
        px = make_icon.render(size, pixels_only=True)
        o = (size // 10 * size + size // 2) * 4
        bg = px[o:o + 3] if px[o + 3] else b"\x10\x14\x20"
    pad = (CANVAS - size) // 2
    out = bytearray(CANVAS * CANVAS * 4)
    for y in range(size):
        start = ((y + pad) * CANVAS + pad) * 4
        out[start:start + size * 4] = px[y * size * 4:(y + 1) * size * 4]
    folder = os.path.join(res, "drawable-nodpi")
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "ic_launcher_foreground.png"), "wb") as f:
        f.write(png(CANVAS, bytes(out)))
    os.makedirs(os.path.join(res, "values"), exist_ok=True)
    with open(os.path.join(res, "values", "ic_launcher_background.xml"), "w", encoding="utf-8", newline="\n") as f:
        f.write('<?xml version="1.0" encoding="utf-8"?>\n<resources>\n    <color name="ic_launcher_background">#%02x%02x%02x</color>\n</resources>\n'
                % tuple(bg))
    themed = os.path.join(res, "mipmap-anydpi-v33", "ic_launcher.xml")
    if disc:
        os.makedirs(os.path.dirname(themed), exist_ok=True)
        with open(themed, "w", encoding="utf-8", newline="\n") as f:
            f.write("""<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">
    <background android:drawable="@color/ic_launcher_background" />
    <foreground android:drawable="@drawable/ic_launcher_foreground" />
    <monochrome android:drawable="@drawable/ic_launcher_foreground" />
</adaptive-icon>
""")
    elif os.path.isfile(themed):
        os.remove(themed)  # a generated resource folder reused for different artwork


if __name__ == "__main__":
    if len(sys.argv) not in (2, 4):
        sys.exit(__doc__)
    write(sys.argv[1])
