#!/usr/bin/env python3
"""The launcher's Media page (screenshots F8, camera photos, videos F12, bug captures F9) and Home's gallery tile, checked headless: no window, no game, made-up files.

A scratch data home gets generated pictures (a gradient PNG), a tiny MP4 with a movie header (length 12.5 s), a bug capture
folder (frames, state.txt) and a folder outside the three. `GTASALauncher --media-test` must:

  * list the items of the four folders (kind, size, frames, video length) and nothing else; photos from SA_PHOTO_DIR too
  * delete one of each kind (--media-delete) and refuse a path outside the four folders (it stays)
and the page must draw (hidden screenshots) at 1100x800 and 420x1500, in its states (list, details, delete asked, videos only,
photos only, empty), the states differing from each other, and not at all (the Media tab is absent) with `--caps mobile --touch`.
Home must show the gallery tile with pictures (differs from Home with none) at 1100x800, and the same Home twice must be the
same picture (the tile's thumbnails are read synchronously in a screenshot run; compared on the tile's picture, as the
scene behind it moves).

Thumbnails (docs/LAUNCHER.md "Media", launcher/model/thumbs.*), read on the worker thread as in the app (--async-thumbs), in a
home of 16 made-up pictures with detail, at 1100x800 with a finger scrolling the list (--touch-script):
  * the thumbnails are real reductions, not a coarse mosaic (a row of the thumbnail changes colour far more than 32 times)
  * after scrolling down the rows that came into view have their thumbnails (the old on-screen test lost them after a scroll)
  * after scrolling down and back up the page is the very picture it was before, and nothing was read twice (the cache kept them)
  * Home's gallery tile and the Media page share thumbnails (Home, then Media: no more reads than Media alone)
  * the cache is bounded (230 pictures: at most 200 stay, the forgotten ones are read again, the rest are not)

Thumbnails are drawn as images (render::image(), the picture's RGB planes in the glyph atlas), not as the old gradient strips:
on a busy picture with no preferred direction (rings under per-pixel noise, like a game frame's textures) the thumbnail must
change as much down a column as along a row (the strips smeared along rows and stepped between them: streaks), at 1x and 2x;
SA_LAUNCHER_THUMB_IMAGE=0 still draws the old strips (and they show the streaks).

Usage:  python3 tools/launcher_media_check.py [path/to/GTASALauncher] [--keep DIR]
Exit code 0 when everything holds. Nothing is installed, nothing is uploaded, no window opens.
"""
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
failures = []
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pngio  # noqa: E402  PNG chunks / filters / writer (tools/pngio.py)
import filehash  # noqa: E402  hex SHA-256 of a file (tools/filehash.py)
import launcher_hits  # noqa: E402  pop_option: --keep DIR


def ok(t):
    print("[ok]   " + t)


def fail(t):
    print("[FAIL] " + t)
    failures.append(t)


def write_png_rows(path, w, h, rows):
    """rows: the picture's scanlines, each with its filter byte (0) in front."""
    with open(path, "wb") as f:
        f.write(pngio.encode(w, h, rows, colour=2, level=-1))


