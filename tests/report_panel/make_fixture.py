#!/usr/bin/env python3
"""Writes tests/report_panel/home/: a made-up data home for the launcher's "Report a problem" panel (screenshots and
tools/launcher_report_check.py). Nothing in it is real: the user name is "fakeuser", the phone is invented, the pictures are
generated gradients, the "recordings" are a few hundred bytes with an mp4's first bytes, the memory card is noise. The
launcher is pointed at it with SA_HOME=<the folder>; `apply_times` gives the files the dates the screenshots show (the order
the panel lists them in). The tree is written on demand, not committed (the repository's ignore rules keep screenshots/ and
mc0/ out, and a folder of fake game pictures should never be mistaken for real ones):

    python3 tests/report_panel/make_fixture.py [DIR]      (default tests/report_panel/home, ignored)
"""
import json
import os
import random
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), "tools"))
import pngio  # noqa: E402  PNG writer (tools/pngio.py)
HOME = os.path.join(HERE, "home")  # the default place of `python3 make_fixture.py` (gitignored: the .gitignore keeps screenshots/ and mc0/ out)
USER = "fakeuser"

# (relative path, "YYYY-MM-DD HH:MM" in UTC): what the panel lists and in which order
TIMES = {
    "logs/game-20261124-135002.log": "2026-11-24 13:50",
    "logs/game-20261124-131544.log": "2026-11-24 13:15",
    "logs/game-20261123-100000.log": "2026-11-23 10:00",
    "logs/game-20261122-090000.log": "2026-11-22 09:00",
    "crashes/crash-20261124-140000_signal": "2026-11-24 14:00",
    "screenshots/sa_20261124-134901.png": "2026-11-24 13:49",
    "screenshots/sa_20261124-134512.png": "2026-11-24 13:45",
    "screenshots/sa_20261124-133000.png": "2026-11-24 13:30",
    "screenshots/sa_20261124-132200.png": "2026-11-24 13:22",
    "screenshots/sa_20261124-131000.png": "2026-11-24 13:10",
    "screenshots/sa_20261123-210000.png": "2026-11-23 21:00",
    "screenshots/sa_20261122-200000.png": "2026-11-22 20:00",
    "data/recordings/sa_20261124-134000.mp4": "2026-11-24 13:40",
    "data/recordings/sa_20261123-210500.mp4": "2026-11-23 21:05",
    "data/recordings/sa_20261122-200500.mp4": "2026-11-22 20:05",
    "data/recordings/sa_20261120-180000.mp4": "2026-11-20 18:00",
}
for i in range(6):
    TIMES["logs/launcher/task-build-2026112%d-1200%02d.log" % (i % 4, i)] = "2026-11-2%d 12:%02d" % (i % 4, i)


