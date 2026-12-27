#!/usr/bin/env python3
"""What the app carries to build the game pack on the phone (docs/ANDROID.md "Build the pack on the phone"), made by
tools/android.py for the shareable APK:

  jniLibs/arm64-v8a/libps2recomp.so, libps2analyzer.so   the recompiler and analyzer as programs the app may start
  assets/phonebuild/kit.tar                              tools/device_pack.py's kit (scripts, headers), the NDK's arm64
                                                         sysroot (headers, link stubs, libc++) and clang's builtins
  assets/licenses/                                       the licence texts (every APK, whatever its mode)

The compiler and Python: the app downloads them when the player asks, or with SA_PHONE_TOOLS=1 they are in kit.tar too
(phonebuild/pack_tools.py, about 46 MB; assets/phonebuild/tools.txt tells the launcher). SA_PHONE_BUILD=0 leaves it all out.
"""
import glob
import io
import os
import shutil
import sys
import tarfile

import app_ids
import device_pack
import toolchain as tc

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROGRAMS = {"libps2recomp.so": "ps2xRecomp/ps2_recomp", "libps2analyzer.so": "ps2xAnalyzer/ps2_analyzer"}
# of the NDK's headers: the folders of the other processors are left out
OTHER_ARCHS = ("arm-linux-androideabi", "i686-linux-android", "x86_64-linux-android", "riscv64-linux-android")


def clear(out):
    """The files of an earlier build, for an APK that must not carry them."""
    for name in PROGRAMS:
        path = os.path.join(out, "jniLibs", "arm64-v8a", name)
        if os.path.exists(path):
            os.remove(path)
    shutil.rmtree(os.path.join(out, "assets", "phonebuild"), ignore_errors=True)


def apk_notices(ndk, out):
    """The licence texts every APK carries, as assets/licenses/: this repository's notices and licence, the NDK's own
    notice files (the LLVM libraries and the headers in kit.tar and the programs) and the GPL-2.0 of the Linux headers."""
    dest = os.path.join(out, "assets", "licenses")
    shutil.rmtree(dest, ignore_errors=True)
    os.makedirs(dest)
    prebuilt = glob.glob(os.path.join(ndk, "toolchains", "llvm", "prebuilt", "*"))[0]
    for src, name in ((os.path.join(ROOT, "THIRD_PARTY_NOTICES.md"), "THIRD_PARTY_NOTICES.md"),
                      (os.path.join(ROOT, "LICENSE"), "LICENSE.txt"),
                      (os.path.join(prebuilt, "NOTICE"), "ndk-llvm-NOTICE.txt"),
                      (os.path.join(prebuilt, "sysroot", "NOTICE"), "ndk-sysroot-NOTICE.txt")):
        shutil.copyfile(src, os.path.join(dest, name))
    with open(os.path.join(ndk, "NOTICE.toolchain"), encoding="utf-8", errors="replace") as f:
        text = f.read()  # it opens with the GPL-2.0
    end = "Public License instead of this License."
    if "Version 2, June 1991" not in text[:200] or end not in text:
        raise SystemExit("the NDK's NOTICE.toolchain no longer opens with the GPL-2.0: %s" % ndk)
    with open(os.path.join(dest, "GPL-2.0.txt"), "w", encoding="utf-8") as f:
        f.write(text[:text.index(end) + len(end)] + "\n")
    if carries_tools():
        _pack_tools().package_licences(dest)


def lgpl_sources(out, dst_dir):
    """The sources of the LGPL libraries inside the APK (FFmpeg in libmain.so, libdwarf in the recompiler and analyzer; libiconv when it carries the compiler),
    put next to a release APK: they are published beside it (docs/RELEASING.md)."""
    dest = os.path.join(dst_dir, "lgpl-sources")
    shutil.rmtree(dest, ignore_errors=True)
    os.makedirs(dest)
    for archive in glob.glob(os.path.join(out, "ffmpeg", "ffmpeg-*.tar.xz")):
        shutil.copy2(archive, dest)
    cache = os.path.join(out, "cxx-recomp" + os.environ.get("SA_ANDROID_TREE", ""), "CMakeCache.txt")
    source = None
    if os.path.isfile(cache):
        with open(cache, encoding="utf-8") as f:
            source = next((l.split("=", 1)[1].strip() for l in f if l.startswith("libdwarf_SOURCE_DIR:")), None)
    if source and os.path.isdir(source):
        with tarfile.open(os.path.join(dest, "libdwarf-2.2.0.tar.gz"), "w:gz", dereference=True) as tar:
            tar.add(source, "libdwarf-2.2.0", filter=lambda i: None if os.path.basename(i.name) == ".git" else _anonymous(i))
    if carries_tools():
        _pack_tools().lgpl_source(dest)  # libiconv, which the phone's compiler needs
    got = sorted(os.listdir(dest))
    print("[android] LGPL sources to publish with the APK: %s: %s" % (dest, ", ".join(got) or "NONE FOUND"))
    if len(got) < 2:
        print("[android] WARNING: not every LGPL source was found (FFmpeg and libdwarf): add it by hand before publishing")


def _anonymous(info):
    """A tar entry without this computer's user and group."""
    info.uid = info.gid = 0
    info.uname = info.gname = ""
    return info