def png(path, w=320, h=180, shade=0):
    write_png_rows(path, w, h, b"".join(b"\0" + bytes(((x * 255 // w + shade) & 255, (y * 255 // h) & 255, 90) [i % 3] for x in range(w) for i in range(3)) for y in range(h)))


def scene_png(path, w=640, h=360, seed=0):
    """A made-up picture with detail (sky gradient, a sun, tower blocks with lit windows, a dashed road, thin diagonal lines):
    what a thumbnail must keep readable. Nothing from the game."""
    rows = bytearray()
    blocks = [((seed * 37 + i * 83) % (w - 60), 40 + ((seed * 11 + i * 29) % 110), 30 + (i * 17 + seed) % 40) for i in range(7)]
    sx, sy = (seed * 97) % w, 40 + (seed * 13) % 60
    horizon = int(h * 0.7)
    for y in range(h):
        rows.append(0)
        for x in range(w):
            if y > horizon:  # road with a dashed centre line
                r, g, b = 60, 62, 70
                if abs(y - (horizon + (h - horizon) // 2)) < 2 and (x // 24) % 2 == 0:
                    r, g, b = 240, 220, 80
            else:  # sky, sun, towers
                t = y / horizon
                r, g, b = int(40 + 180 * t), int(90 + 110 * t), int(200 - 60 * t)
                if (x - sx) ** 2 + (y - sy) ** 2 < 24 * 24:
                    r, g, b = 255, 235, 150
                for bx, bh, bw in blocks:
                    top = horizon - bh * 2
                    if bx <= x < bx + bw and y >= top:
                        r, g, b = 30 + bx % 30, 32, 48
                        if (x - bx) % 8 in (2, 3, 4) and (y - top) % 10 in (3, 4, 5, 6):
                            r, g, b = 250, 210, 90
                if (x + y * 2 + seed * 7) % 160 < 3:
                    r, g, b = 255, 255, 255
            rows += bytes((r & 255, g & 255, b & 255))
    write_png_rows(path, w, h, bytes(rows))


def mp4(path, seconds=12.5):
    ftyp = struct.pack(">I4s4sI4s4s", 24, b"ftyp", b"isom", 512, b"isom", b"mp41")
    mvhd = struct.pack(">I4sBBBBIIII", 108, b"mvhd", 0, 0, 0, 0, 0, 0, 1000, int(seconds * 1000)) + b"\0" * 80
    moov = struct.pack(">I4s", 8 + len(mvhd), b"moov") + mvhd
    with open(path, "wb") as f:
        f.write(ftyp + struct.pack(">I4s", 16, b"free") + b"\0" * 8 + moov)


def run(launcher, args, env):
    return subprocess.run([launcher] + args, capture_output=True, text=True, env=env, timeout=120)


def read_rgba(path):
    """A screenshot of the launcher (--screenshot: RGBA8, filter 0 rows) as (width, height, rows of bytes)."""
    data = open(path, "rb").read()
    idat, w, h = b"", 0, 0
    for kind, body in pngio.chunks(data):
        if kind == b"IHDR":
            w, h = struct.unpack(">II", body[:8])
        elif kind == b"IDAT":
            idat += body
    raw = zlib.decompress(idat)
    stride = w * 4 + 1
    return w, h, [raw[y * stride + 1:(y + 1) * stride] for y in range(h)]


def textured_rows(path, x0=80, x1=240, y0=100, y1=740):
    """(rows of the thumbnail column with at least 12 different colours, the most colour changes along one such row)."""
    w, h, rows = read_rgba(path)
    count, most = 0, 0
    for y in range(y0, min(y1, h)):
        px = [rows[y][x * 4:x * 4 + 3] for x in range(x0, min(x1, w))]
        if len(set(px)) >= 12:
            count += 1
            most = max(most, sum(1 for a, b in zip(px, px[1:]) if a != b))
    return count, most


def region_digest(path, x0, y0, x1, y1):
    w, h, rows = read_rgba(path)
    return hashlib.sha256(b"".join(rows[y][x0 * 4:x1 * 4] for y in range(y0, y1))).hexdigest()


def busy_png(path, w=640, h=360):
    """Rings about the centre under per-pixel noise: the same detail in every direction, too busy for the old strip budget."""
    rows = bytearray()
    seed = 12345
    for y in range(h):
        rows.append(0)
        for x in range(w):
            d = ((x - w / 2) ** 2 + (y - h / 2) ** 2) ** 0.5
            v = 128 + int(80 * (1 if int(d / 14) % 2 else -1))
            seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
            n = (seed >> 16) % 61 - 30
            rows += bytes((max(0, min(255, v + n)), max(0, min(255, v // 2 + 40 + n)), max(0, min(255, 220 - v // 2 + n))))
    write_png_rows(path, w, h, bytes(rows))


def streaks(path, scale):
    """(mean luminance step down a column / along a row) inside the thumbnail, or None: about 1 for a faithful picture of
    busy_png, well above for strips (smooth along a row, steps between rows)."""
    w, h, rows = read_rgba(path)
    x0, x1 = int(80 * scale), int(240 * scale)
    textured = [y for y in range(h) if len(set(rows[y][x * 4:x * 4 + 3] for x in range(x0, x1))) >= 24]
    if len(textured) < 40 * scale:
        return None
    y0, y1 = textured[0] + int(6 * scale), textured[-1] - int(6 * scale)
    lum = [[rows[y][x * 4] * 2 + rows[y][x * 4 + 1] * 5 + rows[y][x * 4 + 2] for x in range(x0, x1)] for y in range(y0, y1)]
    down = sum(abs(lum[y + 1][x] - lum[y][x]) for y in range(len(lum) - 1) for x in range(len(lum[0])))
    across = sum(abs(r[x + 1] - r[x]) for r in lum for x in range(len(r) - 1))
    return (down / ((len(lum) - 1) * len(lum[0]))) / max(across / (len(lum) * (len(lum[0]) - 1)), 1e-6)


def image_check(launcher, env, work):
    home = os.path.join(work, "image_home")
    os.makedirs(os.path.join(home, "screenshots"), exist_ok=True)
    open(os.path.join(home, "sa-home.json"), "w").write("{}")
    busy_png(os.path.join(home, "screenshots", "sa_2026-11-28_12-00-00.png"))
    e = dict(env, SA_HOME=home)
    got = {}
    for name, scale, extra in (("image_1x", 1, {}), ("image_2x", 2, {}), ("strips_2x", 2, {"SA_LAUNCHER_THUMB_IMAGE": "0"})):
        out = os.path.join(work, name + ".png")
        run(launcher, ["--screenshot", out, "--screen", "sheet:media", "--size", "1100x800", "--scale", str(scale)], dict(e, **extra))
        got[name] = streaks(out, scale) if os.path.exists(out) else None
    for name in ("image_1x", "image_2x"):
        r = got[name]
        if r is not None and 0.8 <= r <= 1.2:
            ok("%s: the thumbnail is a picture, no streaks (column / row change %.2f, the source's is about 1)" % (name, r))
        else:
            fail("%s: thumbnail streaky or missing (column / row change %r)" % (name, r))
    r = got["strips_2x"]
    if r is not None and got["image_2x"] is not None and r > got["image_2x"] + 0.15:
        ok("SA_LAUNCHER_THUMB_IMAGE=0 draws the old strips (column / row change %.2f: the streaks the image path removes)" % r)
    else:
        fail("SA_LAUNCHER_THUMB_IMAGE=0: %r (image %r)" % (r, got["image_2x"]))


def thumbs_line(out):
    for l in out.splitlines():
        if l.startswith("thumbs: "):
            return dict(kv.split("=") for kv in l[8:].split())
    return {}


def thumbs_check(launcher, env, work):
    home = os.path.join(work, "thumb_home")
    os.makedirs(os.path.join(home, "screenshots"), exist_ok=True)
    open(os.path.join(home, "sa-home.json"), "w").write("{}")
    for i in range(16):
        scene_png(os.path.join(home, "screenshots", "sa_2026-11-28_10-00-%02d.png" % i), 640, 360, i)
    e = dict(env, SA_HOME=home)
    base = ["--screen", "sheet:media", "--size", "1100x800", "--touch", "--async-thumbs", "--state"]
    down = "d:600,700@2;m:600,500@2.1;m:600,300@2.2;m:600,100@2.3;m:600,-100@2.4;u:600,-100@2.5"
    up = "".join(";d:600,150@%d.0;m:600,300@%d.1;m:600,500@%d.2;m:600,700@%d.3;u:600,780@%d.4" % ((6 + i,) * 5) for i in range(8))
    shots = {}
    # top and back are shot at the same moment: the dim scene behind the sheet moves with the screenshot clock
    for name, extra in (("top", ["--wait", "16"]), ("scrolled", ["--wait", "6", "--touch-script", down]),
                        ("back", ["--wait", "16", "--touch-script", down + up])):
        out = os.path.join(work, "thumbs_%s.png" % name)
        r = run(launcher, ["--screenshot", out] + base + extra, e)
        shots[name] = (digest(out), textured_rows(out) if os.path.exists(out) else (0, 0), thumbs_line(r.stdout))
    rows, most = shots["top"][1]
    if rows >= 150 and most >= 80:
        ok("thumbnails are fine reductions (%d textured rows, up to %d colour changes along a row; the old 32 x 18 mosaic: at most 32)" % (rows, most))
    else:
        fail("thumbnails look coarse or missing at the top: %r" % (shots["top"][1],))
    if shots["scrolled"][1][0] >= 150 and shots["scrolled"][0] != shots["top"][0]:
        ok("after scrolling down the rows now in view have their thumbnails (%d textured rows)" % shots["scrolled"][1][0])
    else:
        fail("scrolled down: thumbnails missing %r" % (shots["scrolled"][1],))
    t = shots["back"][2]
    if shots["back"][0] == shots["top"][0] and t and int(t["reads"]) <= int(t["entries"]):
        ok("down and back up gives the very same picture, and no thumbnail was read twice (%s reads, %s cached)" % (t["reads"], t["entries"]))
    else:
        fail("down and up: same picture %s, thumbs %r" % (shots["back"][0] == shots["top"][0], t))

    # Home's gallery tile and the Media page share the cache: Home first, then the Media page, reads no more than Media alone
    media_only = shots["top"][2]
    out = os.path.join(work, "thumbs_home_media.png")
    r = run(launcher, ["--screenshot", out, "--screen", "home", "--demo", "ready", "--then", "sheet:media", "--at", "3", "--size", "1100x800", "--touch",
                       "--async-thumbs", "--state", "--wait", "9"], e)
    t = thumbs_line(r.stdout)
    # the tile reads its first picture and the next one; the page's rows start with the same two
    if t and media_only and int(t["reads"]) == int(media_only["reads"]):
        ok("Home's gallery tile and the Media page share the cache (%s reads for both, as for the page alone)" % t["reads"])
    else:
        fail("home then media: %r, media alone %r" % (t, media_only))

    # the bound
    big = os.path.join(work, "thumb_big")
    os.makedirs(os.path.join(big, "screenshots"), exist_ok=True)
    open(os.path.join(big, "sa-home.json"), "w").write("{}")
    for i in range(230):
        png(os.path.join(big, "screenshots", "sa_2026-11-28_11-%02d-%02d.png" % (i // 60, i % 60)), 64, 36, i)
    r = run(launcher, ["--media-test", "--media-thumbs"], dict(env, SA_HOME=big))
    t = thumbs_line(r.stdout)
    if t and int(t["asked"]) == 460 and int(t["entries"]) <= 200 and int(t["evicted"]) >= 30 and int(t["second_pass_reads"]) == 30 and int(t["hits"]) == 200:
        ok("the cache holds at most 200 thumbnails (evicted %s) and the oldest-asked-first pass finds 200 of them without reading" % t["evicted"])
    else:
        fail("cache bound: %r\n%s" % (t, r.stdout[-300:]))


def digest(p):
    return filehash.file_hash(p) if os.path.exists(p) else None


def main():
    args = sys.argv[1:]
    keep = launcher_hits.pop_option(args, "--keep")
    launcher = args[0] if args else os.path.join(ROOT, "GTASALauncher.app/Contents/MacOS/GTASALauncher")
    if not os.path.exists(launcher):
        print("no launcher at " + launcher)
        return 2
    work = keep or tempfile.mkdtemp(prefix="sa_media_")
    os.makedirs(work, exist_ok=True)
    home = os.path.join(work, "home")
    for d in ("screenshots", "data/recordings", "captures/20261128-100000", "elsewhere", "photos"):
        os.makedirs(os.path.join(home, d), exist_ok=True)
    open(os.path.join(home, "sa-home.json"), "w").write("{}")
    png(os.path.join(home, "screenshots/sa_2026-11-28_10-00-00.png"))
    png(os.path.join(home, "screenshots/sa_2026-11-28_10-00-05.png"), shade=60)
    mp4(os.path.join(home, "data/recordings/sa_20261128-100100.mp4"))
    cap = os.path.join(home, "captures/20261128-100000")
    for i in range(3):
        png(os.path.join(cap, "frame_%03d.png" % i), shade=i * 40)
    open(os.path.join(cap, "state.txt"), "w").write("GTA SA bug capture\ntime: 2026-11-28 10:00:00\nbuild: version 0.1.0, commit abcdef01, Release\n")
    png(os.path.join(home, "photos/photo_20261128-100200.png"), shade=120)
    outside = os.path.join(home, "elsewhere/keep_me.png")
    png(outside)
    env = dict(os.environ, SA_HOME=home, PS2X_HIDDEN="1")
    for k in ("SA_SCREENSHOT_DIR", "SA_RECORD_DIR", "SA_BUGSHOT_DIR", "SA_PHOTO_DIR"):
        env.pop(k, None)

    r = run(launcher, ["--media-test"], env)
    lines = [l for l in r.stdout.splitlines() if l.startswith("media: ")]
    kinds = sorted(l.split()[1] for l in lines)
    if kinds == ["capture", "photo", "screenshot", "screenshot", "video"]:
        ok("lists 2 screenshots, 1 photo, 1 video, 1 capture, nothing from other folders")
    else:
        fail("list: %r\n%s" % (kinds, r.stdout + r.stderr))
    if any(l.startswith("media: capture") and "frames=3" in l for l in lines):
        ok("the capture counts its 3 frames")
    else:
        fail("capture frames not counted: %r" % lines)
    if any(l.startswith("media: video") and "seconds=12.5" in l for l in lines):
        ok("the video's length is read from its movie header (12.5 s)")
    else:
        fail("video length: %r" % lines)

    alt = os.path.join(work, "alt_photos")
    os.makedirs(alt, exist_ok=True)
    png(os.path.join(alt, "elsewhere_photo.png"))
    r = run(launcher, ["--media-test"], dict(env, SA_PHOTO_DIR=alt))
    if any(l.startswith("media: photo elsewhere_photo.png") for l in r.stdout.splitlines()) and "photo_20261128-100200" not in r.stdout:
        ok("SA_PHOTO_DIR moves the photos folder")
    else:
        fail("SA_PHOTO_DIR not honoured: " + r.stdout)
    r = run(launcher, ["--media-test"], dict(env, SA_PHOTO_DIR=os.path.join(work, "no_such_dir")))
    if r.returncode == 0 and not any(l.startswith("media: photo") for l in r.stdout.splitlines()):
        ok("a photos folder that doesn't exist yet lists nothing (no error)")
    else:
        fail("missing photos folder: " + r.stdout + r.stderr)

    r = run(launcher, ["--media-test", "--media-delete", outside], env)
    if "media-delete: refused" in r.stdout and os.path.exists(outside):
        ok("Delete refuses a file outside the three folders")
    else:
        fail("outside file not refused: " + r.stdout)
    for what, path in (("screenshot", os.path.join(home, "screenshots/sa_2026-11-28_10-00-00.png")),
                       ("video", os.path.join(home, "data/recordings/sa_20261128-100100.mp4")),
                       ("capture folder", cap),
                       ("photo", os.path.join(home, "photos/photo_20261128-100200.png"))):
        r = run(launcher, ["--media-test", "--media-delete", path], env)
        if "media-delete: ok" in r.stdout and not os.path.exists(path):
            ok("Delete removes the " + what)
        else:
            fail("delete %s: %s" % (what, r.stdout))

    # restore a capture and a video for the pictures
    os.makedirs(cap, exist_ok=True)
    for i in range(3):
        png(os.path.join(cap, "frame_%03d.png" % i), shade=i * 40)
    open(os.path.join(cap, "state.txt"), "w").write("GTA SA bug capture\ntime: 2026-11-28 10:00:00\nbuild: version 0.1.0, commit abcdef01, Release\n")
    mp4(os.path.join(home, "data/recordings/sa_20261128-100100.mp4"))
    png(os.path.join(home, "photos/photo_20261128-100200.png"), shade=120)
    shots = {}
    states = ("media", "media-details", "media-delete", "media-videos", "media-photos")
    for size in ("1100x800", "420x1500"):
        for state in states:
            out = os.path.join(work, "%s_%s.png" % (state, size))
            r = run(launcher, ["--screenshot", out, "--screen", "sheet:" + state, "--size", size], env)
            if r.returncode != 0 or not os.path.exists(out):
                fail("screenshot %s %s: %s" % (state, size, r.stderr[-200:]))
            shots[(state, size)] = digest(out)
        if len({shots[(s, size)] for s in states}) == len(states):
            ok("the page draws and its %d states differ at %s" % (len(states), size))
        else:
            fail("states look the same at " + size)
    empty = os.path.join(work, "empty")
    os.makedirs(empty, exist_ok=True)
    open(os.path.join(empty, "sa-home.json"), "w").write("{}")
    out = os.path.join(work, "empty.png")
    run(launcher, ["--screenshot", out, "--screen", "sheet:media", "--size", "1100x800"], dict(env, SA_HOME=empty))
    if digest(out) and digest(out) != shots[("media", "1100x800")]:
        ok("the empty page draws (and differs from the full one)")
    else:
        fail("empty page")
    homes = []
    for name, h in (("home_a", home), ("home_b", home), ("home_empty", empty)):
        out = os.path.join(work, name + ".png")
        # --wait 6: the tile changes pictures at 4 s (a 0.8 s fade) and 8 s of the screenshot clock; the shot comes once the
        # launcher's checks are done, which took 4-5 s here, so --wait 1 caught the first fade at a different moment each run
        run(launcher, ["--screenshot", out, "--screen", "home", "--demo", "ready", "--size", "1100x800", "--wait", "6"], dict(env, SA_HOME=h))
        # the tile's picture only: Home's moving scene behind it is not the same twice on every machine
        homes.append(region_digest(out, 692, 220, 1008, 390) if os.path.exists(out) else None)
    if homes[0] and homes[0] == homes[1] and homes[2] and homes[0] != homes[2]:
        ok("Home's gallery tile draws the pictures (the same twice; differs from Home with no pictures)")
    else:
        fail("Home gallery tile: %r" % homes)
    out = os.path.join(work, "mobile.png")
    out2 = os.path.join(work, "mobile_home.png")
    run(launcher, ["--screenshot", out, "--screen", "sheet:media", "--caps", "mobile", "--touch", "--size", "390x844"], env)
    run(launcher, ["--screenshot", out2, "--screen", "sheet:logs", "--caps", "mobile", "--touch", "--size", "390x844"], env)
    if digest(out) and digest(out) == digest(out2):
        ok("a phone's launcher has no Media page (sheet:media shows no sheet, like another sheet the phone lacks)")
    else:
        fail("a phone's launcher drew the Media page")
    thumbs_check(launcher, env, work)
    image_check(launcher, env, work)
    if not keep:
        shutil.rmtree(work, ignore_errors=True)
    print("%d check(s) failed" % len(failures) if failures else "all checks passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
