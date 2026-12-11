#!/usr/bin/env python3
"""The phone's Mods page layout and its list (docs/LAUNCHER.md "Mods"), on a computer: GTASALauncher hidden (--screenshot, never a
window) with --caps mobile --touch at a 360 dp wide phone (1080 x 2420 at 480 dpi), finger scripts placed from the widgets' hit list
(tools/launcher_hits.py). The data home, HOME and the mods folder are scratch folders (no player file is read).

  * one row of search + filter button; the filter button and the ... button open their panels
  * nothing past the 360 dp edge; the rows, switches and top buttons are 48 dp tall or more
  * a pack (`pack=` in two mods' mod.ini) is one group row; a tap opens it (its parts indented under it); its switch turns
    both parts off in one command (modmanager.ini)
  * the list scrolled down, a mod's page opened, back: the list is where it was (the row at the same place)

Usage:  python3 tools/launcher_mods_mobile_check.py [path/to/GTASALauncher]
Exit code 0 when everything holds (SA_KEEP_SCRATCH=1 keeps the pictures after a failure).
"""
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402  Checks: the ok / FAIL lines
import launcher_hits as lh  # noqa: E402

EXE = lh.launcher_exe()
check = gamectl.Checks()
PHONE = ["--caps", "mobile", "--touch", "--viewport", "360x807", "--scale", "3", "--safe-area", "32,0,16,0"]
WIDTH = 360


def run(work, env, name, script="", wait=1.5, demo=True):
    png, hits = os.path.join(work, name + ".png"), os.path.join(work, name + ".hits")
    cmd = [EXE] + PHONE + ["--screenshot", png, "--screen", "mods", "--wait", str(wait), "--hits", hits]
    if demo:
        cmd += ["--demo", "mods"]
    if script:
        cmd += ["--touch-script", script]
    r = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=180, cwd=work)
    if r.returncode != 0:
        check.fails.append(f"{name}: the launcher failed ({r.returncode}): {r.stderr.strip()[:200]}")
        return []
    return lh.read_hits(hits) if os.path.isfile(hits) else []


def demo_checks(work, env):
    base = run(work, env, "base")
    f, m, p = lh.find_hit(base, "#mods-filter"), lh.find_hit(base, "#mods-more"), lh.find_hit(base, "#pack")
    check(f is not None and m is not None and p is not None, "the page shows the filter button, the ... button and a pack row")
    if not (f and m and p):
        return
    hits = run(work, env, "filters", lh.tap(*lh.center(f), 0.6))
    check(lh.find_hit(hits, "Done") is not None and lh.find_hit(hits, "Clear filters", enabled=False) is not None, "the filter button opens its panel")
    hits = run(work, env, "more", lh.tap(*lh.center(m), 0.6))
    check(all(lh.find_hit(hits, t) for t in ("Install files...", "Install a folder...", "Profile", "Boot log", "Refresh")),
          "the ... button opens install, profile, boot log, refresh")
    opened = run(work, env, "pack", lh.tap(*lh.center(p), 0.6))
    parts = [h for h in lh.find_all(opened, "#row") if h.x > p.x + 8]
    check(len(parts) == 2 and not [h for h in lh.find_all(base, "#row") if h.x > p.x + 8], "a tap on the pack shows its 2 parts, indented")
    over = [h for h in base + opened if h.x < -0.5 or h.x + h.w > WIDTH + 0.5]
    check(not over, f"nothing past the {WIDTH} dp edge" + (f": {[(h.label, h.x, h.w) for h in over[:3]]}" if over else ""))
    small = [h for h in base if h.label in ("#on", "#pack-on", "#row", "#pack", "#mods-filter", "#mods-more") and 0 < h.y and h.y + h.h < 690 and h.h < 47.5]
    check(not small, "rows, switches and the top buttons are 48 dp or more" + (f": {[(h.label, h.h) for h in small[:3]]}" if small else ""))
    # down the list, a mod's page, back: the row where it was
    drag = lh.drag_script((180, 650), (180, 300), 0.3)
    scrolled = run(work, env, "scrolled", drag)
    rows = [h for h in lh.find_all(scrolled, "#row") if 200 < h.y < 600]
    check(bool(rows), "the list scrolled with rows in view")
    if not rows:
        return
    target = rows[0]
    tap = lh.tap(*lh.center(target), 1.6)
    back = lh.find_hit(run(work, env, "detail", lh.join(drag, tap), wait=2.4), "#mods-back")
    check(back is not None, "a tap on the row opens its page")
    if back:
        after = run(work, env, "back", lh.join(drag, tap, lh.tap(*lh.center(back), 2.6)), wait=3.2)
        same = [h for h in lh.find_all(after, "#row") if h.path == target.path and abs(h.y - target.y) < 2]
        check(bool(same), f"back from the page: the list is where it was (the row at y {target.y:.0f})")


