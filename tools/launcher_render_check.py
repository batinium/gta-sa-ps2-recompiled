#!/usr/bin/env python3
"""The launcher's renderers on a computer, without a phone or a window (docs/LAUNCHER.md "Renderers").

  * offscreen: the same screen drawn twice is the same picture, byte for byte, and a window of any size (portrait,
    landscape, tablet, with a notch) is drawn at exactly that size - the viewport is the window's pixels, never a
    fixed one
  * Android: render/vulkan/renderer_vulkan.cpp compiles for arm64 Android with the NDK's own Vulkan headers and clang
    (-Wall -Wextra -Werror; the SPIR-V is a stub: only the code is checked)
  * iOS: render/metal/renderer_metal.mm compiles for the iOS simulator and for a device (iOS 16, ARC), and the MSL of
    ui.hlsl (the one the macOS launcher compiles when it starts) compiles with Apple's offline `metal` for both

Usage:  python3 tools/launcher_render_check.py [path/to/GTASALauncher] [--skip-compile]
        (the launcher: GTASALauncher.app in the repository root on macOS). A toolchain that is not installed (NDK, Xcode's
        iOS SDK, the MSL headers of a launcher build) is reported as skipped, not as a failure.
Exit code 0 when everything that could run holds.
"""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

failures = []
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pngio  # noqa: E402  PNG size (tools/pngio.py)
OUT = tempfile.mkdtemp(prefix="sa_render_")


def ok(text):
    print("[ok]   " + text)


def fail(text):
    print("[FAIL] " + text)
    failures.append(text)


def skip(text):
    print("[skip] " + text)


def launcher():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if args:
        return args[0]
    mac = os.path.join(ROOT, "GTASALauncher.app", "Contents", "MacOS", "GTASALauncher")
    return mac if os.path.isfile(mac) else os.path.join(ROOT, "GTASALauncher.exe" if os.name == "nt" else "GTASALauncher")


png_size = pngio.png_size  # (width, height) of a PNG (tools/pngio.py)


def shot(exe, name, *args):
    out = os.path.join(OUT, name + ".png")
    r = subprocess.run([exe, "--screenshot", out] + list(args), capture_output=True, text=True, timeout=120)
    if r.returncode != 0 or not os.path.isfile(out):
        return None, r.stderr.strip()
    return out, ""


def offscreen(exe):
    if not os.path.isfile(exe):
        skip("offscreen: no launcher at %s (python3 tools/build.py --launcher)" % exe)
        return
    a, e1 = shot(exe, "a", "--screen", "gallery")
    b, e2 = shot(exe, "b", "--screen", "gallery")
    if not a or not b:
        fail("offscreen: the screenshot did not render: " + (e1 or e2))
        return
    if open(a, "rb").read() == open(b, "rb").read():
        ok("offscreen: the same screen twice is the same picture")
    else:
        fail("offscreen: two renders of the same screen differ")
    # the viewport is the window: portrait, landscape and a tablet, with and without the notch
    for size, extra in (("390x844", ["--touch", "--safe-area", "47,0,34,0"]), ("844x390", ["--touch", "--safe-area", "0,47,21,47"]),
                        ("1024x768", ["--touch"]), ("800x600", []), ("1280x720", [])):
        path, err = shot(exe, "v" + size, "--screen", "home", "--viewport", size, *extra)
        want = tuple(int(v) for v in size.split("x"))
        if not path:
            fail("offscreen %s: %s" % (size, err))
        elif png_size(path) != want:
            fail("offscreen %s: the picture is %dx%d" % (size, *png_size(path)))
        else:
            ok("offscreen: --viewport %s drawn at %s" % (size, size))


