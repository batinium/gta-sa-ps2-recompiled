#!/usr/bin/env python3
"""The launcher's SDL3 backend, checked on a Mac: no window, no phone.

Builds the launcher twice in a scratch folder (the native backend and LAUNCHER_BACKEND=sdl3; nothing in the repository
root is touched), runs both with SDL_VIDEODRIVER=dummy (nothing is shown) and checks:

  * the sdl3 build's --self-test passes and carries the bundled UI font; `--hidden --quit-after 3` runs its frame loop
  * screenshots of the same screens are byte-identical between the two backends (screenshots do not use the window, so
    this holds the shared code to one picture whichever backend it is linked to)
  * a scripted finger sent as SDL_EVENT_FINGER_* through SDL's event queue (--sdl-test-script) gives the same picture as
    the native path's --touch-script (the mouse as a finger), and not the picture of no finger at all
  * system_ios.mm, system_sdl_common.cpp and platform_sdl3.cpp compile against the iPhone simulator SDK, and
    system_android.cpp / system_sdl_common.cpp / platform_sdl3.cpp against the Android NDK when one is installed

Usage:  python3 tools/launcher_sdl3_check.py [--keep] [--glslang PATH --spirv-cross PATH] [--sdl-source DIR]
                                             [--native-exe PATH]
  --keep          leave the scratch folder (its path is printed) instead of deleting it
  --glslang, --spirv-cross   the shader compilers (default: tools/shader_tools.py finds or builds them)
  --sdl-source    an SDL3 source folder of the pinned tag (default: deps/sdl3 or a build/*/_deps/sdl3-src that exists)
  --native-exe    a native launcher to compare with, instead of building one (it must sit in a folder with tools/)
Exit code 0 when everything holds (2: not a Mac, or a build failed).
"""
import argparse
import glob
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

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


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def build(scratch, name, extra, env, shader_defines):
    """Configure + build one launcher into scratch/<name>; returns the folder with the app (and tools/ beside it)."""
    import toolchain as tc
    build_dir = os.path.join(scratch, name + "-build")
    out = os.path.join(scratch, name)
    os.makedirs(out, exist_ok=True)
    for link in ("tools", "src", "VERSION", "README.md"):  # the app finds its source next to itself
        if not os.path.exists(os.path.join(out, link)):
            os.symlink(os.path.join(ROOT, link), os.path.join(out, link))
    cmd = ["cmake", "-S", os.path.join(ROOT, "launcher"), "-B", build_dir, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
           "-DSA_LAUNCHER_OUTPUT_DIR=" + out] + tc.launcher_compiler_defines(env) + tc.python_defines() + shader_defines + extra
    for step, c in (("configure", cmd), ("build", ["cmake", "--build", build_dir])):
        r = subprocess.run(c, env=env, capture_output=True, text=True)
        log = os.path.join(scratch, "%s-%s.log" % (name, step))
        with open(log, "w") as f:
            f.write(r.stdout + r.stderr)
        warnings = [l for l in (r.stdout + r.stderr).splitlines() if "warning:" in l and "_deps" not in l]
        if r.returncode != 0:
            print((r.stdout + r.stderr)[-3000:])
            print("%s %s failed (log %s)" % (name, step, log))
            return None
        if step == "build" and not check(not warnings, "%s: 0 warnings in the launcher's code" % name):
            print("\n".join(warnings[:10]))
    return out


def offline_sources(scratch):
    """Point the disconnected SDL build at the native launcher's pinned sources."""
    args = []
    for dep in ("rcheevos", "libchdr"):
        for path in (os.path.join(ROOT, "deps", dep), os.path.join(scratch, "native-build", "_deps", dep + "-src"),
                     os.path.join(ROOT, "build", "launcher", "_deps", dep + "-src")):
            if os.path.isdir(path):
                args.append("-DFETCHCONTENT_SOURCE_DIR_" + dep.upper() + "=" + path)
                break
    return args


def exe_of(folder):
    return os.path.join(folder, "GTASALauncher.app", "Contents", "MacOS", "GTASALauncher")


def run(exe, args, env, timeout=180):
    return subprocess.run([exe] + args, env=env, capture_output=True, text=True, timeout=timeout)


def shot(exe, env, path, args):
    r = run(exe, ["--screenshot", path] + args, env)
    if r.returncode != 0 or not os.path.isfile(path):
        failures.append("screenshot %s failed (%d): %s" % (os.path.basename(path), r.returncode, (r.stdout + r.stderr)[-300:]))
        return None
    return sha(path)


