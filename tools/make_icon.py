#!/usr/bin/env python3
"""Makes the app icon from the player's own disc, at build time. Nothing it writes is ever committed.

The game's save icon (DATA/ICONS/SAICON.ICN on the disc: a PS2 .ico, 65800 bytes, a 3D model plus a 128 x 128 ABGR1555
texture in the last 32768 bytes) is the box-art picture. This reads it from the player's ISO (or, failing that, from a
memory-card save that holds a copy), flips it upright and enlarges it to 1024 x 1024 with Lanczos. The source is only 128 px, so the result is soft; no detail is invented.

    python3 tools/make_icon.py [ISO]      writes build/icon/icon_1024.png (gitignored); ISO defaults to $SA_ISO, then
                                          build/iso/*.iso, then a save's saicon.icn. Exit 0 = written, 2 = no source
                                          (the build then keeps the neutral icon in launcher/make_icon.py), 3 = no Pillow.
    python3 tools/make_icon.py --clean    removes build/icon/

launcher/make_icon.py (the Mac and Linux launcher icon, the Android icons), tools/ios.py and tools/android.py use that
PNG when it exists and draw the neutral icon otherwise, so a clone without a disc still builds. Release packages
(`android.py build --release`, `build.py --launcher --bundle-source`) set SA_NEUTRAL_ICON=1: they never carry the disc's picture.
"""
import glob
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "build", "icon")
PNG = os.path.join(OUT, "icon_1024.png")
ICN_SIZE, TEX = 65800, 128 * 128 * 2
ICN_PATHS = ("DATA/ICONS/SAICON.ICN",)


def valid(icn):
    return len(icn) == ICN_SIZE and icn[:4] == b"\x00\x00\x01\x00"


def from_iso(iso):
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import sa_disc
    img = sa_disc.IsoImage(iso)
    for p in ICN_PATHS:
        rec = img.find(p)
        if rec:
            return img.read_file(rec)
    return None


def find_icn(iso):
    cands = [iso] if iso else [os.environ.get("SA_ISO")] + sorted(glob.glob(os.path.join(ROOT, "build", "iso", "*.iso")))
    for c in cands:
        if c and os.path.isfile(c):
            try:
                icn = from_iso(c)
            except (OSError, ValueError):
                icn = None
            if icn and valid(icn):
                return icn, c
    if not iso:  # a save made by the game on this machine holds the same file
        home = os.path.expanduser("~")
        for pat in (os.path.join(home, "Library", "Application Support", "GTASARecomp", "SA", "mc0", "*", "saicon.icn"),
                    os.path.join(ROOT, "mc0", "*", "saicon.icn")):
            for f in glob.glob(pat):
                with open(f, "rb") as fh:
                    icn = fh.read()
                if valid(icn):
                    return icn, f
    return None, None


def texture(icn):
    """The 128 x 128 picture as a Pillow RGB image, upright."""
    from PIL import Image
    raw = icn[-TEX:]
    px = struct.unpack("<%dH" % (128 * 128), raw)
    rgb = bytearray()
    for v in px:
        r, g, b = v & 31, (v >> 5) & 31, (v >> 10) & 31
        rgb += bytes(((r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2)))
    return Image.frombytes("RGB", (128, 128), bytes(rgb)).transpose(Image.FLIP_TOP_BOTTOM)


def make_icon_png(icn, out=PNG):
    from PIL import Image
    big = texture(icn).resize((1024, 1024), Image.LANCZOS)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    big.save(out, optimize=True)
    return out


def main(argv):
    if "--clean" in argv:
        import shutil
        shutil.rmtree(OUT, ignore_errors=True)
        return 0
    if os.environ.get("SA_NEUTRAL_ICON") == "1":  # a package to hand on: nothing from the disc in it
        import shutil
        shutil.rmtree(OUT, ignore_errors=True)
        print("[icon] release package: the neutral icon")
        return 2
    try:
        import PIL  # noqa: F401
    except ImportError:
        print("[icon] Pillow is not installed: keeping the neutral icon")
        return 3
    args = [a for a in argv if not a.startswith("-")]
    icn, src = find_icn(args[0] if args else None)
    if not icn:
        print("[icon] no disc or save icon found: keeping the neutral icon")
        return 2
    print("[icon] %s from %s" % (make_icon_png(icn), src))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