def android_check():
    sdk =os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT")
    for guess in ([sdk] if sdk else []) + [os.path.expanduser("~/Library/Android/sdk"), os.path.expanduser("~/Android/Sdk")]:
        if guess and os.path.isdir(os.path.join(guess, "ndk")):
            sdk = guess
            break
    else:
        skip("Android: no NDK (sdkmanager \"ndk;28.2.13676358\"; docs/ANDROID.md)")
        return
    ndk_root = os.path.join(sdk, "ndk")
    versions = sorted(os.listdir(ndk_root))
    pinned = "28.2.13676358"
    ndk = os.path.join(ndk_root, pinned if pinned in versions else versions[-1])
    prebuilt = os.path.join(ndk, "toolchains", "llvm", "prebuilt")
    cxx = os.path.join(prebuilt, os.listdir(prebuilt)[0], "bin", "aarch64-linux-android33-clang++")
    if not os.path.isfile(cxx):
        skip("Android: %s not found" % cxx)
        return
    stub = os.path.join(OUT, "stub")
    os.makedirs(stub, exist_ok=True)
    for stage in ("vs", "ps"):
        with open(os.path.join(stub, "ui_%s.spv.h" % stage), "w") as f:
            f.write("#pragma once\nstatic const unsigned char g_ui_%s_spv[] = {0, 0, 0, 0};\n" % stage)
    cmd = [cxx, "-std=c++20", "-fsyntax-only", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
           "-Wno-unused-parameter", "-I" + os.path.join(ROOT, "launcher"), "-I" + os.path.join(ROOT, "src"), "-I" + stub,
           os.path.join(ROOT, "launcher", "render", "vulkan", "renderer_vulkan.cpp")]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode == 0:
        ok("Android: renderer_vulkan.cpp compiles for arm64 (NDK %s, API 33)" % os.path.basename(ndk))
    else:
        fail("Android: renderer_vulkan.cpp:\n" + r.stderr[-1500:])


def shader_headers():
    for d in (os.path.join(ROOT, "build", "launcher", "shaders"),):
        if os.path.isfile(os.path.join(d, "ui_vs.msl.h")) and os.path.isfile(os.path.join(d, "ui_ps.msl.h")):
            return d
    return None


def ios_check():
    if sys.platform != "darwin" or not shutil.which("xcrun"):
        skip("iOS: needs a Mac with Xcode")
        return
    headers = shader_headers()
    if not headers:
        skip("iOS: no MSL headers (build/launcher/shaders: python3 tools/build.py --launcher)")
        return
    src = os.path.join(ROOT, "launcher", "render", "metal", "renderer_metal.mm")
    for sdk, target, label in (("iphonesimulator", "arm64-apple-ios16.0-simulator", "simulator"),
                               ("iphoneos", "arm64-apple-ios16.0", "device")):
        cmd = ["xcrun", "--sdk", sdk, "clang++", "-fsyntax-only", "-target", target, "-fobjc-arc", "-std=c++20",
               "-x", "objective-c++", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
               "-Wno-unused-parameter", "-I" + os.path.join(ROOT, "launcher"), "-I" + os.path.join(ROOT, "src"), "-I" + headers,
               src]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode == 0:
            ok("iOS %s: renderer_metal.mm compiles (%s, ARC)" % (label, target))
        elif "cannot be located" in r.stderr or "SDK" in r.stderr and "not" in r.stderr and "found" in r.stderr:
            skip("iOS %s: no %s SDK in Xcode" % (label, sdk))
        else:
            fail("iOS %s: renderer_metal.mm:\n%s" % (label, r.stderr[-1500:]))
    # the MSL text of ui.hlsl, compiled offline for iOS (the launcher compiles the same text itself at start-up)
    for stage in ("vs", "ps"):
        text = open(os.path.join(headers, "ui_%s.msl.h" % stage), encoding="utf-8").read()
        a, b = text.index('R"sa_msl(') + len('R"sa_msl('), text.rindex(')sa_msl"')
        path = os.path.join(OUT, "ui_%s.metal" % stage)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text[a:b])
        for sdk, flag in (("iphonesimulator", "-mios-simulator-version-min=16.0"), ("iphoneos", "-mios-version-min=16.0")):
            r = subprocess.run(["xcrun", "--sdk", sdk, "metal", "-std=metal3.0", flag, "-c", path, "-o", path + "." + sdk + ".air"],
                               capture_output=True, text=True)
            if r.returncode == 0:
                ok("iOS %s: ui.hlsl %s as MSL 3.0 compiles with metal %s" % (sdk, stage, flag))
            elif "unable to find utility" in r.stderr or "cannot be located" in r.stderr:
                skip("iOS %s: Xcode has no offline metal compiler (Components > Metal Toolchain)" % sdk)
                break
            else:
                fail("iOS %s: MSL of %s:\n%s" % (sdk, stage, r.stderr[-1500:]))


def main():
    offscreen(launcher())
    if "--skip-compile" not in sys.argv:
        android_check()
        ios_check()
    shutil.rmtree(OUT, ignore_errors=True)
    print("\n%s" % ("all checks passed" if not failures else "%d failed" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