def png(path, w, h, seed):
    """A gradient with a few shapes: RGB8, deflated, a few KB."""
    rnd = random.Random(seed)
    base = [rnd.randrange(40, 215) for _ in range(3)]
    rows = bytearray()
    boxes = [(rnd.randrange(0, w - 80), rnd.randrange(h // 3, h - 50), rnd.randrange(40, 140), rnd.randrange(20, 70), [rnd.randrange(256) for _ in range(3)])
             for _ in range(4)]
    for y in range(h):
        rows.append(0)
        for x in range(w):
            sky = y < h // 2
            c = [min(255, base[k] + (x * (k + 1)) // 14 + y // 5) if sky else max(0, base[k] // 2 + (x // 9) % 16) for k in range(3)]
            for bx, by, bw, bh, bc in boxes:
                if bx <= x < bx + bw and by <= y < by + bh:
                    c = bc
            rows.extend(c)

    data = pngio.encode(w, h, rows, colour=2)
    with open(path, "wb") as f:
        f.write(data)


def write(rel, text):
    path = os.path.join(_dest, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


_dest = HOME


def build(dest=None):
    """Writes the data home to `dest` (default tests/report_panel/home)."""
    global _dest
    HOME_ = dest or HOME
    _dest = HOME_
    if os.path.isdir(HOME_):
        shutil.rmtree(HOME_)
    write("sa-home.json", json.dumps({"version": 1}) + "\n")
    write("sa.ini", "[game]\niso=/Users/%s/Games/gta-sa.iso\nwindowed=1\nwidth=1280\nheight=720\n[paths]\nnote=/Users/%s/Documents\n" % (USER, USER))
    write("launcher.ini", "language=en\ncontact=%s@example.org\n" % USER)
    write("build_info.json", json.dumps({"source": {"version": "0.1.0", "commit": "4c0f1a2b3c4d5e6f"}, "time": 1795600000}) + "\n")
    for name, start in (("game-20261124-135002.log", "13:50:02"), ("game-20261124-131544.log", "13:15:44"),
                        ("game-20261123-100000.log", "10:00:00"), ("game-20261122-090000.log", "09:00:00")):
        lines = ["[log] run started %s" % start, "device: made-up phone, Android 15 (API 35)", "settings that differ: windowed=1", "  2 on, 0 off; folder @MODS@"]
        lines += ["[sa] home folder /Users/%s/Library/Application Support/GTASARecompiled" % USER,
                  "[sa] user %s loaded the profile; contact %s@example.org" % (USER, USER),
                  "[moddraw] model Franklin loaded", "[log] the line above came 12 more times"]
        lines += ["[ee] frame %d ok" % i for i in range(400)]
        write("logs/" + name, "\n".join(lines) + "\n")
    write("logs/device.json", json.dumps({
        "what": "made-up device report", "build": {"version": "0.1.0", "commit": "4c0f1a2b3c"},
        "system": {"os": "Android", "os_version": "15", "manufacturer": "Fakecorp", "model": "FC-1 Pro", "soc": "Fakechip 9000"},
        "graphics": {"backend": "Vulkan", "adapter": "Fake GPU 7", "vulkan": {"device": {"name": "Fake GPU 7", "driver_name": "fake-driver", "driver_info": "v42.0.1"}}},
        "paths": "/storage/emulated/0/Android/data/io.github.fake/files"}, indent=1) + "\n")
    write("logs/last_failure.txt", "The graphics driver reported VK_ERROR_DEVICE_LOST in vkQueueSubmit\n")
    for i in range(6):
        write("logs/launcher/task-build-2026112%d-1200%02d.log" % (i % 4, i),
              "Task: build\nStarted: 2026-11-2%d 12:%02d\nCommand: python3 /Users/%s/gta/tools/build.py --serial EMULATOR5554SERIAL\n"
              "[build] token=hunter2abc and Authorization: Bearer abcdef123456\nResult: %s\n" % (i % 4, i, USER, "failed (disk_full)" if i == 5 else "ok"))
    crash = "crashes/crash-20261124-140000_signal/"
    write(crash + "crash.txt", "signal 11 (SIGSEGV)\nhost stack: ...\nrun log: /Users/%s/gta/logs/game-20261124-135002.log\n" % USER)
    write(crash + "log.txt", "\n".join("[ee] line %d" % i for i in range(50)) + "\n")
    write(crash + "state.txt", "position 100 200 10\nuser %s\n" % USER)
    os.makedirs(os.path.join(_dest, "screenshots"), exist_ok=True)
    for i, name in enumerate(sorted(n.split("/")[1] for n in TIMES if n.startswith("screenshots/"))):
        png(os.path.join(_dest, "screenshots", name), 640, 360, i + 1)
    os.makedirs(os.path.join(_dest, "data", "recordings"), exist_ok=True)
    for name in sorted(n for n in TIMES if n.startswith("data/recordings/")):
        with open(os.path.join(_dest, name), "wb") as f:
            f.write(b"\x00\x00\x00\x18ftypmp42\x00\x00\x00\x00mp42isom" + bytes(random.Random(name).randrange(256) for _ in range(900)))
    write("data/mods/Franklin/models/franklin.dff", "not a model\n")
    write("data/mods/Franklin/mod.json", json.dumps({"title": "Franklin"}) + "\n")
    write("data/mods/HD Roads/roads.txd", "not textures\n")
    os.makedirs(os.path.join(_dest, "data", "mc0"), exist_ok=True)
    with open(os.path.join(_dest, "data", "mc0", "GTASAsf1.b"), "wb") as f:
        f.write(bytes(random.Random(5).randrange(256) for _ in range(1500)))
    apply_times(_dest)


def apply_times(home):
    """The dates the panel shows: UTC, the fixed ones above (run the launcher with TZ=UTC)."""
    for rel, when in TIMES.items():
        path = os.path.join(home, rel)
        if os.path.exists(path):
            t = time.mktime(time.strptime(when, "%Y-%m-%d %H:%M")) - time.timezone
            os.utime(path, (t, t))


if __name__ == "__main__":
    build(sys.argv[1] if len(sys.argv) > 1 else None)
    print("wrote", sys.argv[1] if len(sys.argv) > 1 else HOME)
    sys.exit(0)
