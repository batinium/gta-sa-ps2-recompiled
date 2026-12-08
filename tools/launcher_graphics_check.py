#!/usr/bin/env python3
"""The launcher's Graphics block (Settings > Graphics, Setup's optional DLSS row; launcher/model/graphics.h), checked headless:
no window opens, nothing is downloaded (the network is never touched), no game runs, made-up files in a scratch folder.

  * the model (tests/graphics/graphics_check.cpp, this computer's C++ compiler): the DLSS status in each case (no RTX
    card, built without SA_STREAMLINE, no game yet, DLLs missing, D3D11 chosen, ready), the RTX name test,
    build_info.json, the sa.ini round trip of display.renderer / display.upscaler, the build's environment once the SDK
    is there, the fetch command
  * Get DLSS files' command, `tools/deps.py streamline --game-dir`, against the archive already in deps-nvidia/download
    (hard-linked into the scratch folder: never downloaded): the 4 DLLs land next to the game, byte for byte the SDK's;
    an archive whose SHA-256 differs is refused (download_failed) and removed. Skipped when that archive is not here.
  * Windows, with a launcher: the Settings sheet and Setup's build step drawn offscreen (--screenshot) in the states:
    ready, DLSS not built in, no RTX card; the rows and buttons are there (--hits), a press on "Get DLSS files..." opens
    the panel with the licence links and "Accept and download" - which is never pressed.

Usage:  python tools/launcher_graphics_check.py [path/to/GTASALauncher.exe] [--keep DIR]
Exit code 0 when everything holds.
"""
import filecmp
import json
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import launcher_hits as lh  # noqa: E402

ROOT = headless.ROOT
SOURCES = ["tests/graphics/graphics_check.cpp", "launcher/model/graphics.cpp", "launcher/model/json.cpp",
           "launcher/core/i18n.cpp", "src/settings/profiles.cpp", "src/platform/touch/touch_json.cpp"]
DLLS = ("sl.interposer.dll", "sl.common.dll", "sl.dlss.dll", "nvngx_dlss.dll")
ZIP = os.path.join(ROOT, "deps-nvidia", "download", "streamline-sdk-v2.14.16.zip")
failures = []


def check(cond, text):
    print(("[ok]   " if cond else "[FAIL] ") + text)
    if not cond:
        failures.append(text)


def model(scratch):
    exe = headless.build_test("launcher_graphics_check", SOURCES, flags=("-std=c++20", "-O1", "-Wall") + (("-static",) if os.name == "nt" else ()),
                              includes=("launcher",), incremental=False, label="graphics")
    p = subprocess.run([exe, os.path.join(scratch, "model")], capture_output=True, text=True)
    sys.stdout.write(p.stdout)
    check(p.returncode == 0, "the model's checks (tests/graphics/graphics_check.cpp)")


def link_zip(dest_dir):
    os.makedirs(dest_dir, exist_ok=True)
    dest = os.path.join(dest_dir, os.path.basename(ZIP))
    if os.path.exists(dest):
        os.remove(dest)
    try:
        os.link(ZIP, dest)  # the same drive: no copy of 276 MB
    except OSError:
        shutil.copyfile(ZIP, dest)
    return dest


def check_fetch(scratch):
    if not os.path.isfile(ZIP) or os.path.getsize(ZIP) != 276016170:
        print("[skip] deps-nvidia/download has no Streamline archive: the fetch's local path is not run")
        return
    out, game = os.path.join(scratch, "nvidia"), os.path.join(scratch, "game")
    link_zip(os.path.join(out, "download"))
    env = dict(os.environ, SA_PROGRESS="json", PYTHONUTF8="1")
    p = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "deps.py"), "streamline", out, "--game-dir", game],
                       capture_output=True, text=True, env=env)
    events = [json.loads(line[4:]) for line in p.stdout.splitlines() if line.startswith("@sa ")]
    stages = [e.get("stage") for e in events if "stage" in e]
    check(p.returncode == 0, "deps.py streamline --game-dir runs on the archive that is there (rc %d)" % p.returncode)
    check("streamline_download" not in stages, "nothing is downloaded (the archive is used)")
    check(stages[:3] == ["streamline_verify", "streamline_unpack", "streamline_install"], "stages: verify, unpack, install (%s)" % stages)
    check(any(e.get("result") == "ok" for e in events), "the task's result event")
    bin_dir = os.path.join(out, "streamline", "bin", "x64")
    for dll in DLLS:
        there = os.path.join(game, dll)
        check(os.path.isfile(there) and filecmp.cmp(there, os.path.join(bin_dir, dll), shallow=False),
              "%s next to the game, the SDK's own bytes" % dll)
    check(os.path.isfile(os.path.join(bin_dir, "nvngx_dlss.license.txt")), "NVIDIA's DLSS licence text is unpacked")
    check(not [n for n in os.listdir(game) if n.endswith(".tmp")], "no temporary file left next to the game")
    # a damaged archive (same size, another SHA-256): refused and removed, nothing downloaded
    zpath = link_zip(os.path.join(out, "download"))
    code = ("import sys; sys.path.insert(0, %r); import deps; deps.HASHES[deps.STREAMLINE['file']] = '0' * 64; "
            "deps.streamline(%r, %r)" % (os.path.join(ROOT, "tools"), out, os.path.join(scratch, "game2")))
    p = subprocess.run([sys.executable, "-I", "-c", code], capture_output=True, text=True, env=env)
    check(p.returncode != 0 and "download_failed" in p.stdout + p.stderr, "a SHA-256 that differs: refused (download_failed)")
    check(not os.path.exists(zpath), "... and that file is removed")
    check(not os.path.isdir(os.path.join(scratch, "game2")), "... and nothing reaches the game folder")
    check(os.path.getsize(ZIP) == 276016170, "the real archive in deps-nvidia/download is untouched")


