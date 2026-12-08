#!/usr/bin/env python3
"""The launcher inside the iOS app, checked on a Mac without a phone and without a window (docs/LAUNCHER.md "In an app").

Builds the launcher as the iOS library (sa_launcher: SDL3 backend, Metal, the phone's set) and a tiny test host app around
it (tests/ios_launcher_host: the app's own shim files, not the game) for the iPhone simulator SDK in a scratch folder
(nothing in the repository is touched), and checks:

  * both build warning-free
  * the library exports sa_launcher_run and sa_ios_fix_sdl_view_frame (the game calls it too), nothing else: the
    launcher's C++ names stay out of the game's link
  * (--run) the host runs in a simulator device made for the check, never shown (no Simulator.app, no window): the
    launcher starts on Metal, a screenshot of Home is taken, the log has no crash and the host exits; the device is
    deleted again. A finger can be sent with --tap x,y@seconds (0..1 of the screen), e.g. Play, with --disc PATH named
    as the disc to find (read in place from the Mac's disk, not copied)

Usage:  python3 tools/ios_launcher_check.py [--keep] [--run] [--disc ISO] [--tap X,Y@S ...] [--shots DIR]
                                            [--seconds N] [--device "iPhone 17 Pro"] [--sdl-source DIR]
Exit code 0 when everything holds (2: not a Mac / no iOS SDK / a build failed).
"""
import argparse
import glob
import os
import plistlib
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import sa_paths  # noqa: E402  sdl3_source

failures = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)
    return ok


