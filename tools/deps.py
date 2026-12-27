#!/usr/bin/env python3
"""The open-source libraries the build downloads, bundled so a release builds without git or internet.

    python tools/deps.py list [--platform windows|linux|linux-arm64|macos]   what that build fetches (read from the CMake files)
    python tools/deps.py fetch [DIR] [--platform P]        each one into DIR (default deps/): a shallow clone at its
                                         pin without .git, on Windows the FFmpeg archive; DIR/manifest.json records the
                                         pins and the platform
    python tools/deps.py check [DIR] [--platform P]        is DIR complete and at this source's pins? (exit 0 / 1)
    (list / fetch / check take --vulkan on Windows: the optional Vulkan renderer's libraries too, docs/LAUNCHER.md "Graphics")
    python tools/deps.py streamline [DIR] [--game-dir GAME]  [sa] the optional NVIDIA Streamline SDK (DLSS, Windows) into
                                         DIR (default deps-nvidia/, gitignored): headers, signed DLLs, licences (see
                                         STREAMLINE); --game-dir also copies the 4 DLLs next to GAME's sa.exe (the launcher)
`--platform android` fetches the Android build's own set (tools/android_pins.py: SDL, FreeType, imgui, zlib, sse2neon, rcheevos, libchdr,
libadrenotools - each at a pinned COMMIT, checked - and the Gradle distribution, SHA-256 checked) into DIR/android; with
SA_DEPS_DIR=DIR the Android build uses it and, with SA_OFFLINE=1 (or `android.py --offline`), never touches the network.
The platform is this machine's unless given: Linux adds the Vulkan backend's (headers, volk, VMA) and takes FFmpeg from
the system instead of the prebuilt Windows archive (on 64-bit ARM, linux-arm64: sse2neon too); macOS adds sse2neon and FFmpeg's source release (built by CMake).

With deps/ in the repository root, toolchain.configure points CMake at it (FETCHCONTENT_SOURCE_DIR_<NAME>, the FFmpeg
URL, FETCHCONTENT_FULLY_DISCONNECTED): nothing is downloaded. tools/package_mac.py can run `fetch` into a Mac release.
The pins stay in the CMake files; this reads them, so there is one list.
"""
import argparse
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fetch_url  # noqa: E402
import toolchain as tc  # noqa: E402
import filehash  # noqa: E402
import sa_paths  # noqa: E402  rmtree_readonly

# the CMake files with FetchContent_Declare that a Windows build of the game and the recompiler uses (not ps2xStudio,
# which is off; not sse2neon, ARM only; not the Vulkan backend's, off on Windows). The launcher downloads nothing.
CMAKE_FILES = [
    "src/platform/CMakeLists.txt",
    "third_party/PS2Recomp/ps2xRecomp/CMakeLists.txt",
    "third_party/PS2Recomp/ps2xAnalyzer/CMakeLists.txt",
    "third_party/rcheevos/CMakeLists.txt",  # [sa] achievements core (src/core/achievements)
    "third_party/libchdr/CMakeLists.txt",  # [sa] compressed disc images (src/disc/chd_reader.cpp)
]
# ... and on Linux the Vulkan backend's too (src/rhi: Vulkan-Headers, volk, VMA)
CMAKE_FILES_LINUX = CMAKE_FILES + ["src/rhi/CMakeLists.txt"]
# ... and on macOS sse2neon (Apple Silicon: the SSE code through NEON) and the Metal shaders' compilers (glslang,
# SPIRV-Cross: tools/shader_tools.py); FFmpeg's source release, built by CMake
CMAKE_FILES_MACOS = CMAKE_FILES + ["third_party/PS2Recomp/CMakeLists.txt", "tools/shader_tools/CMakeLists.txt"]
# [sa] The optional Vulkan renderer on Windows (docs/LAUNCHER.md "Graphics"): Vulkan-Headers, volk, VMA and the shader compilers'
# project (glslang, with SPIRV-Cross, which that project builds too). A Windows build without them is the default; `--vulkan`
# adds them to fetch / check / list so a bundle can build the Vulkan renderer offline.
CMAKE_FILES_VULKAN = ["src/rhi/CMakeLists.txt", "tools/shader_tools/CMakeLists.txt"]
# ... and the AppImage (tools/package_appimage.py): Linux's, the shader compilers' (glslang is built on the player's computer
# from these sources: it is not installed there) and FFmpeg's source release (built static, it is not installed either)
CMAKE_FILES_APPIMAGE = CMAKE_FILES_LINUX + ["tools/shader_tools/CMakeLists.txt"]
# ... and both on 64-bit ARM: sse2neon, as on macOS
CMAKE_FILES_SSE2NEON = ["third_party/PS2Recomp/CMakeLists.txt"]
PLATFORMS = ("windows", "linux", "linux-arm64", "macos", "android", "appimage", "appimage-arm64")


