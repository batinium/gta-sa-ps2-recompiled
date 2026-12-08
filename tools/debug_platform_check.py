#!/usr/bin/env python3
"""The device report and the share code checked on a Mac or PC without a phone, a GPU or the game (docs/DEBUGGING.md).

  * builds tools/tests/device_report_test.cpp (src/rhi/vulkan/device_report.cpp against a made-up Arm Mali driver, Vulkan
    headers from the Android NDK) and checks the JSON: valid, the fields a debugger of a Mali / PowerVR / Xclipse log needs
    (vendor and device id, driverID, driverName / driverInfo, features, limits, memory, formats, surface, the custom driver's
    cross-check), and the text summary
  * syntax checks (-fsyntax-only) of the new native code for the Android NDK (arm64, API 29), the iPhone simulator SDK and
    this computer: src/platform/share.cpp, src/android/share.cpp, src/ios/ios_share.mm, src/debug/device_info.cpp,
    src/rhi/vulkan/device_report.cpp, src/android/device_status.cpp, gpu_driver.cpp

Usage: python3 tools/debug_platform_check.py [--sdl-include DIR]
Exit code 0 when everything holds; missing toolchains are skipped with a line saying so (2: no C++ compiler).
"""
import argparse
import glob
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
failures = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)
    return ok


def find_sdl_include(given):
    cands = [given] if given else []
    main = ROOT
    r = subprocess.run(["git", "-C", ROOT, "rev-parse", "--path-format=absolute", "--git-common-dir"], capture_output=True, text=True)
    if r.returncode == 0 and r.stdout.strip():
        main = os.path.dirname(r.stdout.strip())
    for base in {ROOT, main}:
        cands += glob.glob(os.path.join(base, "build", "android", "deps", "SDL-*", "include"))
        cands += glob.glob(os.path.join(base, "build", "*", "_deps", "sdl3-src", "include"))
        cands += glob.glob(os.path.join(base, "deps", "sdl3", "include"))
    for c in cands:
        if c and os.path.isfile(os.path.join(c, "SDL3", "SDL.h")):
            return c
    return None


