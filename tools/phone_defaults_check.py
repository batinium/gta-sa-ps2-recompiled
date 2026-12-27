#!/usr/bin/env python3
"""What a phone starts with (docs/ANDROID.md): a changed or forgotten default fails here, not on a player's phone.

    python3 tools/phone_defaults_check.py [--exe build/sa]

Without --exe: the defaults the Android app has for itself, read from the source (the Mac's program is built without them). With --exe: the
registry of `sa --dump-settings-json` as well, started as a touch device in an empty folder. A default changed on purpose: change the table
in the same commit. Exits non-zero on a failure.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# key -> default, the same on a phone and a computer. What a player misses, or cannot find, when it is wrong.
SAME = {
    # the on-screen controls: there, and nothing hides them on its own
    "touch.mode": 0, "controls.kbm_phone": 0, "touch.opacity": 65, "touch.top_opacity": 100, "touch.scale": 100, "touch.hand": 0,
    "touch.haptics": 1, "touch.look": 1, "touch.icons": 0, "touch.stick_float": 0, "controls.prompts": 0,
    # the picture and its texts
    "display.hud_show": 1, "display.hud_layout": 0, "display.cutscene_bars": 0, "display.aspect": 0, "graphics.grass": 1, "display.vsync": 1,
    "graphics.dither": 2, "graphics.distant_lights": 0, "graphics.perf_overlay": 0, "display.fps_counter": 0, "debug.button": 0,
    # the sound
    "audio.volume": 100, "audio.movie_volume": 100,
    # playing
    "controls.pad_layout": 0, "controls.sprint_hold": 1, "controls.bike_stick": 1, "controls.gyro_mode": 0, "controls.camera_centre": 0,
    "game.fair_aim": 1, "game.typed_cheats": 1, "game.fast_loading": 1, "ui.trainer_menu": 1, "display.skip_intro": 1,
    "save.auto": 10, "save.mission": 1, "save.before": 1,
    # mods and memory
    "mods.fonts": 1, "graphics.car_mods_look": 1, "graphics.model_memory_auto": 1,
}

# what the app has for itself: (what, file, the source's text)
OWN = [
    ("graphics.draw_distance 100", "src/game/sa_drawdist.cpp", r'"graphics\.draw_distance", settings::look::kPhone \? 100 : 125'),
    ("graphics.lod_distance 100", "src/settings/look.cpp", r'\{"graphics\.lod_distance", "SA_LOD_DIST", 125, 100,'),
    ("graphics.view_distance 100", "src/settings/look.cpp", r'\{"graphics\.view_distance", "SA_VIEW_DIST", 125, 100,'),
    ("display.aniso off", "src/settings/look.cpp", r'\{"display\.aniso", "PS2X_HW_ANISO", 8, 0,'),
    ("display.frame_cap 60", "src/main.cpp", r"defined\(__ANDROID__\) \|\| defined\(SA_IOS\)\s*\n\s*s\.defaultValue = 60;"),
    ("display.scale 1x", "src/main.cpp", r"defined\(__ANDROID__\) \|\| defined\(SA_IOS\)\s*\n\s*s\.defaultValue = 1;\n#else\n\s*s\.defaultValue = 2;"),
    ("controls.auto_lock on", "src/game/sa_controls.cpp", r'"controls\.auto_lock", "Auto lock-on",[\s\S]{0,350}#if defined\(__ANDROID__\) \|\| defined\(SA_IOS\)\s+1,\s+#else\s+0,'),
    ("orientation: landscape", "android/app/src/main/java/io/github/batinium/sarecomp/SAActivity.java", r"ScreenOrientation\.LANDSCAPE\)"),
    ("vibration on", "android/app/src/main/java/io/github/batinium/sarecomp/SAActivity.java", r'getBoolean\("rumble", true\)'),
    ("launcher: update check on", "launcher/model/tasks.h", r"bool checkUpdates = true;"),
    ("launcher: skip the intro on", "launcher/model/tasks.h", r"bool skipIntro = true;"),
]


def own():
    bad = []
    for what, path, pattern in OWN:
        with open(os.path.join(ROOT, path), encoding="utf-8") as f:
            if not re.search(pattern, f.read()):
                bad.append("%s: not in %s any more (%s)" % (what, path, pattern))
    print("phone: %d defaults of the app's own" % len(OWN))
    return bad


def phoneRegistry(exe):
    with tempfile.TemporaryDirectory(prefix="phone_defaults_") as home:
        out = os.path.join(home, "dump.json")
        env = {k: v for k, v in os.environ.items() if not k.startswith(("SA_", "PS2X_"))}
        env.update(HOME=home, SA_SETTINGS_INI=os.path.join(home, "sa.ini"), SA_DATA_DIR=home, SA_UI_TOUCH="1", PS2X_HIDDEN="1")
        subprocess.run([os.path.abspath(exe), "--dump-settings-json", out], env=env, cwd=home, check=True, timeout=120,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with open(out, encoding="utf-8") as f:
            data = json.load(f)
    rows = {r["key"]: r for r in (data if isinstance(data, list) else data["settings"])}
    bad = ["%s is %s, the table says %s" % (k, rows[k]["default"] if k in rows else "not there", v) for k, v in SAME.items()
           if k not in rows or rows[k]["default"] != v]
    print("phone: %d defaults of the registry" % len(SAME))
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", help="also this game's settings registry")
    a = ap.parse_args()
    bad = own() + (phoneRegistry(a.exe) if a.exe else [])
    for b in bad:
        print("FAIL " + b)
    print("phone_defaults_check: " + ("FAILED" if bad else "ok"))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