def draw_state(exe, scratch, name, home_files, screen, gpus, size="1100x2600", script=None):
    """One offscreen picture of `screen` with a data home holding `home_files` ({name: text}); returns the hits."""
    run = os.path.join(scratch, "ui-" + name)
    env = lh.scratch_env(run, SA_GRAPHICS_GPUS=gpus)
    home = env["SA_HOME"]
    for n, text in home_files.items():
        with open(os.path.join(home, n), "w", encoding="utf-8") as f:
            f.write(text)
    png, hits = os.path.join(run, name + ".png"), os.path.join(run, name + ".hits")
    argv = [exe, "--screenshot", png, "--screen", screen, "--size", size, "--hits", hits]
    if script:
        argv += ["--touch-script", script]
    p = subprocess.run(argv, env=env, capture_output=True, text=True, timeout=120)
    check(p.returncode == 0 and os.path.isfile(png), "%s: drawn (rc %d)" % (name, p.returncode))
    return lh.read_hits(hits) if os.path.isfile(hits) else []


def labels(hits):
    """the shown labels and the widgets' paths (a segmented control's options sit under its id)"""
    return {lh.shown(h.label) for h in hits} | {h.path for h in hits}


def ui(exe, scratch):
    if os.name != "nt":
        print("[skip] the Graphics block is Windows only: no pictures here")
        return
    if not os.path.isfile(exe):
        print("[skip] no launcher at %s: only the model and the fetch ran" % exe)
        return
    rtx = "10de:NVIDIA GeForce RTX 5090 Laptop GPU;8086:Intel(R) Graphics"
    dlls = {d: "MZ" for d in DLLS}
    ready = dict(dlls, **{"sa.exe": "MZ", "build_info.json": '{"rhi_vulkan": true, "streamline": true}',
                          "sa.ini": "defaults.version=4\ndisplay.renderer=1\ndisplay.upscaler=10\n"})
    h = draw_state(exe, scratch, "settings-ready", ready, "sheet:settings", rtx)
    have = labels(h)
    check({"#gfx-renderer", "#gfx-upscaler"} <= have, "ready: the Renderer and Upscaler rows")
    check("Get DLSS files..." not in have, "ready: no Get button")
    d3d = dict(ready, **{"sa.ini": "defaults.version=4\ndisplay.upscaler=10\n"})
    h = draw_state(exe, scratch, "settings-d3d11", d3d, "sheet:settings", rtx)
    check("Use Vulkan" in labels(h), "DLSS chosen on D3D11: a Use Vulkan button")
    nobuild = {"sa.exe": "MZ", "build_info.json": '{"rhi_vulkan": true, "streamline": false}', "sa.ini": "defaults.version=4\n"}
    h = draw_state(exe, scratch, "settings-nobuild", nobuild, "sheet:settings", rtx)
    check("DLSS" not in [lh.shown(x.label) for x in h if x.path == "#gfx-upscaler"], "built without SA_STREAMLINE: no DLSS upscaler")
    # DLSS built in, the DLLs not next to the game: Get DLSS files... (with or without the SDK in deps-nvidia/)
    missing = {"sa.exe": "MZ", "build_info.json": '{"rhi_vulkan": true, "streamline": true}', "sa.ini": "defaults.version=4\n"}
    h = draw_state(exe, scratch, "settings-missing", missing, "sheet:settings", rtx)
    get = lh.find_hit(h, "Get DLSS files...")
    check(get is not None, "DLSS files missing: Get DLSS files...")
    if get is not None:
        # one press on Get DLSS files...: the panel opens (what it is, the licence); Accept and download is never pressed
        h = draw_state(exe, scratch, "settings-get", missing, "sheet:settings", rtx, script=lh.tap(*lh.center(get), 0.6, hover=True))
        have = labels(h)
        check({"Read NVIDIA's DLSS licence", "Read Streamline's licence", "Accept and download (276 MB)",
               "Have the file? Install manually"} <= have, "the panel: both licences, Accept and download, the manual way")
    h = draw_state(exe, scratch, "settings-intel", ready, "sheet:settings", "8086:Intel(R) UHD Graphics 770")
    check("Get DLSS files..." not in labels(h) and "#gfx-renderer" in labels(h), "no RTX card: the renderer row, no Get button")
    h = draw_state(exe, scratch, "setup-game", missing, "setup:game", rtx, size="1100x1100")
    check("Get DLSS files..." in labels(h), "Setup's build step: the optional DLSS row with Get DLSS files...")


def main():
    args = list(sys.argv)
    keep = lh.pop_option(args, "--keep")
    exe = lh.launcher_exe(args)
    scratch = keep or tempfile.mkdtemp(prefix="graphics_check_")
    os.makedirs(scratch, exist_ok=True)
    try:
        model(scratch)
        check_fetch(scratch)
        ui(exe, scratch)
    finally:
        if not keep:
            shutil.rmtree(scratch, ignore_errors=True)
    print("%d failed" % len(failures) if failures else "all checks hold")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
