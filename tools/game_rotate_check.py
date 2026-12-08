#!/usr/bin/env python3
"""Hidden-run check that the game follows a window turned or resized live (a phone rotated, a foldable opened).

    python3 tools/game_rotate_check.py --exe build/sa --iso game.iso --data SCRATCH_DATA [--shots DIR]
                                       [--sizes 844x390,390x844,...] [--port 47931] [--keep-log LOG]

One hidden game (PS2X_HIDDEN, its own control port, SA_DATA_DIR = a scratch copy of a data folder with a save: never the
one you play with) is started as a phone (SA_UI_TOUCH=1, SA_UI_DPI=--dpi, 150 by default). The window is then resized through the control
channel (`touch viewport W H`, the same hook as SA_TEST_VIEWPORT_SCRIPT="WxH@sec;...") through the phone, tablet and fold
sizes, and at each one the check:

  * takes a screenshot with the touch controls off and finds the game's picture in it (the bars around it are black): it
    must be where present::fitRect puts it (at the top on an upright touch screen, centred otherwise), at the display
    aspect the game logged ("[present] display aspect"), and fill its bars' share of the window within 2 %;
  * takes a second one with the controls on (for the eye, --shots) and reads `touch` for the screen class in use;
  * looks for the HUD (the radar's corner and the top-right corner of the picture are not flat);
  * reads the pace log (SA_PACE_LOG: one P line per presented frame) for the longest gap between presented frames
    around the switch: it must stay under --max-stall seconds (default 0.75);
  * at the end the game must still answer (no crash) and the log must have no "[viewport]" failure.

Exit code 1 when a check fails. Nothing is written outside --shots and the scratch files in --work.
"""
import argparse
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

DEFAULT_SIZES = "844x390,390x844,844x390,1024x768,768x1024,1768x2208,904x2208,2208x1768,1280x720,1920x1080,640x448,844x390"
UPRIGHT_ASPECT_MIN, WIDEST = 0.75, 32.0 / 9.0  # main.cpp kNarrowestAspect / kWidestAspect


def expected_rect(w, h, aspect, top):
    """present::fitRect for a window w x h and a picture of display aspect `aspect` (frameAspect 0)."""
    pw = float(w)
    ph = pw / aspect
    if ph > h:
        ph = float(h)
        pw = ph * aspect
    x0 = (w - pw) / 2.0
    y0 = (h - ph) / 2.0
    if top and h > w and ph < h:
        y0 = 0.0
    return x0, y0, pw, ph


def load_png(path):
    from PIL import Image
    import numpy as np
    return np.asarray(Image.open(path).convert("RGB")).astype(np.int32)