def find_ndk():
    sdk = os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT") or os.path.expanduser("~/Library/Android/sdk")
    ndks = sorted(glob.glob(os.path.join(sdk, "ndk", "*")))
    wanted = [n for n in ndks if os.path.basename(n) == "28.2.13676358"] or ndks[::-1]
    for n in wanted:
        for host in ("darwin-x86_64", "linux-x86_64", "windows-x86_64"):
            tc = os.path.join(n, "toolchains", "llvm", "prebuilt", host)
            if os.path.isdir(tc):
                return tc
    return None


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def syntax(label, cmd, files, sdl):
    for f in files:
        r = run(cmd + ["-fsyntax-only", "-Wall", "-Wextra", "-Wno-missing-field-initializers", "-I", os.path.join(ROOT, "src"),
                       "-I", sdl, os.path.join(ROOT, f)])
        errs = [l for l in (r.stderr + r.stdout).splitlines() if "error" in l or "warning: unused" in l]
        check(r.returncode == 0 and not errs, "%s: %s%s" % (label, f, "" if r.returncode == 0 else "  " + " | ".join(errs[:2])))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sdl-include")
    a = ap.parse_args()
    cxx = shutil.which("clang++") or shutil.which("g++") or shutil.which("c++")
    if not cxx:
        print("no C++ compiler")
        return 2
    ndk = find_ndk()
    sdl = find_sdl_include(a.sdl_include)
    tmp = tempfile.mkdtemp(prefix="devreport-check-")
    try:
        # --- the Vulkan report against a made-up Mali driver
        vk = None
        if ndk:
            vk = os.path.join(tmp, "vkinc")
            os.makedirs(vk)
            inc = os.path.join(ndk, "sysroot", "usr", "include")
            for d in ("vulkan", "vk_video"):
                if os.path.isdir(os.path.join(inc, d)):
                    shutil.copytree(os.path.join(inc, d), os.path.join(vk, d))
        else:
            print("skip  no Android NDK: the Vulkan headers come from there (sdkmanager \"ndk;28.2.13676358\")")
        if vk:
            exe = os.path.join(tmp, "drt")
            r = run([cxx, "-std=c++20", "-I", os.path.join(ROOT, "src"), "-isystem", vk, os.path.join(ROOT, "tools", "tests", "device_report_test.cpp"),
                     os.path.join(ROOT, "src", "rhi", "vulkan", "device_report.cpp"), "-o", exe])
            if check(r.returncode == 0, "device_report.cpp builds against the NDK's Vulkan headers"):
                out = run([exe, "Mesa Turnip 24.3"]).stdout
                js, _, summary = out.partition("\n-----\n")
                try:
                    d = json.loads(js)
                    check(True, "the report is valid JSON (%d bytes)" % len(js))
                except ValueError as e:
                    check(False, "the report is valid JSON: %s" % e)
                    d = {}
                dev = d.get("device", {})
                check(dev.get("vendor_id") == "0x13B5" and dev.get("vendor") == "Arm (Mali)", "vendor id and name: %s %s" % (dev.get("vendor_id"), dev.get("vendor")))
                check(dev.get("driver_id") == 9 and dev.get("driver_id_name") == "Arm proprietary" and dev.get("driver_name") and dev.get("driver_info"),
                      "driverID, driverName and driverInfo are there")
                check(dev.get("api_version") == "1.3.279" and dev.get("driver_version") == "48.1.0", "API and driver versions decoded")
                f = d.get("features", {})
                check(f.get("core", {}).get("dualSrcBlend") is False and f.get("vulkan_1_3", {}).get("dynamicRendering") is True and
                      f.get("push_descriptor_extension") is True, "features: no dual-source blend, dynamic rendering, push descriptors")
                check(len(f.get("core", {})) >= 35 and len(f.get("vulkan_1_2", {})) >= 15, "the feature table has its breadth (%d core, %d in 1.2)" %
                      (len(f.get("core", {})), len(f.get("vulkan_1_2", {}))))
                check(d.get("limits", {}).get("maxPushConstantsSize") == 256 and d.get("limits", {}).get("subgroupSize") == 16, "limits: push constants, subgroup size")
                check(d.get("memory", {}).get("device_local_mb") == 6144 and len(d.get("queue_families", [])) == 1, "memory heaps and queue families")
                check(d.get("formats_optimal", {}).get("D24_UNORM_S8_UINT") == "-" and "color" in d.get("formats_optimal", {}).get("R8G8B8A8_UNORM", ""),
                      "formats: D24S8 absent, RGBA8 a target")
                ext = d.get("extensions", {})
                check(ext.get("interesting", {}).get("VK_EXT_device_fault") == "yes" and "VK_KHR_push_descriptor 1" in ext.get("all", []), "extensions listed")
                check(d.get("surface", {}).get("present_modes") == ["fifo", "mailbox"] and "rotate90" in d.get("surface", {}).get("current_transform", ""),
                      "surface: present modes and the pre-rotation")
                rr = d.get("renderer", {})
                check(rr.get("custom_gpu_driver") == "Mesa Turnip 24.3" and rr.get("custom_driver_reports_as_system_driver") is False and
                      rr.get("choices", {}).get("depth_clamp") is False and "dual-source" in rr.get("worked_around", ""), "what the renderer chose and worked around")
                check(summary.startswith("gpu: Mali-G715") and "driverID 9 Arm proprietary" in summary and "dualSrcBlend=no" in summary and "D24_UNORM_S8_UINT=NO" in summary,
                      "the text block names the GPU, the driver and what is missing")
                # a custom driver the device reports as the stock Qualcomm one is flagged: use the Adreno variant through the JSON only
        # --- syntax checks
        if sdl is None:
            print("skip  syntax checks: no SDL3 headers found (--sdl-include DIR)")
            return 1 if failures else 0
        host = [cxx, "-std=c++20"]
        common = ["src/platform/share.cpp", "src/debug/device_info.cpp", "src/debug/scrub.cpp", "src/debug/bundle.cpp"]
        syntax("this computer", host, common, sdl)
        if ndk and vk:
            base = [os.path.join(ndk, "bin", "clang++"), "--target=aarch64-linux-android29", "--sysroot=" + os.path.join(ndk, "sysroot"), "-std=c++20"]
            syntax("Android NDK (arm64, API 29)", base, common + ["src/android/share.cpp", "src/android/device_status.cpp", "src/android/gpu_driver.cpp"], sdl)
            r = run(base + ["-fsyntax-only", "-Wall", "-Wextra", "-Wno-missing-field-initializers", "-DVK_NO_PROTOTYPES", "-I", os.path.join(ROOT, "src"),
                            "-isystem", vk, os.path.join(ROOT, "src", "rhi", "vulkan", "device_report.cpp")])
            check(r.returncode == 0, "Android NDK: src/rhi/vulkan/device_report.cpp")
        elif not ndk:
            print("skip  Android NDK syntax checks: no NDK")
        if sys.platform == "darwin" and run(["xcrun", "--sdk", "iphonesimulator", "--show-sdk-path"]).returncode == 0:
            ios = ["xcrun", "--sdk", "iphonesimulator", "clang++", "-arch", "arm64", "-mtargetos=ios15.0-simulator", "-std=c++20"]
            syntax("iOS simulator SDK", ios, ["src/platform/share.cpp", "src/debug/device_info.cpp", "src/debug/scrub.cpp", "src/debug/bundle.cpp"], sdl)
            r = run(ios + ["-fobjc-arc", "-fsyntax-only", "-Wall", "-Wextra", "-I", os.path.join(ROOT, "src"), os.path.join(ROOT, "src", "ios", "ios_share.mm")])
            check(r.returncode == 0, "iOS simulator SDK: src/ios/ios_share.mm" + ("" if r.returncode == 0 else "  " + r.stderr[:300]))
        else:
            print("skip  iOS simulator SDK: not a Mac with Xcode")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("\n%s" % ("all ok" if not failures else "%d FAILED" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