def sysroot_files(ndk, api):
    """(file on this computer, name in kit.tar) for the sysroot and builtins the phone's clang needs."""
    prebuilt = glob.glob(os.path.join(ndk, "toolchains", "llvm", "prebuilt", "*"))[0]
    usr = os.path.join(prebuilt, "sysroot", "usr")
    lib = os.path.join(usr, "lib", "aarch64-linux-android")
    runtime = glob.glob(os.path.join(prebuilt, "lib", "clang", "*", "lib", "linux"))[0]
    for d, dirs, files in os.walk(os.path.join(usr, "include")):
        dirs[:] = sorted(x for x in dirs if x not in OTHER_ARCHS)
        for name in sorted(files):
            path = os.path.join(d, name)
            yield path, "sysroot/usr/include/" + os.path.relpath(path, os.path.join(usr, "include")).replace(os.sep, "/")
    target = "sysroot/usr/lib/aarch64-linux-android/"
    for name in ("crtbegin_so.o", "crtend_so.o", "libc.so", "libm.so", "libdl.so", "liblog.so"):
        yield os.path.join(lib, str(api), name), "%s%d/%s" % (target, api, name)
    for name in ("libc++_static.a", "libc++abi.a"):
        yield os.path.join(lib, name), target + name
    for name in ("libunwind.a", "libatomic.a"):  # beside the stubs too: Termux's clang does not look where the NDK has them
        yield os.path.join(runtime, "aarch64", name), "%s%d/%s" % (target, api, name)
        yield os.path.join(runtime, "aarch64", name), "kit/builtins/" + name
    builtins = "libclang_rt.builtins-aarch64-android.a"
    yield os.path.join(runtime, builtins), "kit/builtins/" + builtins


def make(t, out, runtime_tree, api, run, ninja):
    """`run` and `ninja` are tools/android.py's own; the game is the one it builds."""
    clear(out)
    if os.environ.get("SA_PHONE_BUILD", "1") == "0":
        return
    tree = os.path.join(out, "cxx-recomp" + os.environ.get("SA_ANDROID_TREE", ""))
    tc.drop_foreign_cache(tree, os.path.join(ROOT, "tools", "phonebuild", "recomp_android"))  # the source folder was renamed
    run([t["cmake"], "-S", os.path.join(ROOT, "tools", "phonebuild", "recomp_android"), "-B", tree, "-G", "Ninja",
         "-DCMAKE_TOOLCHAIN_FILE=" + os.path.join(t["ndk"], "build", "cmake", "android.toolchain.cmake").replace(os.sep, "/"),
         "-DCMAKE_MAKE_PROGRAM=" + t["ninja"].replace(os.sep, "/"), "-DANDROID_ABI=arm64-v8a", "-DANDROID_PLATFORM=android-%d" % api,
         "-DANDROID_STL=c++_static", "-DCMAKE_BUILD_TYPE=Release", "-DPS2X_CPU=ARM64", "-DPS2X_WITH_SCE_SYMBOLS=OFF",
         # the same -march as the runtime and the pack (tools/android.py cmake_defines): the recompiler is what an ARMv8.0 phone
         # stopped on (#13, #15: SIGILL in ps2_recomp)
         "-DSA_ANDROID_ARCH=" + os.environ.get("SA_ANDROID_ARCH", device_pack.DEFAULT_MARCH)]
        + tc.deps_defines())
    ninja(t, tree, ["ps2_recomp", "ps2_analyzer"])
    for name, rel in PROGRAMS.items():
        run([t["strip"], "--strip-all", "-o", os.path.join(out, "jniLibs", "arm64-v8a", name), os.path.join(tree, *rel.split("/"))])

    kit = os.path.join(out, "phonebuild-kit")
    device_pack.make_kit(kit, runtime_tree, description=app_ids.GAME)
    assets = os.path.join(out, "assets", "phonebuild")
    os.makedirs(assets, exist_ok=True)
    def old(info):  # every file dated 1970: nothing in the kit ever looks newer than code the phone generated from it
        info.mtime = 0
        return None if "__pycache__" in info.name else _anonymous(info)

    with tarfile.open(os.path.join(assets, "kit.tar"), "w", format=tarfile.GNU_FORMAT, dereference=True) as tar:
        tar.add(kit, "kit", filter=old)
        for path, name in sysroot_files(t["ndk"], api):
            tar.add(os.path.realpath(path), name, filter=old)
        if carries_tools():
            _add_tools(tar, assets)
    shutil.rmtree(kit)


def carries_tools():
    return os.environ.get("SA_PHONE_TOOLS") == "1"


def _pack_tools():
    sys.path.insert(0, os.path.join(ROOT, "tools", "phonebuild"))
    import pack_tools
    return pack_tools


def _add_tools(tar, assets):
    """The compiler and Python as one file in kit.tar with its SHA-256 (launcher/model/phone_build.cpp carriedTools)."""
    import hashlib
    path = _pack_tools().packed_tools()
    with open(path, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    for name, data in (("phonetools.sha256", digest.encode()), ("phonetools.tar.xz", None)):
        info = tarfile.TarInfo(name)
        info.size = len(data) if data else os.path.getsize(path)
        with (io.BytesIO(data) if data else open(path, "rb")) as f:
            tar.addfile(info, f)
    with open(os.path.join(assets, "tools.txt"), "w", encoding="utf-8") as f:
        f.write(digest + "\n")
    print("[android] the APK carries the phone's build tools (%.1f MB)" % (os.path.getsize(path) / 1e6))