def this_platform():
    return "windows" if tc.IS_WINDOWS else "macos" if tc.IS_MACOS else "linux-arm64" if tc.linux_arm64() else "linux"


def cmake_files(platform, vulkan=False):
    files = {"linux": CMAKE_FILES_LINUX, "linux-arm64": CMAKE_FILES_LINUX + CMAKE_FILES_SSE2NEON, "macos": CMAKE_FILES_MACOS,
             "appimage": CMAKE_FILES_APPIMAGE, "appimage-arm64": CMAKE_FILES_APPIMAGE + CMAKE_FILES_SSE2NEON}.get(platform, CMAKE_FILES)
    if vulkan and platform == "windows":
        files = files + CMAKE_FILES_VULKAN
    return files
FFMPEG_CMAKE = "third_party/PS2Recomp/ps2xRuntime/CMakeLists.txt"
# a release archive instead of the repository where the repository carries far more than the build needs
ARCHIVES = {
    "nlohmann_json": "https://github.com/nlohmann/json/releases/download/{tag}/json.tar.xz",  # 0.2 MB, not 188
}
# SHA-256 of the downloaded archives (the git dependencies are pinned by tag); a mismatch stops the fetch
HASHES = {
    "json.tar.xz@v3.11.3": "d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d",
    "ffmpeg-n7.1-241205-lgpl-amd64-shared.zip": "b985887dbca8c0a9a4c47f9d2bac7ec3ab994335b1b7fe7000bdb1dcd772ac68",  # Windows; CMakeLists.txt too
    "ffmpeg-7.1.2.tar.xz": "089bc60fb59d6aecc5d994ff530fd0dcb3ee39aa55867849a2bbc4e555f9c304",
    # [sa] NVIDIA Streamline SDK (DLSS, optional, Windows: `deps.py streamline`); sha256 taken at the approved download 2026-11-29
    "streamline-sdk-v2.14.16.zip": "32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b",
}

# [sa] NVIDIA Streamline (DLSS Super Resolution on the Vulkan renderer, Windows; docs/UPSCALING.md "DLSS"): optional, never
# part of `fetch` / a release's deps/, never in git. `python tools/deps.py streamline [DIR]` downloads the SDK into
# DIR/download (default deps-nvidia/, gitignored), checks its size and SHA-256 and unpacks ONLY the headers (include/), the
# signed production DLLs (bin/x64/*.dll, not development/) and the licence texts into DIR/streamline. Nothing from the archive
# is run. The build takes it with SA_STREAMLINE=1 (tools/toolchain.py; CMake -DSA_STREAMLINE=ON -DSA_STREAMLINE_DIR=...).
STREAMLINE = {
    "version": "2.14.16",
    "url": "https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip",
    "file": "streamline-sdk-v2.14.16.zip",
    "size": 276016170,
}
STREAMLINE_DIR = os.path.join(tc.ROOT, "deps-nvidia")
STREAMLINE_LICENCES = ("license.txt", "3rd-party-licenses.md", "external/ngx-sdk/license.txt")
# the DLLs the game loads from next to sa.exe: the same list as SA_STREAMLINE_DLLS (src/rhi/CMakeLists.txt) and
# launcher/model/graphics.h kDlssDlls
STREAMLINE_GAME_DLLS = ("sl.interposer.dll", "sl.common.dll", "sl.dlss.dll", "nvngx_dlss.dll",
                        # [sa] P3: DLSS Frame Generation (DLSS-G, Reflex, PCL), loaded only when frame generation is chosen
                        "sl.dlss_g.dll", "nvngx_dlssg.dll", "sl.reflex.dll", "sl.pcl.dll", "NvLowLatencyVk.dll")