def pack_switch(work):
    mods = os.path.join(work, "mods")
    for n in ("Alpha Car", "Beta Car", "Gamma Car"):
        os.makedirs(os.path.join(mods, n))
        with open(os.path.join(mods, n, "car.dff"), "w") as f:
            f.write(n * 50)
        with open(os.path.join(mods, n, "mod.ini"), "w") as f:
            f.write("[mod]\npack=Car Pack\n" if n != "Gamma Car" else "[mod]\n")
    env = lh.scratch_env(os.path.join(work, "env-real"), SA_MODS_DIR=mods)
    sw = lh.find_hit(run(work, env, "real", wait=2, demo=False), "#pack-on")
    check(sw is not None, "the two mods of one pack have a group switch")
    if sw:
        run(work, env, "real-off", lh.tap(*lh.center(sw), 0.8), wait=3, demo=False)
    ini = os.path.join(mods, "modmanager.ini")
    text = open(ini).read() if os.path.isfile(ini) else ""
    check("Alpha Car=0" in text and "Beta Car=0" in text and "Gamma Car" not in text, "the group switch turns both parts off (and nothing else)")


def script_access(work):
    """Allow / Revoke script access on a mod's page: the [allow] line the game's mod manager writes (and nothing else)."""
    mods = os.path.join(work, "mods-script")
    os.makedirs(os.path.join(mods, "Script Mod", "cleo"))
    with open(os.path.join(mods, "Script Mod", "cleo", "a.cs"), "w") as f:
        f.write("script")
    env = lh.scratch_env(os.path.join(work, "env-script"), SA_MODS_DIR=mods)
    row = lh.find_hit(run(work, env, "script-list", wait=2, demo=False), "#row")
    check(row is not None, "the script mod has a row")
    if not row:
        return
    open_page = lh.tap(*lh.center(row), 1.6)
    allow = lh.find_hit(run(work, env, "script-page", open_page, wait=2.4, demo=False), "Allow script access")
    check(allow is not None, "its page offers Allow script access")
    if not allow:
        return
    run(work, env, "script-allow", lh.join(open_page, lh.tap(*lh.center(allow), 2.6)), wait=3.4, demo=False)
    ini = os.path.join(mods, "modmanager.ini")
    text = open(ini).read() if os.path.isfile(ini) else ""
    check("Script Mod=cleo_globals" in text, "Allow writes [allow] Script Mod=cleo_globals")
    revoke = lh.find_hit(run(work, env, "script-page2", open_page, wait=2.4, demo=False), "Revoke script access")
    check(revoke is not None, "after that the page offers Revoke script access")
    if revoke:
        run(work, env, "script-revoke", lh.join(open_page, lh.tap(*lh.center(revoke), 2.6)), wait=3.4, demo=False)
        text = open(ini).read() if os.path.isfile(ini) else ""
        check("cleo_globals" not in text, "Revoke takes it out again")


def main():
    if not os.path.isfile(EXE):
        print("no launcher at", EXE, "(python3 tools/build.py --launcher)")
        return 2
    work = tempfile.mkdtemp(prefix="sa_mods_mobile_")
    try:
        demo_checks(work, lh.scratch_env(os.path.join(work, "env")))
        pack_switch(work)
        script_access(work)
    finally:
        if check.fails and os.environ.get("SA_KEEP_SCRATCH"):
            print("pictures and hit lists kept in", work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("FAILED" if check.fails else "all ok")
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