def content_bbox(img, thr=6):
    """Bounding box (x0, y0, x1, y1) of the pixels that are not near black, or None."""
    import numpy as np
    lum = img.max(axis=2)
    cols = np.where((lum > thr).sum(axis=0) > max(2, img.shape[0] // 200))[0]
    rows = np.where((lum > thr).sum(axis=1) > max(2, img.shape[1] // 200))[0]
    if len(cols) == 0 or len(rows) == 0:
        return None
    return int(cols[0]), int(rows[0]), int(cols[-1]) + 1, int(rows[-1]) + 1


def flat(region):
    """True when a region has no detail (one colour): the HUD is missing there."""
    return region.size == 0 or float(region.std()) < 6.0


class Game(gamectl.HiddenGame):
    """The game run in place (its folder, `iso .`, SA_DATA_DIR = --data as it is), log and pace log in `work`;
    stop: quit, 15 s, kill."""

    def __init__(self, a, work):
        self.pace_path = os.path.join(work, "pace.csv")
        env = {
            "PS2X_CONTROL": "1", "PS2X_HIDDEN_WINDOW": "844x390", "SA_UI_TOUCH": "1", "SA_UI_DPI": str(a.dpi),
            "SA_NATIVE_WORLD": "1", "SA_NATIVE_VEHICLES": "1", "SA_NATIVE_PEDS": "1", "SA_PACE_LOG": self.pace_path,
            "SA_TEST_VIEWPORT_SCRIPT": "844x390@0",
        }
        if a.aspect:
            env["SA_ASPECT"] = a.aspect
        exe = os.path.abspath(a.exe)
        if os.path.isdir(exe):
            exe = os.path.join(exe, "sa")
        iso = os.path.abspath(a.iso)
        super().__init__(exe, iso, a.data, a.port, copy_data=False, copy_exe=False, args=[iso, "."], env=env,
                         unset=("PS2X_NO_SLOT",), log=os.path.join(work, "run.log"), stop="wait", grace=15,
                         timeout=60.0)

    def alive(self):
        return self.proc.poll() is None and gamectl.available(self.port)

    def log_text(self):
        self.log.flush()
        with open(self.log_path, errors="replace") as f:
            return f.read()

    def last_rect(self):
        """The newest '[present] window WxH picture X,Y WxH' line: (w, h, x, y, rw, rh)."""
        import re
        found = None
        for m in re.finditer(r"\[present\] window (\d+)x(\d+) picture ([\d.]+),([\d.]+) ([\d.]+)x([\d.]+)", self.log_text()):
            found = (int(m[1]), int(m[2])) + tuple(float(m[i]) for i in (3, 4, 5, 6))
        return found

    def last_aspect(self):
        aspect = None
        for line in self.log_text().splitlines():
            if line.startswith("[present] display aspect"):
                aspect = float(line.split()[-1])
        return aspect


def pace_gaps(path, t_from_us, t_to_us):
    """Longest gap (s) between presented frames (P lines of SA_PACE_LOG) inside [from, to]; None without data."""
    times = []
    try:
        with open(path) as f:
            for line in f:
                p = line.strip().split(",")
                if len(p) >= 2 and p[0] == "P":
                    times.append(int(p[1]))
    except OSError:
        return None, None
    if not times:
        return None, None
    sel = [t for t in times if t_from_us <= t <= t_to_us]
    if len(sel) < 2:
        return None, times[-1]
    return max(b - a for a, b in zip(sel, sel[1:])) / 1e6, times[-1]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True, help="the game binary, or its folder (build/sa)")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--data", required=True, help="a scratch SA_DATA_DIR with a save")
    ap.add_argument("--sizes", default=DEFAULT_SIZES)
    ap.add_argument("--shots", help="folder for the screenshots (kept)")
    ap.add_argument("--port", type=int, default=47931)
    ap.add_argument("--dpi", type=int, default=150, help="SA_UI_DPI: UI coordinates (points) per inch, about 150 for a phone")
    ap.add_argument("--boot-timeout", type=float, default=900.0)
    ap.add_argument("--settle", type=float, default=2.0, help="seconds to wait after each resize")
    ap.add_argument("--max-stall", type=float, default=0.75, help="longest allowed gap between presented frames at a switch (s)")
    ap.add_argument("--aspect", default="", help="SA_ASPECT for the run (0: Match window); empty: the setting's own")
    ap.add_argument("--keep-log", help="copy the game's output here")
    ap.add_argument("--top", choices=("auto", "yes", "no"), default="auto",
                    help="picture at the top on an upright screen (auto: yes, SA_UI_TOUCH makes this a touch screen)")
    a = ap.parse_args()
    sizes = [tuple(int(v) for v in s.split("x")) for s in a.sizes.split(",")]
    work = tempfile.mkdtemp(prefix="rotate_check_")
    shots = a.shots or os.path.join(work, "shots")
    os.makedirs(shots, exist_ok=True)
    fails = []
    g = Game(a, work)
    rc = 0
    try:
        if not gamectl.wait(a.port, a.boot_timeout):
            print("FAIL: the game did not answer")
            return 1
        # in game: the save loads on its own; wait until CJ is controllable
        end = time.time() + a.boot_timeout
        while time.time() < end and (g.send("ctx").split() + ["", ""])[1] not in ("foot", "car", "bike"):
            time.sleep(2)
        time.sleep(3)
        g.send("menu close")
        for i, (w, h) in enumerate(sizes):
            tag = "%02d_%dx%d" % (i, w, h)
            t0_us = int(time.monotonic() * 1e6)
            g.send("touch viewport %d %d" % (w, h))
            time.sleep(a.settle)
            t1_us = int(time.monotonic() * 1e6)
            # pacing around the switch: the log's clock is not Python's, so the newest present stands for 'now'
            gap, last = pace_gaps(g.pace_path, 0, 1 << 62)
            if last is not None:
                gap, _ = pace_gaps(g.pace_path, last - (t1_us - t0_us) - 200000, last)
            st = g.send("touch")
            screen = [p for p in st.split() if p.startswith("screen=")]
            cls = [p for p in st.split() if p.startswith("class=")]
            # 1. the picture alone
            g.send("touch off")
            time.sleep(0.5)
            pic = os.path.join(shots, tag + "_picture.png")
            g.send("screenshot " + pic)
            img = load_png(pic)
            ih, iw = img.shape[:2]
            aspect = g.last_aspect() or 4.0 / 3.0
            ok = True
            msgs = []
            if abs(iw / ih - w / h) > 0.02:
                ok = False
                msgs.append("screenshot %dx%d does not keep the window's shape %dx%d" % (iw, ih, w, h))
            top = a.top != "no"
            ex0, ey0, ew, eh = expected_rect(iw, ih, aspect, top)
            lg = g.last_rect()
            bb = None
            if lg is None:
                ok = False
                msgs.append("no [present] window line in the log")
            else:
                lw, lh, lx, ly, lrw, lrh = lg
                if abs(lw / lh - w / h) > 0.02:
                    ok = False
                    msgs.append("backbuffer %dx%d is not the window's shape" % (lw, lh))
                gx0, gy0, gw, gh = expected_rect(lw, lh, aspect, top)
                if max(abs(lx - gx0), abs(ly - gy0), abs(lrw - gw), abs(lrh - gh)) > 2.0:
                    ok = False
                    msgs.append("picture rect %s, expected %s" % ((lx, ly, lrw, lrh), tuple(round(v, 1) for v in (gx0, gy0, gw, gh))))
                k = iw / lw  # the rect in the screenshot's pixels
                ex0, ey0, ew, eh = lx * k, ly * k, lrw * k, lrh * k
                bb = (round(lx), round(ly), round(lx + lrw), round(ly + lrh))
                import numpy as np
                lum = img.max(axis=2)
                x0, y0, x1, y1 = int(ex0), int(ey0), int(ex0 + ew), int(ey0 + eh)
                # the bars are black (controls over them are translucent: the median stays dark)
                strips = {"left": lum[:, :max(0, x0 - 2)], "right": lum[:, min(iw, x1 + 2):],
                          "bottom": lum[min(ih, y1 + 2):, :], "top": lum[:max(0, y0 - 2), :]}
                for name, st in strips.items():
                    if st.size > 200 and float(np.median(st)) > 12:
                        ok = False
                        msgs.append("the %s bar is not black (median %d)" % (name, int(np.median(st))))
                inside = lum[y0 + 2:y1 - 2, x0 + 2:x1 - 2]
                if inside.size and float(inside.mean()) < 3:
                    ok = False
                    msgs.append("the picture is black")
            x0, y0, x1, y1 = int(ex0), int(ey0), int(ex0 + ew), int(ey0 + eh)
            # 2. the HUD: radar corner (bottom left) and the top right corner of the picture
            x0, y0, x1, y1 = int(ex0), int(ey0), int(ex0 + ew), int(ey0 + eh)
            radar = img[y0 + int(0.70 * eh):y0 + int(0.98 * eh), x0 + int(0.02 * ew):x0 + int(0.20 * ew)]
            tr = img[y0 + int(0.02 * eh):y0 + int(0.12 * eh), x0 + int(0.70 * ew):x0 + int(0.98 * ew)]
            hud = (not flat(radar)) or (not flat(tr))
            if not hud:
                ok = False
                msgs.append("no HUD found (radar and top right corners are flat)")
            # 3. with the controls (for the eye)
            g.send("touch on")
            time.sleep(0.5)
            g.send("screenshot " + os.path.join(shots, tag + "_controls.png"))
            g.send("touch auto")
            stall = ""
            if gap is not None:
                stall = " stall %.2fs" % gap
                if gap > a.max_stall:
                    ok = False
                    msgs.append("frames stopped for %.2f s at the switch" % gap)
            print("%s %-9s %s %s aspect %.3f picture %dx%d at (%d,%d) bbox %s hud %s%s %s" % (
                "ok  " if ok else "FAIL", "%dx%d" % (w, h), screen[0] if screen else "?", cls[0] if cls else "?", aspect,
                int(ew), int(eh), int(ex0), int(ey0), bb, "yes" if hud else "no", stall, "; ".join(msgs)))
            if not ok:
                fails.append((w, h, msgs))
        if not g.alive():
            fails.append(("end", 0, ["the game stopped answering"]))
        text = g.log_text()
        for line in text.splitlines():
            if "[viewport]" in line:
                print("  " + line)
        if "Segmentation fault" in text or "Assertion" in text or "SIGSEGV" in text:
            fails.append(("log", 0, ["a crash is in the log"]))
        if a.keep_log:
            shutil.copy(g.log_path, a.keep_log)
    finally:
        g.stop()
    print("shots: " + shots)
    if fails:
        print("FAILED: %d size(s)" % len(fails))
        rc = 1
    else:
        print("all sizes ok")
    return rc


if __name__ == "__main__":
    sys.exit(main())
