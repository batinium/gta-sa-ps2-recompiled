"""Picture measurements for the sniper scope check (tools/sniper_check.py). Pure Python + Pillow, no game: `python3 tools/sniper_check.py --selftest`
runs these on synthetic pictures.

The control channel's screenshot has a fixed size (PS2X_CAPTURE_SIZE) and shows the game's picture letterboxed inside it, so every measurement
first finds the picture's rectangle from the display aspect.
"""
import math


def picture_rect(shot_w, shot_h, aspect):
    """(x, y, w, h) of a picture of this aspect shown as large as possible in a shot_w x shot_h image. 4:3 is the whole shot: the
    640x448 frame is shown stretched to the picture's 4:3 (the capture size 960x672 is the frame's own proportions)."""
    if abs(aspect - 4 / 3) < 0.01:
        return (0, 0, shot_w, shot_h)
    if shot_w / shot_h >= aspect:
        h = shot_h
        w = round(h * aspect)
    else:
        w = shot_w
        h = round(w / aspect)
    return ((shot_w - w) // 2, (shot_h - h) // 2, w, h)


def lum(px):
    return (px[0] * 299 + px[1] * 587 + px[2] * 114) // 1000


def side_darkness(img, rect, aspect):
    """The brightest pixel (and the mean) in the bands left and right of the scope's square, within the picture's middle rows (no HUD
    there: the radar is bottom left, the clock / weapon top right). The scope's square is 420/448 of the picture's height wide at 4:3
    proportions and square on screen (side = 420/448 * h)."""
    x0, y0, w, h = rect
    side = 420.0 / 448.0 * h
    left_end = int(x0 + (w - side) / 2 - 8)
    right_start = int(x0 + (w + side) / 2 + 8)
    top, bottom = int(y0 + 0.42 * h), int(y0 + 0.62 * h)
    vals = []
    for (a, b) in ((x0 + 2, left_end), (right_start, x0 + w - 2)):
        for y in range(top, bottom, 2):
            for x in range(a, b, 2):
                vals.append(lum(img.getpixel((x, y))))
    if not vals:
        return 0, 0.0
    return max(vals), sum(vals) / len(vals)


def ring_radii(img, rect, thresh=130, r_min_frac=0.10):
    """Distance from the picture's middle to the aim ring: the first bright pixel beyond r_min along rays near the horizontal (+-10, 20, 30 degrees,
    both sides: the crosshair's own lines lie on the axes) and near the vertical; the median of each group (the world inside the scope is
    sometimes bright). Returns (horizontal, vertical) in pixels, None where fewer than three rays found it."""
    import math
    import statistics
    x0, y0, w, h = rect
    cx, cy = x0 + w / 2.0, y0 + h / 2.0
    m = min(w, h)  # the picture's short side (a narrow picture squeezes the scope vertically)
    r_min = int(r_min_frac * m)
    r_max = int(0.30 * m)

    def ray(deg):
        a = math.radians(deg)
        for r in range(r_min, r_max):
            x, y = int(round(cx + r * math.cos(a))), int(round(cy + r * math.sin(a)))
            if 0 <= x < img.width and 0 <= y < img.height:
                px = img.getpixel((x, y))
                if lum(px) >= thresh and max(px[:3]) - min(px[:3]) < 30:  # bright and neutral: the ring (the radar's cone is yellow)
                    return r
        return None

    out = []
    for base in (0, 90):
        rs = [ray(base + side + d) for side in (0, 180) for d in (-30, -20, -10, 10, 20, 30)]
        rs = [r for r in rs if r is not None]
        out.append(statistics.median(rs) if len(rs) >= 3 else None)
    return tuple(out)


def roundness(radii):
    """horizontal radius / vertical radius of the ring (1 = round), None when a side was not found."""
    if None in radii:
        return None
    return radii[0] / radii[1]


def selftest():
    from PIL import Image, ImageDraw
    W, H = 960, 672
    for aspect, rx, ry, expect in ((16 / 9, 100, 100, 1.0), (16 / 9, 75, 100, 0.75)):
        img = Image.new("RGB", (W, H), (0, 0, 0))
        rect = picture_rect(W, H, aspect)
        cx, cy = rect[0] + rect[2] // 2, rect[1] + rect[3] // 2
        ImageDraw.Draw(img).ellipse((cx - rx, cy - ry, cx + rx, cy + ry), outline=(230, 230, 230), width=4)
        r = roundness(ring_radii(img, rect))
        assert r is not None and abs(r - expect) < 0.05, (aspect, rx, ry, r)
        mx, mean = side_darkness(img, rect, aspect)
        assert mx == 0 and mean == 0.0
    img = Image.new("RGB", (W, H), (0, 0, 0))
    rect = picture_rect(W, H, 16 / 9)
    img.putpixel((rect[0] + 10, rect[1] + rect[3] // 2), (255, 255, 255))
    mx, _ = side_darkness(img, rect, 16 / 9)
    assert mx == 0 or mx == 255  # sampling grid: the lit pixel may fall between samples; the check below must see a lit band
    ImageDraw.Draw(img).rectangle((rect[0] + 2, rect[1] + 200, rect[0] + 60, rect[1] + 330), fill=(200, 200, 200))
    mx, _ = side_darkness(img, rect, 16 / 9)
    assert mx >= 190, mx
    assert picture_rect(960, 672, 4 / 3) == (0, 0, 960, 672)
    print("scope_metrics selftest ok")
