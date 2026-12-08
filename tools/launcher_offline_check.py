#!/usr/bin/env python3
"""The launcher's Manual setup page (downloads an antivirus or proxy blocks, done by hand), checked headless: no window opens, nothing is
downloaded (the network is never touched), no game, made-up files in a scratch folder.

  * the manifest agrees with the pins in the tools and with docs/OFFLINE_SETUP.md / launcher/model/offline_data.h
    (tools/gen_offline_setup.py --check)
  * `GTASALauncher --offline-test` reads the rows for this computer: with nothing there every needed file is missing; a
    marker the unpack leaves counts as done; a file with a wrong checksum is "found" in the quick look and "wrong" after the full
    check; a file with the right checksum (a test manifest, SA_OFFLINE_MANIFEST) is done; an unpacked folder with the wrong layout is wrong
  * the failure classifier: certificate / TLS / proxy / connection texts and the download codes are "blocked", a compile error and a
    full disk are not, and the entry it names is the right one (CMake, a library, the update)
  * the page draws (hidden screenshots) at 1100x800 and 420x1500 in its states (all missing, some done, a failed download's entry in
    view, the phone-tools group open), the states differ from each other and each is the same twice; a phone's launcher
    (--caps mobile --touch) draws it too; the failed task's card with "Install manually" draws
  * tools/toolchain.py uses an archive saved by hand when its SHA-256 is the pinned one (no network: the address is unreachable),
    ignores one that differs and says where to put it; tools/android_deps.py adopts a GitHub zip of the pinned commit unzipped by hand;
    tools/android_env.py finds an archive saved in env/downloads

Usage:  python3 tools/launcher_offline_check.py [path/to/GTASALauncher] [--keep DIR]
Exit code 0 when everything holds.
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
failures = []
import filehash  # noqa: E402  hex SHA-256 of a file (tools/filehash.py)
import launcher_hits  # noqa: E402  pop_option: --keep DIR


def ok(t):
    print("[ok]   " + t)


def fail(t):
    print("[FAIL] " + t)
    failures.append(t)


def check(cond, text):
    (ok if cond else fail)(text)


def digest(p):
    return filehash.file_hash(p) if os.path.exists(p) else None


def default_launcher():
    for p in (os.path.join(ROOT, "GTASALauncher.app/Contents/MacOS/GTASALauncher"), os.path.join(ROOT, "build/launcher/GTASALauncher"),
              os.path.join(ROOT, "build/launcher/GTASALauncher.exe")):
        if os.path.exists(p):
            return p
    return ""


def rows(out):
    result = {}
    for line in out.splitlines():
        if line.startswith("offline: "):
            head, _, detail = line[len("offline: "):].partition(" | ")
            parts = head.split(" ", 3)
            result[parts[0]] = {"state": parts[1], "required": parts[2] == "required=1", "dir": parts[3][4:] if len(parts) > 3 else "", "detail": detail}
    return result


def main():
    args = sys.argv[1:]
    keep = launcher_hits.pop_option(args, "--keep")
    # 1. the manifest against the tools' pins and the generated files
    r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "gen_offline_setup.py"), "--check"], capture_output=True, text=True)
    check(r.returncode == 0, "manifest, docs/OFFLINE_SETUP.md and launcher/model/offline_data.h agree with the pins: " + (r.stdout + r.stderr).strip()[-160:])

    launcher = args[0] if args else default_launcher()
    work = keep or tempfile.mkdtemp(prefix="sa_offline_")
    os.makedirs(work, exist_ok=True)
    # the launcher finds its source folder from its own resolved path (/var/folders is a link to /private/var/folders on
    # macOS): the scratch paths compared with what it prints are the resolved ones too
    work = os.path.realpath(work)
    python_checks(work)
    if not launcher or not os.path.exists(launcher):
        print("no launcher at %r: only the Python parts ran" % launcher)
        return 2 if failures == [] else 1

    # a scratch "clone": the launcher finds tools/build.py above itself, so its source folder (where deps/ is) is the scratch one
    scratch = os.path.join(work, "clone")
    os.makedirs(os.path.join(scratch, "tools"), exist_ok=True)
    open(os.path.join(scratch, "tools", "build.py"), "w").write("# stand-in\n")
    if ".app/Contents/MacOS" in launcher:
        app = launcher.split(".app/Contents/MacOS")[0] + ".app"
        shutil.copytree(app, os.path.join(scratch, os.path.basename(app)), symlinks=True)
        exe = os.path.join(scratch, os.path.basename(app), "Contents/MacOS", os.path.basename(launcher))
    else:
        exe = os.path.join(scratch, os.path.basename(launcher))
        shutil.copy2(launcher, exe)
    home = os.path.join(work, "home")
    os.makedirs(home, exist_ok=True)
    open(os.path.join(home, "sa-home.json"), "w").write("{}")
    fakehome = os.path.join(work, "fakehome")
    os.makedirs(os.path.join(fakehome, "Downloads"), exist_ok=True)
    env = dict(os.environ, SA_HOME=home, HOME=fakehome, PS2X_HIDDEN="1", SA_UPDATE_CHECK="0", SA_LANG="en", USERPROFILE=fakehome)
    for k in ("SA_BUILD_DIR", "SA_DATA_DIR", "SA_OFFLINE_MANIFEST", "SA_OFFLINE_PLATFORM", "ANDROID_HOME", "ANDROID_SDK_ROOT", "SA_HOME_DEFAULT"):
        env.pop(k, None)

    def run(extra, e=None, timeout=120):
        return subprocess.run([exe] + extra, capture_output=True, text=True, env=e or env, timeout=timeout)

    # 2. the rows, for macOS and Windows entries (SA_OFFLINE_PLATFORM chooses the computer to describe)
    for plat, cmake_marker, ninja_zip in (("macos", "cmake-4.4.5-macos-universal/CMake.app/Contents/bin/cmake", "ninja-mac.zip"),
                                          ("windows", "cmake-4.4.5-windows-x86_64/bin/cmake.exe", "ninja-win.zip")):
        e = dict(env, SA_OFFLINE_PLATFORM=plat)
        r = run(["--offline-test"], e)
        t = rows(r.stdout)
        needed = {k: v for k, v in t.items() if v["required"]}
        check(r.returncode == 0 and len(needed) >= 13 and all(v["state"] == "missing" for v in needed.values()),
              "%s, nothing there: all %d needed entries are missing %s" % (plat, len(needed), [k for k, v in needed.items() if v["state"] != "missing"]))
        outside = [k for k, v in t.items() if not (v["dir"].startswith(home) or v["dir"].startswith(scratch) or v["dir"].startswith(os.path.join(fakehome, "Downloads")))]
        check(not outside, "%s: every folder is inside the data home, the source folder or Downloads %s" % (plat, outside))
        check(t.get("update-release", {}).get("state") == "manual", "%s: the release page is instructions only (manual)" % plat)
        # something there
        bt = os.path.join(home, "build-tools")
        os.makedirs(os.path.join(bt, os.path.dirname(cmake_marker)), exist_ok=True)
        open(os.path.join(bt, cmake_marker), "w").write("x")
        open(os.path.join(bt, ninja_zip), "wb").write(b"not the real ninja")
        os.makedirs(os.path.join(scratch, "deps", "zlib"), exist_ok=True)
        open(os.path.join(scratch, "deps", "zlib", "CMakeLists.txt"), "w").write("# zlib\n")
        os.makedirs(os.path.join(scratch, "deps", "fmt"), exist_ok=True)
        open(os.path.join(scratch, "deps", "fmt", "README.md"), "w").write("the inner folder was not opened\n")
        quick = rows(run(["--offline-test"], e).stdout)
        full = rows(run(["--offline-test", "--offline-full"], e).stdout)
        cm, nj = "cmake-" + plat, "ninja-" + plat
        check(quick[cm]["state"] == "done" and full[cm]["state"] == "done", "%s: the unpacked CMake marker counts as done" % plat)
        check(quick[nj]["state"] == "found" and full[nj]["state"] == "wrong" and "sha256 differs" in full[nj]["detail"],
              "%s: a file with another checksum is 'found' in the quick look and 'wrong' after Check (%s)" % (plat, full[nj]["detail"][:40]))
        check(quick["lib-zlib"]["state"] == "done", "%s: a library folder with its CMakeLists.txt is done" % plat)
        check(quick["lib-fmt"]["state"] == "wrong" and "inner folder" in quick["lib-fmt"]["detail"], "%s: a library folder with the wrong layout is wrong, and says what to do" % plat)
        shutil.rmtree(bt)
        shutil.rmtree(os.path.join(scratch, "deps"))

    # a test manifest: a file with the right checksum is done, with another it is wrong, a missing one is missing, a pattern name matches a file
    good = b"manual setup test file\n"
    mani = {"version": 1, "entries": [
        {"id": "t-good", "group": "tools", "title": "T good", "why": "w", "needs": "n", "url": "https://example.com/good.bin", "filename": "good.bin",
         "sha256": hashlib.sha256(good).hexdigest(), "size": 0, "approx": False, "targetDir": "{build}/build-tools", "marker": "good-unpacked/x",
         "kind": "archive", "extractSteps": "s", "platforms": ["windows", "macos", "linux"], "required": True},
        {"id": "t-bad", "group": "tools", "title": "T bad", "why": "w", "needs": "n", "url": "https://example.com/bad.bin", "filename": "bad.bin",
         "sha256": hashlib.sha256(good).hexdigest(), "size": 0, "approx": False, "targetDir": "{build}/build-tools", "marker": "bad-unpacked/x",
         "kind": "archive", "extractSteps": "s", "platforms": ["windows", "macos", "linux"], "required": True},
        {"id": "t-none", "group": "tools", "title": "T none", "why": "w", "needs": "n", "url": "https://example.com/none.bin", "filename": "none.bin",
         "sha256": "", "size": 0, "approx": False, "targetDir": "{build}/build-tools", "marker": "none-unpacked/x",
         "kind": "archive", "extractSteps": "s", "platforms": ["windows", "macos", "linux"], "required": True},
        {"id": "t-pattern", "group": "phone", "title": "T pattern", "why": "w", "needs": "n", "url": "https://example.com/p", "filename": "OpenJDK17U-jdk_*_hotspot_*.zip",
         "sha256": "", "size": 0, "approx": False, "targetDir": "{android}/env/downloads", "marker": "../jdk", "kind": "archive", "extractSteps": "s",
         "platforms": ["windows", "macos", "linux"], "required": False}]}
    mfile = os.path.join(work, "manifest.json")
    json.dump(mani, open(mfile, "w"))
    bt = os.path.join(home, "build-tools")
    os.makedirs(bt, exist_ok=True)
    open(os.path.join(bt, "good.bin"), "wb").write(good)
    open(os.path.join(bt, "bad.bin"), "wb").write(good + b"cut off or replaced")
    dl = os.path.join(home, "android", "env", "downloads")
    os.makedirs(dl, exist_ok=True)
    open(os.path.join(dl, "OpenJDK17U-jdk_aarch64_mac_hotspot_17.0.99.zip"), "wb").write(b"zip")
    e = dict(env, SA_OFFLINE_MANIFEST=mfile)
    t = rows(run(["--offline-test", "--offline-full"], e).stdout)
    check(t.get("t-good", {}).get("state") == "done" and "matches" in t["t-good"]["detail"], "a file with the pinned checksum is done")
    check(t.get("t-bad", {}).get("state") == "wrong", "a file with another checksum is wrong")
    check(t.get("t-none", {}).get("state") == "missing", "a file that is not there is missing")
    check(t.get("t-pattern", {}).get("state") == "done", "a name that varies (a JDK) is found by its shape")
    open(os.path.join(bt, "none.bin"), "wb").write(b"x")
    t2 = rows(run(["--offline-test"], e).stdout)
    check(t2["t-none"]["state"] == "done", "a file with no published checksum is done once it is there")
    t3 = rows(run(["--offline-test"], e).stdout)
    check(t3["t-good"]["state"] == "found", "the quick look does not hash: a file with a checksum is only 'found'")
    shutil.rmtree(bt)

    # 3. the failure classifier
    cases = [
        ("download_failed", "CMake 3.21 or newer not found, and downloading it failed (<urlopen error [SSL: CERTIFICATE_VERIFY_FAILED] certificate verify failed>)", "", "macos", 1, "cmake-macos"),
        ("no_cmake", "Ninja 1.10 or newer not found, and downloading it failed (<urlopen error [Errno 8] nodename nor servname provided>)", "", "windows", 1, "ninja-windows"),
        ("download_failed", "llvm-mingw (clang 19 or newer) not found, and downloading it failed (timed out)", "", "windows", 1, "llvm-mingw"),
        ("configure_failed", "CMake configure failed", "-- Populating zlib\nfatal: unable to access 'https://github.com/madler/zlib.git/': SSL certificate problem: unable to get local issuer certificate\n", "macos", 1, "lib-zlib"),
        ("download_failed", "git clone of https://github.com/fmtlib/fmt.git 12.1.0 failed", "", "linux-x86_64", 1, "lib-fmt"),
        ("update_download", "curl failed (60): curl: (60) SSL certificate problem: unable to get local issuer certificate", "", "macos", 1, "update-release"),
        ("update_download", "curl failed (6): Could not resolve host: api.github.com", "", "android", 1, "phone-app-update"),
        ("dependency_failed", "could not fetch SDL (git fetch failed): check the network connection", "", "windows", 1, ""),
        ("sdk_package_failed", "an Android tool didn't install", "downloading Gradle failed", "linux-x86_64", 1, "android-gradle"),
        ("build_failed", "the build failed", "error: expected ';' after expression\nfoo.cpp:12", "macos", 0, ""),
        ("disk_full", "no space left on device", "while writing: SSL write error", "macos", 0, ""),
        ("build_failed", "the build failed", "bitmaps.cpp:3: error: use of undeclared identifier", "macos", 0, ""),
    ]
    for code, msg, log, plat, blocked, entry in cases:
        o = run(["--offline-test", "--offline-classify", code, msg, log], dict(env, SA_OFFLINE_PLATFORM=plat)).stdout
        line = [l for l in o.splitlines() if l.startswith("offline-classify:")]
        got = line[0] if line else o[-100:]
        check(got == "offline-classify: blocked=%d entry=%s" % (blocked, entry), "classify %s on %s -> %s" % (code, plat, got.replace("offline-classify: ", "")))

    # 4. the page and the failure card, drawn
    shots = {}
    manifest_free = dict(env)
    for p in (os.path.join(scratch, "deps"),):
        shutil.rmtree(p, ignore_errors=True)

    def shot(name, size, screen, extra=(), e=None, demo=None):
        out = os.path.join(work, "%s_%s.png" % (name, size))
        cmd = ["--screenshot", out, "--screen", screen, "--size", size] + list(extra) + (["--demo", demo] if demo else [])
        r = run(cmd, e or manifest_free)
        if not os.path.exists(out):  # (a task screen exits 1 when its demo task failed)
            fail("screenshot %s %s: %s" % (name, size, (r.stderr or r.stdout)[-200:]))
        shots[(name, size)] = digest(out)
        return out

    mac = dict(manifest_free, SA_OFFLINE_PLATFORM="windows")  # the longest list (the compiler too), the same on any computer
    for size in ("1100x800", "420x1500"):
        shot("missing", size, "sheet:offline", e=mac)
        shot("missing2", size, "sheet:offline", e=mac)
        # some done: the unpacked marker of the CMake and Ninja, a library folder, FFmpeg's file
        bt = os.path.join(home, "build-tools")
        for marker in ("cmake-4.4.5-windows-x86_64/bin/cmake.exe", "ninja-1.13.2/ninja.exe"):
            os.makedirs(os.path.join(bt, os.path.dirname(marker)), exist_ok=True)
            open(os.path.join(bt, marker), "w").write("x")
        os.makedirs(os.path.join(scratch, "deps", "zlib"), exist_ok=True)
        open(os.path.join(scratch, "deps", "zlib", "CMakeLists.txt"), "w").write("x")
        os.makedirs(os.path.join(scratch, "deps", "fmt"), exist_ok=True)
        open(os.path.join(scratch, "deps", "fmt", "README.md"), "w").write("x")
        open(os.path.join(bt, "llvm-mingw-20261020-ucrt-x86_64.zip"), "wb").write(b"cut-off download")
        shot("some", size, "sheet:offline", e=mac)
        shot("blocked", size, "sheet:offline-blocked", e=mac)
        shot("phonegroup", size, "sheet:offline-phone", e=mac)
        shutil.rmtree(bt)
        shutil.rmtree(os.path.join(scratch, "deps"))
        names = ("missing", "some", "blocked", "phonegroup")
        same = [(a, b) for i, a in enumerate(names) for b in names[i + 1:] if shots[(a, size)] == shots[(b, size)]]
        check(not same and None not in {shots[(n, size)] for n in names},
              "the page draws and its %d states differ at %s %s" % (len(names), size, same))
        check(shots[("missing", size)] == shots[("missing2", size)], "the same page twice is the same picture at " + size)
    out = shot("phone", "420x1500", "sheet:offline", extra=["--caps", "mobile", "--touch"])
    other = shot("phone_other", "420x1500", "sheet:settings", extra=["--caps", "mobile", "--touch"])
    check(shots[("phone", "420x1500")] and shots[("phone", "420x1500")] != shots[("phone_other", "420x1500")], "a phone's launcher (--caps mobile --touch) draws the page")
    for size in ("1100x800", "420x1500"):
        shot("task_blocked", size, "task", demo="errorblocked")
        shot("task_plain", size, "task", demo="error")
        check(shots[("task_blocked", size)] and shots[("task_blocked", size)] != shots[("task_plain", size)],
              "a failed download's card (blocked) differs from a plain failure's at " + size)
    if keep:
        print("screenshots in " + work)
    else:
        shutil.rmtree(work, ignore_errors=True)
    print("%d check(s) failed" % len(failures) if failures else "all checks passed")
    return 1 if failures else 0


def python_checks(work):
    import importlib
    scratch = tempfile.mkdtemp(prefix="sa_offline_py_", dir=work)
    env_keep = dict(os.environ)
    os.environ["SA_HOME"] = os.path.join(scratch, "home")
    os.makedirs(os.environ["SA_HOME"], exist_ok=True)
    open(os.path.join(os.environ["SA_HOME"], "sa-home.json"), "w").write("{}")
    os.environ["SA_BUILD_DIR"] = os.path.join(scratch, "build")
    os.environ.pop("SA_PROGRESS", None)
    try:
        tc = importlib.import_module("toolchain")
        # toolchain: an archive saved by hand is used (the address cannot be reached: the network is never needed)
        prog = "ninja.exe" if os.name == "nt" else "ninja"
        zpath = os.path.join(scratch, "ninja-test.zip")
        with zipfile.ZipFile(zpath, "w") as z:
            z.writestr(prog, "#!/bin/sh\necho 1.13.2\n")
        sha = hashlib.sha256(open(zpath, "rb").read()).hexdigest()
        url = "http://127.0.0.1:9/never/ninja-test.zip"
        downloads = {"test-key": (url, sha, "ninja-test")}
        tc.download_platform = lambda: "test-key"
        tc.TOOLS_DIR = os.path.join(scratch, "build", "build-tools")
        os.makedirs(tc.TOOLS_DIR)
        shutil.copy2(zpath, os.path.join(tc.TOOLS_DIR, "ninja-test.zip"))
        got = tc._download_tool("Ninja", downloads, lambda p: (1, 13), (1, 10), ["ninja"])
        check(os.path.isfile(got) and os.path.dirname(got).endswith("ninja-test"), "toolchain: the archive saved by hand was unpacked (no network): " + os.path.basename(got))
        # a file that is not the pinned one: ignored, the download is tried, fails, and the message says where to put the file
        shutil.rmtree(os.path.join(tc.TOOLS_DIR, "ninja-test"))
        with open(os.path.join(tc.TOOLS_DIR, "ninja-test.zip"), "wb") as f:
            f.write(b"a web page the proxy sent")
        try:
            tc._download_tool("Ninja", downloads, lambda p: (1, 13), (1, 10), ["ninja"])
            fail("toolchain: a file with another checksum was used")
        except SystemExit as e:
            msg = str(e)
            check("OFFLINE_SETUP" in msg and "ninja-test.zip" in msg and tc.TOOLS_DIR in msg, "toolchain: a blocked download says which file to save where (Manual setup, docs/OFFLINE_SETUP.md)")
        # android_deps: a GitHub zip of the pinned commit unzipped by hand
        os.environ["SA_HOME"] = os.path.join(scratch, "home")
        ad = importlib.import_module("android_deps")
        pins = importlib.import_module("android_pins")
        url_, tag, commit = pins.SOURCES["zlib"]
        deps = os.path.join(ad.OUT, "deps")
        os.makedirs(os.path.join(deps, "zlib-" + commit))
        open(os.path.join(deps, "zlib-" + commit, "zlib.h"), "w").write("x")
        found = ad.find("zlib", commit)
        check(found and os.path.basename(found) == "zlib-" + commit[:12] and ad.commit_of(found) == commit, "android_deps: a zip unzipped by hand is adopted at its commit")
        # android_env: a command-line tools archive saved in env/downloads
        ae = importlib.import_module("android_env")
        os.makedirs(os.path.join(ae.ENV, "downloads"), exist_ok=True)
        open(os.path.join(ae.ENV, "downloads", "commandlinetools-mac-9999999_latest.zip"), "wb").write(b"zip")
        check(ae.by_hand("commandlinetools-mac-*_latest.zip") and ae.by_hand("commandlinetools-win-*_latest.zip") is None, "android_env: an archive saved in env/downloads is found by its shape")
    finally:
        os.environ.clear()
        os.environ.update(env_keep)


if __name__ == "__main__":
    sys.exit(main())
