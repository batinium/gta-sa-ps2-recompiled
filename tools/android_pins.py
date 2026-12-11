#!/usr/bin/env python3
"""Everything the Android build fetches or depends on, pinned in one place (docs/ANDROID.md "Pins").

Sources are pinned by COMMIT (a tag can be moved; a commit cannot) and checked after the fetch; archives by SHA-256.
tools/android.py, tools/phone.py, tools/android_doctor.py and tools/deps.py read this file; nothing else repeats a pin.

    python3 tools/android_pins.py            the pins as JSON (the launcher reads this)
    python3 tools/android_pins.py --check    ask the servers whether each tag still points at its pinned commit (network)
"""
import json
import subprocess
import sys

# ---- Android SDK ------------------------------------------------------------------------------------------------------
NDK_VERSION = "28.2.13676358"
CMAKE_VERSION = "3.31.5"
COMPILE_SDK = 35        # android/app/build.gradle compileSdk / targetSdk (16 KB page sizes: Android 15)
TARGET_SDK = 35
BUILD_TOOLS = "36.0.0"  # the version AGP 8.13 uses; pinned so Gradle never downloads another one by itself
# The lowest Android version the APK installs on, and the API level the native libraries are built for. The evidence is
# in docs/ANDROID.md "Which Android versions"; the real gate is the device check (Vulkan 1.3), not this number.
MIN_SDK = 29
GRADLE_VERSION = "8.14.3"
GRADLE_URL = "https://services.gradle.org/distributions/gradle-%s-bin.zip" % GRADLE_VERSION
GRADLE_SHA256 = "bd71102213493060956ec229d946beee57158dbd89d0e62b91bca0fa2c5f3531"
AGP_VERSION = "8.13.2"
JDK_MAJOR = 17

# sdkmanager package ids the build needs, with approximate download sizes (MB, said before anything is installed)
SDK_PACKAGES = [
    ("platform-tools", 15),
    ("platforms;android-%d" % COMPILE_SDK, 65),
    ("build-tools;%s" % BUILD_TOOLS, 60),
    ("ndk;%s" % NDK_VERSION, 700),
    ("cmake;%s" % CMAKE_VERSION, 30),
]
CMDLINE_TOOLS_MB, JDK_MB = 150, 190
# The SDK command-line tools: a fixed version, not Google's "latest". From 23.0 on sdkmanager is a deprecated wrapper around
# the new Android CLI and `sdkmanager --licenses` only prints "no longer needed" to stderr, so the licences cannot be read
# or accepted (issue #3). 22.0 is the last that still asks; 21.0 is the last without the deprecation banner. The build id
# is the same on every OS: commandlinetools-<win|mac|linux>-<build>_latest.zip on dl.google.com/android/repository/.
CMDLINE_TOOLS_VERSION, CMDLINE_TOOLS_BUILD = "21.0", "15641748"
CMDLINE_TOOLS_MAX_MAJOR = 22  # a computer's own command-line tools newer than this are not used
# The licence each package above is under (the `<uses-license ref=...>` of its package.xml). Only these licences are asked
# for and accepted: the SDK knows others (system images, Google TV, XR, ...) that none of our packages needs.
# tools/android_tools_check.py compares this table with the package.xml files of an installed SDK.
SDK_LICENCES = {
    "platform-tools": "android-sdk-license",
    "platforms;android-%d" % COMPILE_SDK: "android-sdk-license",
    "build-tools;%s" % BUILD_TOOLS: "android-sdk-license",
    "ndk;%s" % NDK_VERSION: "android-sdk-license",
    "cmake;%s" % CMAKE_VERSION: "android-sdk-license",
}

# ---- source dependencies, by commit -------------------------------------------------------------------------------------
# name -> (url, tag it was taken from, commit). The tag is for people; the commit is what is fetched and verified.
SOURCES = {
    "SDL": ("https://github.com/libsdl-org/SDL.git", "release-3.4.18", "829a65d769d935c4852f8159e964312c0957260a"),
    "freetype": ("https://github.com/freetype/freetype.git", "VER-2-13-3", "42608f77f20749dd6ddc9e0536788eaad70ea4b5"),
    "imgui": ("https://github.com/ocornut/imgui.git", "v1.92.7-docking", "b1bcb12a624af7509894c8e77dd47416997777fa"),
    "zlib": ("https://github.com/madler/zlib.git", "v1.3.1", "51b7f2abdade71cd9bb0e7a373ef2610ec6f9daf"),
    "sse2neon": ("https://github.com/DLTcollab/sse2neon.git", "v1.9.1", "92f6de174717aef09033ad21568d5bb9e5470404"),
}
# libadrenotools (BSD-2-Clause): custom GPU drivers on Adreno; its liblinkernsbypass submodule has a commit of its own
ADRENOTOOLS = ("https://github.com/bylaws/libadrenotools.git", "master 2024-09-10", "8fae8ce254dfc1344527e05301e43f37dea2df80")
LINKERNSBYPASS_COMMIT = "aa3975893d83ef1bc84c321ec60c65fbf1287887"
# FFmpeg (the movies) is pinned by SHA-256 in third_party/PS2Recomp/ps2xRuntime/CMakeLists.txt (URL_HASH)


def as_json():
    return {"min_sdk": MIN_SDK, "compile_sdk": COMPILE_SDK, "target_sdk": TARGET_SDK, "build_tools": BUILD_TOOLS,
            "ndk": NDK_VERSION, "cmake": CMAKE_VERSION, "gradle": {"version": GRADLE_VERSION, "sha256": GRADLE_SHA256},
            "agp": AGP_VERSION, "sdk_packages": [p for p, _ in SDK_PACKAGES],
            "sdk_licences": sorted(set(SDK_LICENCES.values())),
            "sources": {k: {"url": u, "tag": t, "commit": c} for k, (u, t, c) in SOURCES.items()},
            "adrenotools": {"url": ADRENOTOOLS[0], "commit": ADRENOTOOLS[2], "linkernsbypass": LINKERNSBYPASS_COMMIT}}


def check_remote():
    """[problems]: each tag, asked of its server, must still resolve to the pinned commit."""
    bad = []
    for name, (url, tag, commit) in SOURCES.items():
        r = subprocess.run(["git", "ls-remote", url, "refs/tags/" + tag, "refs/tags/%s^{}" % tag], capture_output=True,
                           text=True, timeout=60)
        shas = {line.split()[0] for line in r.stdout.splitlines()}
        if commit not in shas:
            bad.append("%s %s: the server says %s, pinned %s" % (name, tag, ", ".join(sorted(shas)) or "nothing", commit))
    return bad


if __name__ == "__main__":
    if "--check" in sys.argv:
        problems = check_remote()
        print("\n".join(problems) or "all pins match their tags")
        sys.exit(1 if problems else 0)
    print(json.dumps(as_json(), indent=1))