def compile_checks(sdl_source):
    """Syntax-only compiles of the phone files for the iOS simulator SDK and, when installed, the Android NDK."""
    flags = ["-fsyntax-only", "-Wall", "-Wextra", "-std=c++20", "-I" + os.path.join(ROOT, "launcher"),
             "-I" + os.path.join(ROOT, "src"), "-I" + os.path.join(sdl_source, "include")]  # the launcher target's folders
    ios = ["xcrun", "--sdk", "iphonesimulator", "clang++", "-arch", "arm64", "-mtargetos=ios15.0-simulator"]
    if subprocess.run(["xcrun", "--sdk", "iphonesimulator", "--show-sdk-path"], capture_output=True).returncode != 0:
        print("skip  iOS SDK: no iPhone simulator SDK (Xcode)")
    else:
        for f, extra in (("launcher/model/system_ios.mm", ["-x", "objective-c++", "-fobjc-arc"]),
                         ("launcher/model/system_sdl_common.cpp", []), ("launcher/platform/platform_sdl3.cpp", [])):
            r = subprocess.run(ios + flags + extra + [os.path.join(ROOT, f)], capture_output=True, text=True)
            check(r.returncode == 0 and "warning:" not in r.stderr, "%s compiles for the iOS simulator SDK" % f)
            if r.returncode != 0 or "warning:" in r.stderr:
                print(r.stderr[:1500])

    sdk = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT") or os.path.expanduser("~/Library/Android/sdk")
    ndks = sorted(glob.glob(os.path.join(sdk, "ndk", "*")))
    wanted = [n for n in ndks if os.path.basename(n) == "28.2.13676358"]  # tools/android.py's
    clang = None
    for ndk in wanted or ndks[::-1]:
        c = os.path.join(ndk, "toolchains", "llvm", "prebuilt", "darwin-x86_64", "bin", "clang++")
        if os.path.isfile(c):
            clang, ndk_name = c, os.path.basename(ndk)
            break
    if not clang:
        print("skip  Android NDK: none under %s (sdkmanager \"ndk;28.2.13676358\")" % sdk)
        return
    base = [clang, "--target=aarch64-linux-android24"] + flags
    for f in ("launcher/model/system_android.cpp", "launcher/model/system_sdl_common.cpp", "launcher/platform/platform_sdl3.cpp"):
        src = os.path.join(ROOT, f)
        r = subprocess.run(base + [src], capture_output=True, text=True)
        note = ""
        if r.returncode != 0 and "u8string" in r.stderr:
            # an NDK before 26 has a libc++ whose paths lack char8_t: model/system.h (shared with the desktop) needs the
            # NDK the repository pins; check the rest of the file against a copy of system.h that does not
            with tempfile.TemporaryDirectory() as tmp:
                text = open(os.path.join(ROOT, "launcher", "model", "system.h")).read()
                text = text.replace("const std::u8string u = p.u8string();", "const std::string u = p.string();")
                text = text.replace("return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));", "return std::filesystem::path(utf8);")
                os.makedirs(os.path.join(tmp, "model"))
                open(os.path.join(tmp, "model", "system.h"), "w").write(text)
                shutil.copy(src, os.path.join(tmp, "model"))
                r = subprocess.run(base + ["-I" + tmp, os.path.join(tmp, "model", os.path.basename(src))], capture_output=True, text=True)
                note = " (system.h's char8_t paths patched: NDK %s is older than the pinned 28.2)" % ndk_name
        check(r.returncode == 0 and "warning:" not in r.stderr, "%s compiles for the Android NDK%s" % (f, note))
        if r.returncode != 0 or "warning:" in r.stderr:
            print(r.stderr[:1500])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--glslang")
    ap.add_argument("--spirv-cross")
    ap.add_argument("--sdl-source")
    ap.add_argument("--native-exe")
    a = ap.parse_args()
    if sys.platform != "darwin":
        print("this check runs on macOS (the SDL3 backend is built there so far)")
        return 2
    sdl = sa_paths.sdl3_source(a.sdl_source)  # also a worktree's main checkout's CMake download
    if not sdl:
        print("no SDL3 source found (deps/sdl3, build/*/_deps/sdl3-src): build the game once, or pass --sdl-source")
        return 2

    import toolchain as tc
    env = tc.build_env()
    if a.glslang and a.spirv_cross:
        shader_defines = ["-DSA_GLSLANG=" + a.glslang, "-DSA_SPIRV_CROSS=" + a.spirv_cross]
    else:
        import shader_tools
        shader_defines = shader_tools.cmake_defines(env)

    run_env = dict(os.environ, SDL_VIDEODRIVER="dummy", SA_UPDATE_CHECK="0")
    scratch = tempfile.mkdtemp(prefix="sa_sdl3_")
    run_env["SA_HOME"] = os.path.join(scratch, "home")
    print("scratch folder:", scratch)
    try:
        sys.path.insert(0, HERE)
        from slots import acquire
        acquire("build")
        native = None
        if a.native_exe:
            native = a.native_exe
        else:
            folder = build(scratch, "native", [], env, shader_defines)
            native = exe_of(folder) if folder else None
        folder = build(scratch, "sdl3", ["-DLAUNCHER_BACKEND=sdl3", "-DFETCHCONTENT_SOURCE_DIR_SDL3=" + sdl,
                                        "-DFETCHCONTENT_FULLY_DISCONNECTED=ON"] + offline_sources(scratch), env, shader_defines)
        sdl3 = exe_of(folder) if folder else None
        if not native or not sdl3:
            return 2

        r = run(sdl3, ["--self-test"], run_env)
        check(r.returncode == 0 and "self-test ok" in r.stdout, "sdl3 --self-test passes")
        check("bundled UI font: Inter" in r.stdout, "sdl3 build carries the bundled UI font")
        r = run(sdl3, ["--hidden", "--quit-after", "3"], run_env)
        check(r.returncode == 0 and "frames drawn" in r.stdout, "sdl3 --hidden --quit-after 3 runs its frame loop (hidden window, dummy driver)")

        phone = ["--caps", "mobile", "--touch", "--viewport", "390x844", "--safe-area", "47,0,34,0", "--scale", "2"]
        pictures = [
            ("desktop home", ["--screen", "home", "--demo", "ready", "--viewport", "900x600"]),
            ("desktop mods", ["--screen", "mods", "--demo", "mods", "--viewport", "900x600"]),
            ("phone home", phone + ["--screen", "home", "--demo", "ready"]),
            ("phone mods", phone + ["--screen", "mods", "--demo", "mods", "--wait", "1"]),
            ("phone settings", phone + ["--screen", "sheet:settings"]),
        ]
        for name, args in pictures:
            h1 = shot(native, run_env, os.path.join(scratch, "n.png"), args)
            h2 = shot(sdl3, run_env, os.path.join(scratch, "s.png"), args)
            check(h1 is not None and h1 == h2, "%s: the same picture from both backends" % name)

        # the finger rests 0.3 s before it lifts: no fling, so both input paths end on the same offset (a fling's length depends on
        # how the frames split the moves, which differs between the simulated mouse and the queued SDL fingers: not comparable)
        script = "d:200,600@0.4;m:200,500@0.45;m:200,330@0.5;u:200,330@0.8"
        flick = "d:200,600@0.4;m:200,500@0.45;m:200,330@0.5;u:200,300@0.53"
        base = ["--caps", "mobile", "--touch", "--screen", "mods", "--demo", "mods", "--viewport", "390x844", "--ui-size", "150", "--wait", "3"]
        none = shot(sdl3, run_env, os.path.join(scratch, "none.png"), base)
        mouse = shot(native, run_env, os.path.join(scratch, "mouse.png"), base + ["--touch-script", script])
        finger = shot(sdl3, run_env, os.path.join(scratch, "finger.png"), base + ["--sdl-test-script", script])
        # fed fingers alone make the pointer a finger: no --touch needed for the SDL path
        bare = shot(sdl3, run_env, os.path.join(scratch, "bare.png"),
                    ["--caps", "mobile"] + base[2:] + ["--sdl-test-script", script])
        check(none is not None and finger is not None and finger != none, "the SDL finger scrolls the Mods list (the picture moved)")
        check(finger is not None and finger == mouse, "SDL_EVENT_FINGER_* gives the picture of the native --touch-script")
        check(bare is not None and bare == finger, "a fed finger alone (no --touch) is a finger as well")
        flung = shot(sdl3, run_env, os.path.join(scratch, "flick.png"), base + ["--sdl-test-script", flick])
        check(flung is not None and flung != none, "a flicked SDL finger moves the Mods list too (the fling is not compared pixel by pixel)")
        r = run(native, ["--screenshot", os.path.join(scratch, "x.png"), "--sdl-test-script", script], run_env)
        check(r.returncode == 2 and "SDL3 backend" in r.stderr, "the native build refuses --sdl-test-script with a message")

        compile_checks(sdl)
    finally:
        if a.keep:
            print("kept:", scratch)
        else:
            shutil.rmtree(scratch, ignore_errors=True)
    print("\n%s" % ("all checks passed" if not failures else "%d check(s) FAILED" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