def _download_progress(url, out, size):
    """download() with a progress event per ~1 % (the launcher's task bar) and a download_failed code when the network
    or a proxy refuses (the launcher then offers Manual setup's streamline-windows entry)."""
    try:
        with fetch_url.open_url(url) as r, open(out + ".part", "wb") as f:
            done, shown = 0, -1
            while True:
                chunk = r.read(1 << 20)
                if not chunk:
                    break
                f.write(chunk)
                done += len(chunk)
                pct = min(99, done * 100 // max(1, size))
                if pct != shown:
                    shown = pct
                    tc.event(progress=pct, total=100, eta=None, note="%d of %d MB" % (done >> 20, size >> 20))
    except (OSError, ValueError) as e:  # URLError, a TLS / certificate error, a cut connection, a full disk
        tc.fail("downloading %s failed: %s" % (url, e), "download_failed")
    os.replace(out + ".part", out)


def _streamline_member(name):
    """The archive's members that are unpacked: headers, the production DLLs and the licence texts (no scripts, no tools)."""
    if name.endswith("/") or ".." in name.split("/") or name.startswith("/") or ":" in name:
        return False
    if name.startswith("include/") and name.endswith(".h"):
        return True
    if name.startswith("bin/x64/") and name.count("/") == 2 and (name.endswith(".dll") or name.endswith(".license.txt")):
        return True
    return name in STREAMLINE_LICENCES


def streamline(out_dir=STREAMLINE_DIR, game_dir=None):
    """The Streamline SDK into out_dir/streamline (see STREAMLINE); the archive is kept in out_dir/download (one already
    there with the right size is used, not downloaded again: Manual setup's streamline-windows entry). game_dir: the 4
    DLLs are copied next to its sa.exe as the build does (the launcher's "Get DLSS files")."""
    import zipfile
    dl = os.path.join(out_dir, "download")
    os.makedirs(dl, exist_ok=True)
    zpath = os.path.join(dl, STREAMLINE["file"])
    if not (os.path.isfile(zpath) and os.path.getsize(zpath) == STREAMLINE["size"]):
        tc.stage("streamline_download", "Downloading NVIDIA Streamline %s (%d MB)" % (STREAMLINE["version"], STREAMLINE["size"] >> 20))
        print("[deps] Streamline %s (%s, %d bytes)" % (STREAMLINE["version"], STREAMLINE["url"], STREAMLINE["size"]))
        _download_progress(STREAMLINE["url"], zpath, STREAMLINE["size"])
    if os.path.getsize(zpath) != STREAMLINE["size"]:
        tc.fail("%s: %d bytes, expected %d" % (zpath, os.path.getsize(zpath), STREAMLINE["size"]), "download_failed")
    tc.stage("streamline_verify", "Checking the file (size and SHA-256)")
    verify(zpath, STREAMLINE["file"])
    tc.stage("streamline_unpack", "Unpacking the headers, the signed DLLs and the licences")
    target = os.path.join(out_dir, "streamline")
    if os.path.isdir(target):
        _remove_tree(target)
    n = 0
    with zipfile.ZipFile(zpath) as z:
        for info in z.infolist():
            if not _streamline_member(info.filename):
                continue
            dest = os.path.join(target, *info.filename.split("/"))
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            with z.open(info) as src, open(dest, "wb") as f:
                shutil.copyfileobj(src, f, 1 << 20)
            n += 1
    with open(os.path.join(target, "version.txt"), "w", encoding="utf-8") as f:
        f.write("%s %s sha256 %s\n" % (STREAMLINE["version"], STREAMLINE["file"], HASHES[STREAMLINE["file"]]))
    print("[deps] Streamline %s: %d files in %s" % (STREAMLINE["version"], n, target))
    if game_dir:
        install_streamline_dlls(os.path.join(target, "bin", "x64"), game_dir)


def install_streamline_dlls(bin_dir, game_dir):
    """The DLLs (DLSS, and [sa] P3 frame generation's) from the unpacked SDK's bin/x64 next to the game (what the build's sa_streamline_dlls step copies)."""
    tc.stage("streamline_install", "Copying the DLSS files next to the game")
    os.makedirs(game_dir, exist_ok=True)
    for name in STREAMLINE_GAME_DLLS:
        src = os.path.join(bin_dir, name)
        if not os.path.isfile(src):
            tc.fail("%s is not in the SDK (%s)" % (name, bin_dir), "streamline_incomplete")
        shutil.copy2(src, os.path.join(game_dir, name + ".tmp"))
        os.replace(os.path.join(game_dir, name + ".tmp"), os.path.join(game_dir, name))
    print("[deps] DLSS files next to the game: %s (%s)" % (game_dir, ", ".join(STREAMLINE_GAME_DLLS)))
    tc.event(result="ok", game_dir=game_dir, dlls=list(STREAMLINE_GAME_DLLS), version=STREAMLINE["version"])


def verify(path, key):
    """Stops when the file at path isn't the archive pinned under key (a key without a pin is let through)."""
    want = HASHES.get(key)
    if not want:
        return
    digest = filehash.file_hash(path)
    if digest != want:
        os.remove(path)
        tc.fail("%s: SHA-256 %s, expected %s - the download changed or is damaged" % (key, digest, want),
                "download_failed")


def declared(platform=None, vulkan=False):
    """[{name, repo, tag}] of every FetchContent_Declare the platform's build uses, plus the FFmpeg archive's
    {name, url} (None on Linux: the system's FFmpeg). vulkan: Windows with the Vulkan renderer's libraries too."""
    platform = platform or this_platform()
    deps = {}
    for rel in cmake_files(platform, vulkan):
        with open(os.path.join(tc.ROOT, rel), encoding="utf-8") as f:
            text = re.sub(r"#[^\n]*", "", f.read())  # comments may hold parentheses
        for m in re.finditer(r"FetchContent_Declare\(\s*(\w+)([^)]*)\)", text):
            name, body = m.group(1), m.group(2)
            repo = re.search(r"GIT_REPOSITORY\s+\"?([^\s\"]+)", body)
            tag = re.search(r"GIT_TAG\s+\"?([^\s\"]+)", body)
            if not repo or not tag:
                tc.fail("%s: %s has no GIT_REPOSITORY / GIT_TAG - tools/deps.py can't bundle it" % (rel, name))
            dep = {"name": name, "repo": repo.group(1), "tag": tag.group(1)}
            other = deps.get(name.lower())
            if other and (other["repo"], other["tag"]) != (dep["repo"], dep["tag"]):
                tc.fail("%s is pinned twice, differently: %s %s and %s %s (%s)" % (name, other["repo"], other["tag"],
                                                                                dep["repo"], dep["tag"], rel))
            deps[name.lower()] = dep
    with open(os.path.join(tc.ROOT, FFMPEG_CMAKE), encoding="utf-8") as f:
        text = f.read()
    tag = re.search(r'set\(FFMPEG_PREBUILT_TAG "([^"]+)"\)', text).group(1)
    url = re.search(r'"(https://[^"]*ffmpeg[^"]*\.zip)"', text).group(1).replace("${FFMPEG_PREBUILT_TAG}", tag)
    ffmpeg = {"name": "ffmpeg", "url": url, "file": url.rsplit("/", 1)[1]} if platform == "windows" else None
    if platform in ("macos", "appimage", "appimage-arm64"):
        version = re.search(r'set\(FFMPEG_SOURCE_VERSION "([^"]+)"\)', text).group(1)
        url = "https://ffmpeg.org/releases/ffmpeg-%s.tar.xz" % version
        ffmpeg = {"name": "ffmpeg", "url": url, "file": url.rsplit("/", 1)[1]}
    return sorted(deps.values(), key=lambda d: d["name"].lower()), ffmpeg


_remove_tree = sa_paths.rmtree_readonly  # also removes git's read-only pack files


def _move(src, dst):
    """A folder renamed; files just written can be held open for a moment (a virus scanner): retry, then copy."""
    for attempt in range(6):
        try:
            os.replace(src, dst)
            return
        except PermissionError:
            time.sleep(0.5 * (attempt + 1))
    shutil.copytree(src, dst)
    _remove_tree(src)


def download(url, out):
    with fetch_url.open_url(url) as r, open(out + ".part", "wb") as f:
        shutil.copyfileobj(r, f, 1 << 20)
    os.replace(out + ".part", out)


def is_commit(tag):
    """Is a pin a commit and not a tag?"""
    return bool(re.fullmatch(r"[0-9a-f]{40}", tag))


def fetch_library(dep, target):
    """One library at its pin into the folder target: a shallow clone of its tag (or that one commit) without .git, or its
    pinned archive. Without git it is the project's own archive at that pin, checked against tools/bundled_lock.json."""
    archive = ARCHIVES.get(dep["name"].lower())
    if archive:
        url = archive.format(tag=dep["tag"])
        print("[deps] %s %s (%s)" % (dep["name"], dep["tag"], url))
        tmp = target + ".tar.xz"
        download(url, tmp)
        verify(tmp, "%s@%s" % (archive.rsplit("/", 1)[1], dep["tag"]))
        with tarfile.open(tmp) as t:
            if hasattr(tarfile, "data_filter"):  # Python 3.12 / backports; macOS' own python3 is 3.9
                t.extractall(target + ".x", filter="data")  # py-ok: behind hasattr
            else:
                t.extractall(target + ".x")
        os.remove(tmp)
        inner = os.listdir(target + ".x")  # the archive holds one folder
        _move(os.path.join(target + ".x", inner[0]) if len(inner) == 1 else target + ".x", target)
        if os.path.isdir(target + ".x"):
            _remove_tree(target + ".x")
        return
    if not shutil.which("git"):  # [stories] an old Windows bundle (deps/) being refilled on a computer without git
        import bundled
        item = bundled.library_item(dep["name"], dep["tag"])
        if not item or not bundled.download_library(item, tc.long_path(target)):
            tc.fail("%s %s could not be downloaded without git" % (dep["name"], dep["tag"]), "download_failed")
        return
    print("[deps] %s %s (%s)" % (dep["name"], dep["tag"], dep["repo"]))
    git = ["git", "-c", "advice.detachedHead=false"]
    if is_commit(dep["tag"]):  # `clone --branch` takes no commit; the server gives one by its number
        cmds = [git + ["init", "--quiet", target], git + ["-C", target, "fetch", "--quiet", "--depth", "1", dep["repo"], dep["tag"]],
                git + ["-C", target, "checkout", "--quiet", "FETCH_HEAD"]]
    else:
        cmds = [git + ["clone", "--quiet", "--depth", "1", "--branch", dep["tag"], dep["repo"], target]]
    if any(subprocess.run(cmd).returncode != 0 for cmd in cmds):
        tc.fail("git clone of %s %s failed" % (dep["repo"], dep["tag"]), "download_failed")
    _remove_tree(os.path.join(target, ".git"))


def fetch(out_dir, platform=None, vulkan=False):
    platform = platform or this_platform()
    deps, ffmpeg = declared(platform, vulkan)
    os.makedirs(out_dir, exist_ok=True)
    manifest = {"platform": platform, "deps": deps, "ffmpeg": ffmpeg}
    if vulkan:
        manifest["vulkan"] = True
    for i, dep in enumerate(deps):
        target = os.path.join(out_dir, dep["name"])
        tc.stage("dep_" + dep["name"], "Fetching " + dep["name"])
        tc.event(progress=i, total=len(deps) + 1, eta=None, note=dep["name"])
        if os.path.isdir(target):
            _remove_tree(target)
        fetch_library(dep, target)
    if ffmpeg:
        tc.stage("dep_ffmpeg", "Fetching FFmpeg")
        print("[deps] ffmpeg (%s)" % ffmpeg["url"])
        download(ffmpeg["url"], os.path.join(out_dir, ffmpeg["file"]))
        verify(os.path.join(out_dir, ffmpeg["file"]), ffmpeg["file"])
    with open(os.path.join(out_dir, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=1)
    print("[deps] %d libraries%s in %s (%s)" % (len(deps), " and FFmpeg" if ffmpeg else "", out_dir, platform))
    tc.event(result="ok", dir=os.path.abspath(out_dir))


def check(out_dir, platform=None, vulkan=False):
    """Problems with out_dir against this source's pins ([] = complete). vulkan: the Vulkan renderer's libraries too."""
    platform = platform or this_platform()
    deps, ffmpeg = declared(platform, vulkan)
    try:
        with open(os.path.join(out_dir, "manifest.json"), encoding="utf-8") as f:
            manifest = json.load(f)
    except (OSError, ValueError):
        return ["no manifest.json (not made by tools/deps.py fetch)"]
    if manifest.get("platform", "windows") != platform:  # older manifests: Windows
        return ["made for %s, not %s" % (manifest.get("platform", "windows"), platform)]
    have = {(d["name"], d["repo"], d["tag"]) for d in manifest.get("deps", [])}
    problems = ["%s %s missing or at another pin" % (d["name"], d["tag"]) for d in deps
                if (d["name"], d["repo"], d["tag"]) not in have or not os.path.isdir(os.path.join(out_dir, d["name"]))]
    if ffmpeg and not os.path.isfile(os.path.join(out_dir, ffmpeg["file"])):
        problems.append(ffmpeg["file"] + " missing")
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    vulkan_help = "Windows: also the Vulkan renderer's libraries (Vulkan-Headers, volk, VMA, glslang, SPIRV-Cross)"
    p = sub.add_parser("list")
    p.add_argument("--platform", choices=PLATFORMS)
    p.add_argument("--vulkan", action="store_true", help=vulkan_help)
    for name in ("fetch", "check"):
        p = sub.add_parser(name)
        p.add_argument("dir", nargs="?", default=tc.DEPS_DIR)
        p.add_argument("--platform", choices=PLATFORMS)
        p.add_argument("--vulkan", action="store_true", help=vulkan_help)
    p = sub.add_parser("streamline")  # [sa] the optional NVIDIA Streamline SDK (DLSS), see STREAMLINE
    p.add_argument("dir", nargs="?", default=STREAMLINE_DIR)
    p.add_argument("--game-dir", help="also copy the 4 DLLs next to the sa.exe in this folder (the launcher's Get DLSS files)")
    a = ap.parse_args()
    if a.cmd == "streamline":
        streamline(os.path.abspath(a.dir), os.path.abspath(a.game_dir) if a.game_dir else None)
        return
    if a.platform == "android":
        import android_deps
        import android_pins
        dest = os.path.join(os.path.abspath(getattr(a, "dir", None) or tc.DEPS_DIR), "android")
        if a.cmd == "list":
            for n, (u, t, c) in android_pins.SOURCES.items():
                print("%-22s %-28s %s  %s" % (n, t, c[:12], u))
            print("%-22s %-28s %s  %s" % ("libadrenotools", "", android_pins.ADRENOTOOLS[2][:12], android_pins.ADRENOTOOLS[0]))
            print("%-22s %-28s sha256 %s" % ("gradle", android_pins.GRADLE_VERSION, android_pins.GRADLE_SHA256[:12]))
        elif a.cmd == "fetch":
            try:
                android_deps.fetch_all(dest)
            except android_deps.DepError as e:
                tc.fail(str(e), "download_failed")
        else:
            problems = android_deps.problems(dest)
            print("\n".join("[deps] " + x for x in problems) or "[deps] complete: " + dest)
            sys.exit(1 if problems else 0)
        return
    if a.cmd == "list":
        deps, ffmpeg = declared(a.platform, a.vulkan)
        for d in deps:
            print("%-22s %-28s %s" % (d["name"], d["tag"], d["repo"]))
        print("%-22s %-28s %s" % ("ffmpeg", "", ffmpeg["url"] if ffmpeg else "(the system's)"))
    elif a.cmd == "fetch":
        fetch(a.dir, a.platform, a.vulkan)
    else:
        problems = check(a.dir, a.platform, a.vulkan)
        for p in problems:
            print("[deps] " + p)
        print("[deps] " + ("complete" if not problems else "incomplete") + ": " + a.dir)
        sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