def sh(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def build_host(scratch, sdl, env, shader_defines):
    import toolchain as tc
    tree = os.path.join(scratch, "host-build")
    cmd = ["cmake", "-S", os.path.join(ROOT, "tests", "ios_launcher_host"), "-B", tree, "-G", "Ninja",
           "-DCMAKE_SYSTEM_NAME=iOS", "-DCMAKE_OSX_SYSROOT=iphonesimulator", "-DCMAKE_OSX_ARCHITECTURES=arm64",
           "-DCMAKE_OSX_DEPLOYMENT_TARGET=16.0", "-DCMAKE_BUILD_TYPE=Release", "-DFETCHCONTENT_SOURCE_DIR_SDL3=" + sdl,
           "-DFETCHCONTENT_FULLY_DISCONNECTED=ON"] + tc.python_defines() + shader_defines
    for step, c in (("configure", cmd), ("build", ["cmake", "--build", tree])):
        r = subprocess.run(c, env=env, capture_output=True, text=True)
        log = os.path.join(scratch, "host-%s.log" % step)
        with open(log, "w") as f:
            f.write(r.stdout + r.stderr)
        if r.returncode != 0:
            print((r.stdout + r.stderr)[-3000:])
            print("host %s failed (log %s)" % (step, log))
            return None
        if step == "build":
            warnings = [l for l in (r.stdout + r.stderr).splitlines() if "warning:" in l and "_deps" not in l]
            check(not warnings, "the launcher library and the test host build with 0 warnings")
            print("\n".join(warnings[:10]))
    return tree


def exported(tree):
    lib = glob.glob(os.path.join(tree, "launcher", "libsa_launcher.a"))[0]
    out = sh(["nm", "-gU", lib]).stdout.splitlines()
    return [l.split()[-1] for l in out if len(l.split()) == 3]


def simulator_run(a, app, scratch):
    """Make a device, boot it (no UI), install, run, photograph, remove."""
    runtimes = sh(["xcrun", "simctl", "list", "runtimes", "available"]).stdout
    runtime = None
    for line in runtimes.splitlines():
        if line.startswith("iOS") and "com.apple.CoreSimulator.SimRuntime" in line:
            runtime = line.split()[-1]
    if not runtime:
        print("no iOS simulator runtime installed")
        return
    name = "sa-launcher-check-%d" % os.getpid()
    udid = sh(["xcrun", "simctl", "create", name, a.device, runtime]).stdout.strip()
    if not check(bool(udid) and "-" in udid, "a simulator device was made (%s, %s)" % (a.device, runtime.split(".")[-1])):
        return
    try:
        sh(["xcrun", "simctl", "boot", udid])
        sh(["xcrun", "simctl", "bootstatus", udid, "-b"], timeout=300)
        r = sh(["xcrun", "simctl", "install", udid, app])
        if not check(r.returncode == 0, "the host installs in the simulator: " + r.stderr.strip()[:200]):
            return
        env = dict(os.environ)
        if a.disc:
            env["SIMCTL_CHILD_SA_ISO"] = a.disc
        if a.tap:
            env["SIMCTL_CHILD_SA_HOST_TAPS"] = ";".join(a.tap)
        out = os.path.join(scratch, "host.out")
        r = subprocess.run(["xcrun", "simctl", "launch", "--terminate-running-process", "--stdout=" + out, "--stderr=" + out,
                            udid, "io.example.launcherhost"], env=env, capture_output=True, text=True)
        check(r.returncode == 0, "the host starts: " + (r.stdout + r.stderr).strip()[:200])
        shots = a.shots or scratch
        os.makedirs(shots, exist_ok=True)
        begin = time.time()
        taken = 0
        while time.time() - begin < a.seconds:
            time.sleep(min(2.0, max(0.5, a.seconds / 4)))
            taken += 1
            sh(["xcrun", "simctl", "io", udid, "screenshot", os.path.join(shots, "launcher-%d.png" % taken)])
        container = sh(["xcrun", "simctl", "get_app_container", udid, "io.example.launcherhost", "data"]).stdout.strip()
        log = ""
        for p in (os.path.join(container, "Documents", "logs", "game.log"), out):
            if os.path.isfile(p):
                log += open(p, errors="replace").read()
        print("---- host log ----\n" + log[-2500:] + "\n------------------")
        check("[host] start" in log, "the host's start-up ran")
        check("SDL could not" not in log and "launcher could not start" not in log, "the launcher started")
        check("crash" not in log.lower() and "Fatal" not in log, "no crash in the log")
        if a.tap:
            check("returned play=1" in log, "a tap on Play handed over (play=1) and the launcher returned")
            check("the game's window after the launcher: made" in log, "SDL still makes the game's window after the launcher")
        print("screenshots in " + shots)
    finally:
        sh(["xcrun", "simctl", "terminate", udid, "io.example.launcherhost"])
        sh(["xcrun", "simctl", "shutdown", udid])
        sh(["xcrun", "simctl", "delete", udid])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--run", action="store_true", help="run the host in a simulator device made for the check")
    ap.add_argument("--disc", help="a disc image the launcher finds (SA_ISO), read in place")
    ap.add_argument("--tap", action="append", help="x,y@seconds: a finger, 0..1 of the screen")
    ap.add_argument("--shots", help="where the screenshots go (default: the scratch folder)")
    ap.add_argument("--seconds", type=float, default=12, help="how long the host runs before the log is read")
    ap.add_argument("--device", default="iPhone 17 Pro", help="the simulator model to make")
    ap.add_argument("--sdl-source")
    a = ap.parse_args()
    if sys.platform != "darwin":
        print("this check runs on macOS")
        return 2
    if sh(["xcrun", "--sdk", "iphonesimulator", "--show-sdk-path"]).returncode != 0:
        print("no iPhone simulator SDK (Xcode with the iOS platform)")
        return 2
    sdl = sa_paths.sdl3_source(a.sdl_source, default_too=False)  # --sdl-source given: not deps/sdl3
    if not sdl:
        print("no SDL3 source found (deps/sdl3, build/*/_deps/sdl3-src): build the game once, or pass --sdl-source")
        return 2
    import shader_tools
    import toolchain as tc
    env = tc.build_env()
    from slots import acquire
    acquire("build")
    scratch = tempfile.mkdtemp(prefix="sa_ioslauncher_")
    print("scratch folder:", scratch)
    try:
        tree = build_host(scratch, sdl, env, shader_tools.cmake_defines(env))
        if not tree:
            return 2
        symbols = exported(tree)
        check(sorted(symbols) == ["_sa_ios_fix_sdl_view_frame", "_sa_launcher_run"],
              "the library exports only sa_launcher_run and the iPad view fix the game calls (%s)" % ", ".join(symbols[:5]))
        apps = glob.glob(os.path.join(tree, "LauncherHost.app"))
        if not check(len(apps) == 1, "the host app is built"):
            return 2
        app = apps[0]
        if sh(["codesign", "--force", "--sign", "-", "--timestamp=none", app]).returncode != 0:
            failures.append("codesign")
        info = plistlib.load(open(os.path.join(app, "Info.plist"), "rb"))
        check(info.get("CFBundleIdentifier") == "io.example.launcherhost", "the host's Info.plist is the test's own (not the game's app id)")
        if a.run:
            simulator_run(a, app, scratch)
    finally:
        if a.keep:
            print("kept:", scratch)
        else:
            shutil.rmtree(scratch, ignore_errors=True)
    print("%d failure(s)" % len(failures) if failures else "all checks passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
