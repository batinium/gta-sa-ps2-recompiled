#!/usr/bin/env python3
"""Check local cover imports and fake HTTPS with synthetic images. --write-fixture PATH writes a preview PNG."""
import argparse
import base64
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless
import pngio

JPEG = base64.b64decode(
    "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAMCAgICAgMCAgIDAwMDBAYEBAQEBAgGBgUGCQgKCgkICQkKDA8MCgsOCwkJDRENDg8QEBEQCgwSExIQEw8QEBD/2wBDAQMDAwQDBAgEBAgQCwkLEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBD/wAARCAADAAIDAREAAhEBAxEB/8QAFAABAAAAAAAAAAAAAAAAAAAABv/EABQQAQAAAAAAAAAAAAAAAAAAAAD/xAAVAQEBAAAAAAAAAAAAAAAAAAAHCP/EABQRAQAAAAAAAAAAAAAAAAAAAAD/2gAMAwEAAhEDEQA/AAQqWG//2Q=="
)


def cover_fixture_bytes(width, height):
    # Original synthetic color bands, suitable for a local UI preview.
    rows = bytearray()
    colors = ((28, 52, 92), (42, 111, 125), (225, 155, 70), (179, 69, 67))
    for y in range(height):
        rows.append(0)
        for x in range(width):
            color = colors[min(3, (y * 4) // height)]
            rows.extend(min(255, c + (x * 18 // width)) for c in color)
    return pngio.encode(width, height, rows, colour=2)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--write-fixture", type=Path)
    ap.add_argument("--scratch", type=Path, help="parent directory for synthetic cover checks")
    args = ap.parse_args()
    if args.write_fixture:
        args.write_fixture.write_bytes(cover_fixture_bytes(128, 192))
        return 0
    with tempfile.TemporaryDirectory(prefix="covers-check-", dir=args.scratch.resolve() if args.scratch else None) as tmp:
        root = Path(tmp)
        (root / "cover.png").write_bytes(cover_fixture_bytes(768, 1152))
        (root / "cover.jpg").write_bytes(JPEG)
        (root / "broken.png").write_bytes(b"\x89PNG\r\n\x1a\ninvalid")
        (root / "oversized.png").write_bytes(b"\x89PNG\r\n\x1a\n" + b"x" * (8 << 20))
        # The header alone is sufficient for the decoder's pixel-budget check.
        header = struct.pack(">IIBBBBB", 8192, 8192, 8, 2, 0, 0, 0)
        (root / "huge-dim.png").write_bytes(b"\x89PNG\r\n\x1a\n" + pngio.png_chunk(b"IHDR", header) + pngio.png_chunk(b"IDAT", b"x") + pngio.png_chunk(b"IEND", b""))
        (root / "animated.gif").write_bytes(b"GIF89a")
        exe = headless.build_test("library_covers_check", ["tests/library/library_covers_check.cpp",
                                  "launcher/model/library_covers.cpp", "launcher/model/image_decode.cpp",
                                  "src/util/https.cpp", "src/util/spawn.cpp"],
                                  includes=["launcher"], out_dir=tmp, flags=("-std=c++20", "-O1", "-Wall", "-pthread"))
        for home, modes in (("home", ("import", "reload")), ("https-home", ("fetch", "fetch-reload")),
                            ("auto-home", ("automatic", "automatic-reload"))):
            env = dict(os.environ, SA_HOME_DEFAULT=str(root / home))
            for mode in modes:
                result = subprocess.call([exe, tmp, mode], env=env, timeout=30)
                if result:
                    return result
    return 0


if __name__ == "__main__":
    sys.exit(main())
