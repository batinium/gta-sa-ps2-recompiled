#!/usr/bin/env python3
"""Builds the Android app (docs/ANDROID.md): the native libraries with the NDK, then the APK with Gradle; and the game
pack, the code recompiled from your own disc, which the app loads at start. One app project (android/app) for every game:
`--game bully` builds Bully's and `--game stories` GTA Stories' (names and features: "phone" in tools/games/<game>.json), in
build/<game>/android; Stories has a pack for each city (`--title vcs` or `lcs`). The names below are San Andreas'.

    python3 tools/android.py build                  the app: libmain.so (SDL3, the runtime, renderer, controls - no
                                                    code from any disc) + libsmoke.so + libsa_launcher.so (the shared
                                                    C++ launcher, docs/LAUNCHER.md), then the debug-signed APK ->
                                                    build/android/out/GTASARecompiled-debug.apk. Needs no disc.
    python3 tools/android.py build --release        the same, signed with YOUR release key (the stored key of keygen --auto, or
                                                    SA_KEYSTORE, SA_KEYSTORE_PASS, SA_KEY_ALIAS, SA_KEY_PASS) -> GTASARecompiled-release.apk.
                                                    Without a key it stops (--allow-debug-key: the debug key, a try-out)
    python3 tools/android.py build --release --aab  also the Android App Bundle (GTASARecompiled-release.aab)
    python3 tools/android.py keygen --auto [--json] a release key with a random password, kept in the system's credential
                                                    store (outside every repository, ~/.config/gta-sa-recompiled/release.jks);
                                                    build --release then uses it without exports. Without --auto: the old
                                                    interactive keytool. Back it up: a lost key means nobody can update the app
    python3 tools/android.py key-status [--json]    the key, its certificate SHA-256, whether its password is readable
    python3 tools/android.py key-backup --to DIR [--with-password]   copy the key to DIR (never a repository)
    python3 tools/android.py doctor [--json]        what the build needs, what is missing, the fix for each; the phones
    python3 tools/android.py setup [--json] [--progress json] [--accept-licenses]   install what is missing, locally
    python3 tools/android.py licences [--json] / accept-licences    the SDK licences our packages need; accept after asking (--all-licences: all)
    python3 tools/android.py pins                   every pinned version / commit / hash (tools/android_pins.py), as JSON
    python3 tools/android.py pack                   the game pack from your recompiled code (generated-sa/) ->
                                                    build/android/out/GTASARecompiled-pack.sapack. Copy it to the phone
                                                    and import it in the app (Disc > Import game pack).
    python3 tools/android.py pack --recompile-if-needed [ISO]   recompile from your disc first when the code isn't current
    python3 tools/android.py pack --iso ISO --generated DIR      a disc for the checksum, generated code from elsewhere
    python3 tools/android.py build --smoke          the graphics test only
    python3 tools/android.py build --personal       the old single-library APK: the recompiled code inside libmain.so
                                                    (a personal build: keep it on your own phone, never share it)
    python3 tools/android.py apk                    only the Gradle step (Java changes), with the libraries built before
    python3 tools/android.py install                adb install -r the APK (the phone connected with USB debugging on)
    python3 tools/android.py push-pack              adb push the pack to the app's folder (Android/data/<app>/files/);
                                                    the app imports it the next time its launcher opens
    python3 tools/android.py log                    adb logcat for the game's lines (tag sa)
    python3 tools/android.py device-check           the launcher's device check verdicts on this computer's JVM
                                                    (DeviceCheckTest: fake GPUs, drivers and extension lists)
    python3 tools/android.py mods-check             picking a mod on this computer: the shared installer's test
                                                    (tools/mod_install_check.py) and ModImportCheck on the JVM
    python3 tools/android.py storage-check          moving the mods to an SD card and back, stopped at every step (StorageMoveCheck
                                                    on the JVM; --to FOLDER: the card, on a FAT image for example)
    python3 tools/android.py launcher-check         the launcher's Android library compiled for arm64 with the NDK (no
                                                    APK, no game): libsa_launcher.so
    python3 tools/android.py touch-check            the on-screen controls' desktop test (tools/touch_check.py: the shared
                                                    C++ core's layout, hit test and touch handling; --java also the
                                                    retired Java overlay's TouchLayoutCheck on this computer's JVM)

Needs the Android SDK (ANDROID_HOME, ANDROID_SDK_ROOT or ~/Library/Android/sdk / ~/Android/Sdk) with NDK, CMake, platform 35
and build-tools (versions in tools/android_pins.py; `setup` installs them), a JDK 17+, glslangValidator (built once when
missing), git and a POSIX sh. Every source dependency (SDL, FreeType, imgui, zlib, sse2neon, libadrenotools) is fetched at its
pinned COMMIT into build/android/deps/, or taken from SA_DEPS_DIR (tools/deps.py fetch DIR --platform android); with
SA_OFFLINE=1 / --offline nothing touches the network. Without libadrenotools (offline, or SA_ADRENOTOOLS=0) the app is built
without custom driver support. The native libraries are built for API 29 (tools/android_pins.py MIN_SDK).
adb picks the device from ANDROID_SERIAL when more than one is connected.

The APK holds no disc data and no code from a disc: it can be shared. The pack is made from your own disc on your own
computer (a phone can't compile it): keep it for yourself, never share or upload it. The pack and the app must come
from the same version of the source (the app checks it).
"""
import argparse
import hashlib
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import progress  # noqa: E402  the launcher's @sa progress lines (event / stage / die)
import games  # noqa: E402
GAME = games.of_script(city_pack="pack" in sys.argv[1:])  # --game / RECOMP_GAME: its description, its own tools and folders
import sa_paths  # noqa: E402  the data home's android/ (tools/sa_paths.py); build/android in a source folder set up before it
import android_env  # noqa: E402  the JDK / SDK found or installed locally (tools/android_env.py)

android_env.apply_env()  # JAVA_HOME / ANDROID_HOME of what this project installed, when the computer's own are not set
OUT = sa_paths.PATHS["android"]
import android_pins as pins  # noqa: E402  every version / commit / hash the build depends on, in one place
import android_keys  # noqa: E402  the release key: made, found, backed up (tools/android_keys.py)
import android_deps  # noqa: E402  the pinned source dependencies (fetched at their commits, or taken from a prefetched folder)
import device_pack  # noqa: E402  the .sapack writer, and the -march every native library and pack is built for (DEFAULT_MARCH)
import pack_content  # noqa: E402  the content and layout ids of a pack (the same code makes the app's and the pack's)
import table_layout  # noqa: E402  where the recompiled code has the game's tables: the numbers the host code is compiled with
DEFAULT_MARCH = device_pack.DEFAULT_MARCH
NDK_VERSION = pins.NDK_VERSION
CMAKE_VERSION = pins.CMAKE_VERSION
ADRENOTOOLS_HOOKS = ("libhook_impl.so", "libmain_hook.so", "libfile_redirect_hook.so", "libgsl_alloc_hook.so")
API_LEVEL = pins.MIN_SDK  # the native libraries are built for the lowest Android the APK installs on
import app_ids  # noqa: E402  the game's names and what its app has
from app_ids import ANDROID_APP_ID as APP_ID, APK_DEBUG as APK_NAME, APK_RELEASE, AAB_RELEASE, PACK_NAME, PACK_LIBRARY  # noqa: E402
MOVED_TABLES = app_ids.has("moved_tables")  # the converter moves the game's tables: the app is compiled with their addresses
DEFAULT_KEYSTORE = android_keys.default_keystore()
ALLOW_DEBUG_KEY = False  # --allow-debug-key: a release build without a release key signs with the debug key (try-out)


def die(msg, code="android_failed", log=None):
    progress.die("android.py", msg, code, log)


event = progress.event


def stage(stage_id, title):
    progress.stage("android", stage_id, title)


def sdk_dir():
    sdk = android_env.find_sdk()
    if sdk:
        return sdk
    die("no Android SDK: the launcher's Mobile page installs one (or run tools/phone.py setup-sdk --accept-licenses), or set ANDROID_HOME", "no_android_sdk")


def tools():
    sdk = sdk_dir()
    ndk = os.path.join(sdk, "ndk", NDK_VERSION)
    cmake_bin = os.path.join(sdk, "cmake", CMAKE_VERSION, "bin")
    exe = ".exe" if os.name == "nt" else ""
    missing = []
    if not os.path.isdir(ndk):
        missing.append('"ndk;%s"' % NDK_VERSION)
    if not os.path.isfile(os.path.join(cmake_bin, "cmake" + exe)):
        missing.append('"cmake;%s"' % CMAKE_VERSION)
    if missing:
        die("missing Android SDK packages: sdkmanager " + " ".join(missing), "no_android_ndk")
    glslang = os.environ.get("SA_GLSLANG") or shutil.which("glslangValidator") or shutil.which("glslang")
    if not glslang:  # none installed: the project builds its own, once, from pinned sources (tools/shader_tools.py)
        try:
            import shader_tools
            import toolchain as tc
            glslang = shader_tools.ensure(tc.build_env())["glslang"]
        except (Exception, SystemExit) as e:
            die("glslang (the Vulkan shader compiler) could not be built here (%s): install glslang, or set SA_GLSLANG"
                % (e or "see the log above"), "no_glslang")
    prebuilt = os.path.join(ndk, "toolchains", "llvm", "prebuilt")
    host = os.listdir(prebuilt)[0]
    return {
        "sdk": sdk, "ndk": ndk, "glslang": glslang,
        "cmake": os.path.join(cmake_bin, "cmake" + exe), "ninja": os.path.join(cmake_bin, "ninja" + exe),
        "strip": os.path.join(prebuilt, host, "bin", "llvm-strip" + exe),
    }


def run(cmd, **kw):
    print("+ " + " ".join(cmd), flush=True)
    r = subprocess.run(cmd, **kw)
    if r.returncode != 0:
        die("failed (%d): %s" % (r.returncode, cmd[0]))


def dep_error(e):
    die(str(e), "dependency_failed")


def sdl_sources():
    """SDL's tree (its Java activity for Gradle; CMake builds the same tree) at the commit tools/android_pins.py pins."""
    try:
        return android_deps.source("SDL")
    except android_deps.DepError as e:
        dep_error(e)


def adrenotools_sources():
    """libadrenotools' tree at the pinned commit, or None: SA_ADRENOTOOLS=0, or it could not be fetched (offline) - the
    app is then built without custom GPU driver support, and says so."""
    if os.environ.get("SA_ADRENOTOOLS") == "0":
        print("[android] SA_ADRENOTOOLS=0: no custom GPU driver support in this build")
        return None
    try:
        return android_deps.adrenotools()
    except android_deps.DepError as e:
        print("[android] WARNING: libadrenotools is not available (%s): building without custom GPU driver support. "
              "Run again with the network (or a prefetched folder) to add it." % e)
        return None


def freetype_sources():
    """FreeType's tree at the pinned commit, for the launcher's library."""
    try:
        return android_deps.source("freetype")
    except android_deps.DepError as e:
        dep_error(e)


def app_pack_ids(runtime_tree, abi):
    """(content id, layout) the app holds a pack to: the content id of this source for the runtime's code generation flags
    (the command the phone's kit takes them from, device_pack.make_kit), and the table layout this app was really compiled
    with (that command's SA_*_BASE ... definitions; native() has checked them against tools/table_layout.py; "" for a game whose tables
    stay where the disc has them)."""
    with open(os.path.join(runtime_tree, "compile_commands.json"), encoding="utf-8") as f:
        command = next(c["command"] for c in json.load(f) if c["file"].endswith("/src/android/pack_loader.cpp"))
    return game_content(abi, command), pack_content.layout_from_flags(shlex.split(command)) if MOVED_TABLES else ""


def game_content(abi, command, title_only=""):
    """The content id (tools/pack_content.py) for the flags of a compile command. For an app with several titles "<title>=<id>,...", or the
    id of `title_only`."""
    import recompile
    flags = device_pack.codegen_flags(command)
    if title_only or not app_ids.TITLES:
        return device_pack.content_of(GAME, recompile, abi, flags, title_only)
    return ",".join("%s=%s" % (title, device_pack.content_of(GAME, recompile, abi, flags, title)) for title in app_ids.TITLES)


def pack_revisions():
    """(the oldest pack that works, the pack every player should have, what a pack made now carries): tools/pack_content.py for San
    Andreas; another game's recompile.py says its own."""
    import recompile
    own = (pack_content.MIN_REVISION, pack_content.PACK_REVISION) if GAME["id"] == pack_content.GAME else (0, 0)
    return own + (device_pack.revision_of(GAME, recompile),)


def launcher_library(t, abi, tree=None, content="", layout=""):
    """libsa_launcher.so: the shared C++ launcher (launcher/, LAUNCHER_BACKEND=sdl3, the phone set, the bundled font, the
    Vulkan renderer on the activity's ANativeWindow) in a CMake tree of its own - small, so a change to the game does not
    rebuild it. `abi`: the pack interface id of the runtime it goes with (the launcher refuses a pack made for another);
    `content` / `layout`: pack_content.py's ids (another content id only says "a newer pack is available").
    Returns the unstripped library."""
    import toolchain as tc
    tree = tree or os.path.join(OUT, "cxx-launcher" + os.environ.get("SA_ANDROID_TREE", ""))
    defines = {
        "CMAKE_TOOLCHAIN_FILE": os.path.join(t["ndk"], "build", "cmake", "android.toolchain.cmake"),
        "CMAKE_MAKE_PROGRAM": t["ninja"],
        "ANDROID_ABI": "arm64-v8a",
        "ANDROID_PLATFORM": "android-%d" % API_LEVEL,
        "ANDROID_STL": "c++_static",
        "CMAKE_BUILD_TYPE": "Release",
        "SA_GLSLANG": t["glslang"],
        "FETCHCONTENT_SOURCE_DIR_SDL3": sdl_sources(),  # the same SDL as the game's (and its Java activity)
        "SA_FREETYPE_DIR": freetype_sources(),
        "SA_PACK_ABI_VALUE": abi,
        "SA_PACK_CONTENT_VALUE": content, "SA_PACK_LAYOUT_VALUE": layout,
        "SA_PACK_MIN_REVISION_VALUE": str(pack_revisions()[0]), "SA_PACK_REVISION_VALUE": str(pack_revisions()[1]),
        "LAUNCHER_GAME": GAME["id"],
        "Python3_EXECUTABLE": sys.executable,
    }
    os.makedirs(tree, exist_ok=True)
    tc.drop_foreign_cache(tree, os.path.join(ROOT, "launcher"))  # the source folder was renamed
    cmd = [t["cmake"], "-S", os.path.join(ROOT, "launcher"), "-B", tree, "-G", "Ninja"] + \
          ["-D%s=%s" % (k, v.replace(os.sep, "/")) for k, v in defines.items()]
    run(cmd)
    ninja(t, tree, ["sa_launcher"])
    return os.path.join(tree, "libsa_launcher.so")


def generated_dir(arg):
    for d in [arg] if arg else generated_places():
        if d and os.path.isfile(os.path.join(d, "ee", "register_functions.cpp")):
            d = os.path.join(d, "ee")  # the folder recompile.py wrote, given instead of its ee/
        if d and os.path.isfile(os.path.join(d, "register_functions.cpp")):
            return os.path.abspath(d)
    if arg:
        die("no recompiled code in " + arg + " (register_functions.cpp)", "no_generated_code")
    die("no recompiled code (generated-%s/ee): %s" % (app_ids.PACK_GAME, games.android_command("pack --recompile-if-needed <your iso>")), "no_generated_code")


def generated_places():
    """The folders the game's recompiled code (its ee/) can be in."""
    return [os.path.join(p, "ee") for p in ([] if app_ids.TITLES else [sa_paths.PATHS["generated"]]) + [ os.path.join(ROOT, "generated-" + app_ids.PACK_GAME)]
            + ([os.path.join(ROOT, "generated")] if GAME["tools"] == "tools" else [])]


def layout_or_die(fn, *args):
    """tools/table_layout.py's `fn`; a build whose host code and recompiled code disagree stops here."""
    try:
        return fn(*args)
    except table_layout.LayoutError as e:
        die(str(e), "table_layout")


def cmake_defines(t, generated, extra=None, tree="", tables=None, layout=MOVED_TABLES):
    """`layout`: False for a game whose tables stay where the disc has them (no numbers to compile in). `tables`: the generated-sa folder whose table addresses the host code is compiled with; None: the standard ones, which
    every game pack has (the shareable app). `tree`'s cached values are corrected."""
    sdl = sdl_sources()
    defines = {
        "CMAKE_TOOLCHAIN_FILE": os.path.join(t["ndk"], "build", "cmake", "android.toolchain.cmake"),
        "CMAKE_MAKE_PROGRAM": t["ninja"],
        "ANDROID_ABI": "arm64-v8a",
        "ANDROID_PLATFORM": "android-%d" % API_LEVEL,
        "ANDROID_STL": "c++_static",
        "CMAKE_BUILD_TYPE": "Release",  # the game is unplayable without optimisation
        # SA_ANDROID_LTO / _ARCH / _OPT / _FLAGS: compiler choices for measurements (docs/ANDROID.md "Speed on phones")
        "PS2X_LTO": os.environ.get("SA_ANDROID_LTO", "OFF"),
        "SA_ANDROID_ARCH": os.environ.get("SA_ANDROID_ARCH", DEFAULT_MARCH),
        "SA_ANDROID_OPT": os.environ.get("SA_ANDROID_OPT", "2"),
        "SA_ANDROID_FLAGS": os.environ.get("SA_ANDROID_FLAGS", ""),
        "PS2X_CPU": "ARM64",
        "PS2X_ENABLE_AGRESSIVE_LOGS": "OFF",
        # Lossless Scaling frame generation is built in (the player brings the Lossless.dll, docs/ANDROID.md "Frame generation
        # (LSFG)"; nothing runs without it). SA_ANDROID_LSFG=0: left out
        "SA_LSFG": "OFF" if os.environ.get("SA_ANDROID_LSFG", "1") == "0" else "ON",
        "SA_GAME": GAME["id"],
        "SA_GENERATED_DIR": generated,
        "SA_GLSLANG": t["glslang"],
        "FETCHCONTENT_SOURCE_DIR_SDL3": sdl,
        "PS2X_FFMPEG_CACHE_DIR": os.path.join(OUT, "ffmpeg"),  # FFmpeg (the movies), built once and kept
        "Python3_EXECUTABLE": sys.executable,
    }
    adreno = adrenotools_sources()
    if adreno:
        defines["SA_ADRENOTOOLS_DIR"] = adreno
    # imgui, zlib, sse2neon, rcheevos and libchdr at their pinned commits (a build never fetches a moving tag)
    try:
        for name in ("imgui", "zlib", "sse2neon", "rcheevos", "libchdr"):
            defines["FETCHCONTENT_SOURCE_DIR_" + name.upper()] = android_deps.source(name)
    except android_deps.DepError as e:
        dep_error(e)
    if layout:
        defines.update(layout_or_die(table_layout.cmake_table_defines, tree, tables))
    defines.update(app_ids.PHONE.get("cmake", {}))
    if app_ids.TITLES:
        defines[app_ids.PHONE["titles"]["setting"]] = app_ids.TITLE
    defines.update(extra or {})
    return defines


def configure(t, tree, defines, log=None):
    import source_times
    source_times.date_files()  # an updated source: only what changed is compiled
    import toolchain as tc
    tc.drop_foreign_cache(tree, ROOT)  # the source folder was renamed; `defines` holds every setting
    cmd = [t["cmake"], "-S", ROOT, "-B", tree, "-G", "Ninja"] + ["-D%s=%s" % (k, v.replace(os.sep, "/")) for k, v in defines.items()]
    if log is None:
        run(cmd)
        return
    print("+ " + " ".join(cmd), flush=True)
    with open(log, "w", encoding="utf-8") as f:
        if subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT).returncode != 0:
            die("setting up the Android build failed (log: %s)" % os.path.relpath(log, ROOT), "configure_failed", log)


def ninja(t, tree, targets, log=None):
    """Ninja for `targets`; with a log, its output goes there under a progress line ([done/total], launcher events)."""
    jobs = os.environ.get("SA_JOBS")
    cmd = [t["ninja"], "-C", tree] + (["-j", jobs] if jobs else []) + (["-k", "0"] if os.environ.get("SA_NINJA_KEEP_GOING") else []) + targets
    if log is None:
        run(cmd)
        return
    import toolchain as tc
    ok, progress = tc.ninja_logged(cmd, log, "[android] " + " ".join(targets))
    if not ok:
        die("the Android build failed (log: %s)" % os.path.relpath(log, ROOT), tc.build_failure(log), log)
    print(progress.summary())


def pack_abi(tree):
    with open(os.path.join(tree, "sa_pack_abi.txt"), encoding="utf-8") as f:
        return f.read().strip()


def native(t, generated, mode):
    """mode: runtime (the shareable app), smoke (the graphics test only), personal (the game inside libmain.so)."""
    tree = os.path.join(OUT, {"runtime": "cxx-runtime", "smoke": "cxx-smoke", "personal": "cxx"}[mode] + os.environ.get("SA_ANDROID_TREE", ""))
    extra = {"SA_ANDROID_PERSONAL": "ON" if mode == "personal" else "OFF"}
    # the runtime never sees generated code: an empty folder in its place
    gen = generated if mode == "personal" else os.path.join(OUT, "no-generated")
    tables = os.path.dirname(generated) if mode == "personal" else None  # the game inside: its own code's numbers
    defines = cmake_defines(t, gen, extra, tree, tables)
    if tables and MOVED_TABLES:
        import fast_functions
        fast_functions.make_fast(tables)
    configure(t, tree, defines)
    if MOVED_TABLES and (mode == "runtime" or (tables and table_layout.generated_layout(tables))):
        layout_or_die(table_layout.require_tree, tree, table_layout.generated_layout(tables) if tables else layout_or_die(table_layout.app_layout))
    adreno = "SA_ADRENOTOOLS_DIR" in defines
    # the device check's probe (its own process) and, with libadrenotools, its hook libraries: in every APK
    targets = (["smoke"] if mode == "smoke" else ["ps2EntryRunner", "smoke"]) + ["saprobe"] + (["sa_buildmalloc"] if app_ids.has("phone_build") else [])
    if adreno:
        targets += [h[3:-3] for h in ADRENOTOOLS_HOOKS]
    ninja(t, tree, targets)
    libs = os.path.join(OUT, "jniLibs", "arm64-v8a")
    os.makedirs(libs, exist_ok=True)
    main_so = os.path.join(libs, "libmain.so")
    if mode == "smoke" and os.path.exists(main_so):
        os.remove(main_so)  # a graphics-test APK holds no game code
    for h in ADRENOTOOLS_HOOKS:  # an earlier build's, when this one has none
        if os.path.exists(os.path.join(libs, h)):
            os.remove(os.path.join(libs, h))
    abi = pack_abi(tree) if mode == "runtime" else ""
    built = {"libsmoke.so": os.path.join(tree, "libsmoke.so"), "libsaprobe.so": os.path.join(tree, "libsaprobe.so"),
             "libsa_launcher.so": launcher_library(t, abi, None, *(app_pack_ids(tree, abi) if mode == "runtime" else ("", "")))}  # the app's front door: the shared launcher, hosted by LauncherActivity
    if "sa_buildmalloc" in targets:
        built["libsa_buildmalloc.so"] = os.path.join(tree, "libsa_buildmalloc.so")
    if adreno:
        for h in ADRENOTOOLS_HOOKS:
            built[h] = os.path.join(tree, "adrenotools", "src", "hook", h)
    if mode != "smoke":
        built["libmain.so"] = os.path.join(tree, "third_party", "PS2Recomp", "ps2xRuntime", "libmain.so")
    for name, src in built.items():
        run([t["strip"], "--strip-unneeded", "-o", os.path.join(libs, name), src])
    # what Gradle is told about the libraries: split (a runtime APK that loads a pack) and the pack interface id
    info = {"mode": mode, "abi": abi, "adrenotools": adreno}
    with open(os.path.join(OUT, "jniLibs", "build.json"), "w", encoding="utf-8") as f:
        json.dump(info, f)
    import android_phonebuild
    android_phonebuild.apk_notices(t["ndk"], OUT)
    if mode == "runtime":
        check_runtime(os.path.join(libs, "libmain.so"), generated_dir_or_none())
    if mode == "runtime" and app_ids.has("phone_build"):
        android_phonebuild.make(t, OUT, tree, API_LEVEL, run, ninja)  # building the pack on the phone itself
    else:
        android_phonebuild.clear(OUT)


def generated_dir_or_none():
    for d in generated_places():
        if os.path.isfile(os.path.join(d, "register_functions.cpp")):
            return d
    return None


def check_runtime(lib, generated):
    """The app's libmain.so must hold no recompiled code: none of the generated functions' names (fn_XXXXXXXX_..., FUN_XXXXXXXX_...) and
    none of the generated table's symbols. Stops the build if it finds one."""
    with open(lib, "rb") as f:
        data = f.read()
    bad = [s for s in (b"g_ps2RecompiledFunctionTable[", b"saOverlayLookup_", b"vu1c_p0_", b"GeneratedFunctionTableInitializer")
           if s in data]
    if re.search(rb"(fn|FUN)_[0-9A-Fa-f]{8}_0x[0-9a-f]+", data):
        bad.append(b"fn_XXXXXXXX_0x...")
    if bad:
        die("libmain.so contains generated code (%s): the runtime must not" % ", ".join(b.decode() for b in bad))
    print("[android] libmain.so: no generated code (%.1f MB)" % (len(data) / 1e6))


def keygen(path):
    """A release key with keytool (JDK), written outside the repository; the passwords are asked for by keytool itself."""
    path = os.path.abspath(os.path.expanduser(path or DEFAULT_KEYSTORE))
    if android_keys.inside_a_repository(path):
        die("the keystore must live outside every repository (%s is inside one)" % path)
    if os.path.exists(path):
        die("%s exists already: keep it (a new key can't update apps signed with it), or pass another --keystore" % path)
    keytool = shutil.which("keytool")
    if not keytool and os.environ.get("JAVA_HOME"):
        cand = os.path.join(os.environ["JAVA_HOME"], "bin", "keytool" + (".exe" if os.name == "nt" else ""))
        keytool = cand if os.path.isfile(cand) else None
    if not keytool:
        die("keytool not found: install a JDK 17+ (it is part of it)")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    alias = os.environ.get(app_ids.KEY_ENV[2], app_ids.KEY_ALIAS)
    print("[android] keytool asks for a password (and for a name for the certificate: any value will do).")
    r = subprocess.run([keytool, "-genkeypair", "-v", "-keystore", path, "-alias", alias, "-keyalg", "RSA", "-keysize", "4096",
                        "-validity", "10000"])
    if r.returncode != 0:
        die("keytool failed")
    try:
        os.chmod(path, 0o600)
    except OSError:
        pass
    print("\nKey written: %s\nBack it up and keep it private. Then, in the shell you build in:\n"
          "  export %s=%s\n  export %s=%s\n  export %s=<the password you chose>\n"
          "and: %s" % (path, app_ids.KEY_ENV[0], path, app_ids.KEY_ENV[2], alias, app_ids.KEY_ENV[1], games.android_command("build --release")))


def apk(t, release=False, aab=False):
    art = app_ids.PHONE.get("icon_art")  # explicit port artwork or the DiscTailor mark
    art = ["--art", os.path.join(ROOT, *art.split("/"))] if art else []
    run([sys.executable, "-I", "-X", "utf8", os.path.join(ROOT, "launcher", "make_icon.py"), "--android", os.path.join(OUT, "res")] + art)
    run([sys.executable, "-I", "-X", "utf8", os.path.join(ROOT, "tools", "android_icon.py"), os.path.join(OUT, "res")] + art)
    key_env = {}
    if release:
        try:
            key_env = android_keys.gradle_credentials()
        except android_keys.KeyError_ as e:
            if not ALLOW_DEBUG_KEY:
                die(str(e), "no_release_key")
            print("[android] WARNING: %s: the release APK is signed with this machine's DEBUG key (a try-out, not "
                  "shareable)" % e, file=sys.stderr)
    sdl = sdl_sources()
    gradlew = os.path.join(ROOT, "android", "gradlew.bat" if os.name == "nt" else "gradlew")
    prefetched = android_deps.gradle_home_dist()  # a prefetched Gradle (tools/deps.py fetch --platform android): no wrapper download
    if prefetched:
        gradlew = prefetched
    env = {k: v for k, v in os.environ.items() if k not in (*app_ids.KEY_ENV, "SA_KEYSTORE", "SA_KEYSTORE_PASS", "SA_KEY_ALIAS", "SA_KEY_PASS")}
    env["ANDROID_HOME"] = t["sdk"]
    env.update(key_env)  # the release key goes to Gradle's environment only
    info = {}
    try:
        with open(os.path.join(OUT, "jniLibs", "build.json"), encoding="utf-8") as f:
            info = json.load(f)
    except (OSError, ValueError):
        pass
    # a fresh package each time: Gradle's in-place update of an earlier APK leaves the replaced library's bytes in it
    shutil.rmtree(os.path.join(OUT, "gradle", "outputs", "apk"), ignore_errors=True)
    shutil.rmtree(os.path.join(OUT, "gradle", "intermediates", "apk"), ignore_errors=True)
    tasks = ["assembleRelease"] + (["bundleRelease"] if aab else []) if release else ["assembleDebug"]
    run([gradlew, "-p", os.path.join(ROOT, "android"), "--no-daemon"] + (["--offline"] if android_deps.offline() else []) + tasks +
        ["-PsaMinSdk=%d" % pins.MIN_SDK, "-PsaCompileSdk=%d" % pins.COMPILE_SDK, "-PsaBuildTools=" + pins.BUILD_TOOLS,
         "-PsaSdlDir=" + sdl.replace(os.sep, "/"), "-PsaOutDir=" + OUT.replace(os.sep, "/"), "-PrecompGame=" + GAME["id"], "-PsaAppId=" + APP_ID,
         "-PsaPackAbi=" + info.get("abi", ""), "-PsaMode=" + info.get("mode", "runtime"),
         "-PsaAdrenotools=" + ("true" if info.get("adrenotools") else "false")], env=env)
    kind = "release" if release else "debug"
    src = os.path.join(OUT, "gradle", "outputs", "apk", kind, "app-%s.apk" % kind)
    dst_dir = os.path.join(OUT, "out")
    os.makedirs(dst_dir, exist_ok=True)
    dst = os.path.join(dst_dir, APK_RELEASE if release else APK_NAME)
    shutil.copyfile(src, dst)
    import freshness  # what the app was built from (tools/release_check.py compares it with the tree)
    freshness.record_stamp(dst + ".build_info.json", "apk", ROOT, extra={"game": GAME["id"], "release": bool(release), "version": GAME.version()},
                           inputs_hash=freshness.apk_hash(ROOT, GAME))
    print("APK: %s (%.1f MB)" % (dst, os.path.getsize(dst) / 1e6))
    if release:
        import android_phonebuild
        android_phonebuild.lgpl_sources(OUT, dst_dir)
    if release and aab:
        bundle = os.path.join(OUT, "gradle", "outputs", "bundle", "release", "app-release.aab")
        shutil.copyfile(bundle, os.path.join(dst_dir, AAB_RELEASE))
        print("AAB: %s" % os.path.join(dst_dir, AAB_RELEASE))


# ---- the game pack ------------------------------------------------------------------------------------------------

def elf_sha1(iso):
    """sha1 of the disc's executable: from the disc when there is one, else the copy recompile.py extracted (build/elf)."""
    import importlib
    import recompile
    import sa_disc
    disc = importlib.import_module(GAME["disc_module"])  # another game's module tells sa_disc which executable it needs
    title = app_ids.TITLE
    known = (disc if title else sa_disc).KNOWN_GAMES[app_ids.PACK_GAME]
    elf = os.path.join(recompile.tc.BUILD, "elf", recompile.ELF_NAMES[title]) if title else recompile.ELF
    if iso:
        r = disc.check(iso, (title,)) if title else disc.check(iso)
        if not r.get("ok"):
            die("%s: %s" % (os.path.basename(iso), r.get("message")), "wrong_disc")
        sha1 = r["sha1"]
    elif os.path.isfile(elf):
        with open(elf, "rb") as f:
            sha1 = hashlib.sha1(f.read()).hexdigest()
    else:
        die("the disc is needed to make the pack (its executable's checksum goes into it): pass your .iso", "no_disc")
    if sha1 != known["sha1"]:
        die("the executable is not %s's: sha1 %s" % (known["title"], sha1), "wrong_disc")
    return sha1


def pack_entry_command(tree):
    """The compile command of the pack's own entry file in the pack's CMake tree (its flags are the pack's)."""
    with open(os.path.join(tree, "compile_commands.json"), encoding="utf-8") as f:
        return next(c["command"] for c in json.load(f) if c["file"].endswith("/pack_entry.cpp"))


def pack(t, generated_arg, recompile_iso, iso, out, allow_stale=False):
    import recompile
    import toolchain as tc
    started = time.time()
    game = app_ids.PACK_GAME
    own = GAME["tools"] != "tools" and not app_ids.TITLES  # its recompile.py has one place for the code, and no options about it
    root = os.path.abspath(generated_arg) if own and generated_arg else recompile.generated_root(game, generated_arg)
    iso = tc.requested_iso(iso or recompile_iso)
    why = recompile.why_recompile(game, root, disc=iso)
    if why and recompile_iso is not None:
        iso = iso or tc.find_iso()
        stage("recompile", "Recompiling the game from your disc (%s)" % why)
        recompile.recompile(iso, tc.build_env(), False, **({} if own else {"game": game, "out_dir": root}))
        why = recompile.why_recompile(game, root, disc=iso)
    if why == "no generated code yet":
        die("no recompiled code yet: recompile from your disc first (%s, or the launcher's build)"
            % games.android_command("pack --recompile-if-needed <your iso>"), "no_generated_code")
    if why and (iso or not allow_stale):
        die("the recompiled code cannot be used for this pack (%s). Recompile first: %s"
            % (why, games.android_command("pack --recompile-if-needed <your iso>")), "stale_generated")
    if why:
        print("[android] WARNING: packing out-of-date recompiled code (%s), as asked (--allow-stale)" % why)
    generated = generated_dir(os.path.join(root, "ee"))
    wrong = MOVED_TABLES and table_layout.differences(table_layout.generated_layout(root), layout_or_die(table_layout.standard_layout))
    if wrong:  # SA_RELOCATE_IDS=0, SA_ID_EXTRA=... or another source: no app could run this pack
        die("the recompiled code has the game's tables at other addresses than the app (%s%s): recompile without SA_RELOCATE_* / "
            "SA_*_EXTRA / SA_*_WIDE settings: tools/android.py pack --recompile-if-needed <your iso>"
            % ("; ".join(wrong[:3]), " ..." if len(wrong) > 3 else ""), "table_layout")
    stage("check", "Checking the disc's executable")
    sha1 = elf_sha1(iso)
    src = tc.source_version()
    source = (src.get("version") or "dev") + (" (%s)" % src["commit"][:10] if src.get("commit") else "")

    stage("configure", "Setting up the Android build of the pack")
    tree = os.path.join(OUT, "cxx-pack" + ("-" + app_ids.TITLE if app_ids.TITLE else "") + os.environ.get("SA_ANDROID_TREE", ""))  # SA_ANDROID_TREE: a variant's own tree
    os.makedirs(tree, exist_ok=True)
    work = tree if app_ids.TITLE else OUT  # each city owns its logs and stripped-library scratch
    if MOVED_TABLES:
        import fast_functions
        fast_functions.make_fast(os.path.dirname(generated))
    configure(t, tree, cmake_defines(t, generated, {"SA_ANDROID_PERSONAL": "OFF", "SA_PACK_ELF_SHA1": sha1,
                                                    "SA_PACK_SOURCE": source}, tree),
              log=os.path.join(work, "pack_configure.log"))
    if MOVED_TABLES:
        layout_or_die(table_layout.require_tree, tree)
    stage("compile", "Compiling the game for Android (arm64)")
    ninja(t, tree, ["ps2GameLibrary"], log=os.path.join(work, "pack_build.log"))

    stage("package", "Packing it into one file")
    lib = os.path.join(work, "pack", PACK_LIBRARY)
    os.makedirs(os.path.dirname(lib), exist_ok=True)
    run([t["strip"], "--strip-unneeded", "-o", lib, os.path.join(tree, "third_party", "PS2Recomp", "ps2xRuntime", PACK_LIBRARY)])
    stamp = recompile.read_stamp(root) or {}
    out = os.path.abspath(out or os.path.join(OUT, "out", PACK_NAME))
    info = device_pack.write_pack(lib, out, {  # the one writer of a pack (the on-phone build's too)
        "game": game,
        "abi": pack_abi(tree), "elf_sha1": sha1, "source": source,
        "commit": src.get("commit") or "", "version": src.get("version") or "",  # the app's versionName is VERSION (+ -debug)
        "arch": device_pack.arch_name(os.environ.get("SA_ANDROID_ARCH", DEFAULT_MARCH)),  # what an ARMv8.0 phone must know
        "generated_inputs": stamp.get("inputs", ""),
        # what the pack's code is made of (pack_content.py), from the flags this pack was compiled with, and where its tables sit
        "content": game_content(pack_abi(tree), pack_entry_command(tree), app_ids.TITLE),
        "content_rev": pack_revisions()[2],
        "layout": pack_content.layout_from_json(os.path.join(root, "relocate_tables.json"))})
    shutil.rmtree(os.path.dirname(lib), ignore_errors=True)
    print("Pack: %s (%.1f MB; the library %.1f MB), interface %s, %s" % (out, os.path.getsize(out) / 1e6, info["size"] / 1e6,
                                                                       info["abi"], tc._duration(time.time() - started)))
    print("It holds code recompiled from your own disc: for your own phone only, never share it. Copy it to the phone "
          "and import it in the app (Disc > Import game pack), or: " + games.android_command("push-pack"))
    event(result="ok", path=out.replace(os.sep, "/"), size=os.path.getsize(out), abi=info["abi"])


def jvm_check(sources, tests, main_class, *args):
    """Plain-Java app classes and their check compiled and run with the JDK (no Android, no Gradle): exits non-zero on
    a failure"""
    import tempfile
    java_home = os.environ.get("JAVA_HOME")
    javac = os.path.join(java_home, "bin", "javac") if java_home else shutil.which("javac")
    java = os.path.join(java_home, "bin", "java") if java_home else shutil.which("java")
    if not javac or not java:
        die("no JDK found (javac / java on PATH, or JAVA_HOME)")
    src = os.path.join(ROOT, "android", "app", "src")
    pkg = os.path.join("io", "github", "batinium", "sarecomp")
    with tempfile.TemporaryDirectory() as out:
        run([javac, "-d", out] + [os.path.join(src, "main", "java", pkg, f) for f in sources]
            + [os.path.join(src, "test", "java", pkg, f) for f in tests])
        code = subprocess.call([java, "-cp", out, "io.github.batinium.sarecomp." + main_class] + list(args))
    if code:
        sys.exit(code)


def touch_check(java_too=False):
    """The touch controls' core (src/platform/touch, the same on every platform) checked on this computer
    (tools/touch_check.py); java_too: also the retired Java fallback's TouchLayoutCheck with the JDK. Exits non-zero on
    a failure."""
    code = subprocess.call([sys.executable, os.path.join(ROOT, "tools", "touch_check.py")])
    if code:
        sys.exit(code)
    if java_too:
        jvm_check(["TouchLayout.java"], ["TouchLayoutCheck.java"], "TouchLayoutCheck")


def device_check():
    """DeviceCheck's verdicts (Settings > Device, docs/ANDROID.md "Device support") for fake GPUs and drivers, and
    GameStart's rules (the environment Play may hand over, when the game's process counts as running)"""
    jvm_check(["DeviceCheck.java", "DeviceReport.java", "LaunchGuard.java"], ["DeviceCheckTest.java"], "DeviceCheckTest")
    jvm_check(["GameStart.java"], ["GameStartCheck.java"], "GameStartCheck")  # what Play hands the game, and when it runs
    jvm_check(["ProcessTree.java"], ["ProcessTreeCheck.java"], "ProcessTreeCheck")  # what the pack build stops with itself
    jvm_check(["GpuDriverZip.java", "FlatJson.java"], ["GpuDriverZipCheck.java"], "GpuDriverZipCheck")  # a custom driver package's import


def mods_check():
    """Mods on a phone (docs/MODS.md "On Android and iPad"): the shared C++ installer's desktop test, then the Java
    half of picking a mod (ModImportCheck) on this computer's JVM"""
    code = subprocess.call([sys.executable, os.path.join(ROOT, "tools", "mod_install_check.py")])
    if code:
        sys.exit(code)
    jvm_check(["ModImport.java"], ["ModImportCheck.java"], "ModImportCheck")


def storage_check(card=None):
    """Moving the mods to an SD card and back (StorageMove.java), stopped at every step, on this computer's JVM; `card`: a folder on
    another disk (a FAT image) to be the card"""
    jvm_check(["FileTree.java", "StorageMove.java"], ["StorageMoveCheck.java"], "StorageMoveCheck", *([card] if card else []))


def launcher_check():
    """The launcher's Android library built for arm64 with the NDK, in a scratch tree (build/android/cxx-launcher-check):
    compiles and links libsa_launcher.so with SDL3, FreeType and the bundled font, and checks what the activity needs from
    it (SDL_main, the JNI entry points of LauncherBridge, no fontconfig). No game, no APK, no device."""
    t = tools()
    lib = launcher_library(t, "", os.path.join(OUT, "cxx-launcher-check"))
    nm = os.path.join(os.path.dirname(t["strip"]), "llvm-nm" + (".exe" if os.name == "nt" else ""))
    out = subprocess.run([nm, "-D", "--defined-only", lib], capture_output=True, text=True, errors="replace").stdout
    wanted = ["SDL_main", "Java_io_github_batinium_sarecomp_LauncherBridge_nativeInit",
              "Java_io_github_batinium_sarecomp_LauncherBridge_nativePicked", "Java_org_libsdl_app_SDLActivity_nativeRunMain"]
    missing = [w for w in wanted if w not in out]
    if missing:
        die("libsa_launcher.so does not export: " + ", ".join(missing))
    print("libsa_launcher.so: %.1f MB, exports %s" % (os.path.getsize(lib) / 1e6, ", ".join(wanted)))


def adb(t):
    path = os.path.join(t["sdk"], "platform-tools", "adb" + (".exe" if os.name == "nt" else ""))
    return path if os.path.isfile(path) else (shutil.which("adb") or die("adb not found"))


def say(a, data, text):
    """--json: the data as one JSON line; else the text."""
    print(json.dumps(data) if a.json else text)


def admin_command(a):
    """keygen --auto, key-status, key-backup, doctor, licences, accept-licences, setup, pins, fetch-deps: scriptable, no questions."""
    try:
        if a.command == "keygen":
            if not a.auto:
                keygen(a.keystore)
                return 0
            st = android_keys.keygen_auto(a.keystore)
            st["created_now"] = True
            say(a, {k: st[k] for k in ("keystore", "alias", "fingerprint_sha256", "backup_hint", "password_store", "created_now")},
                "Release key written: %s\nalias %s, certificate SHA-256 %s\nits password is kept in: %s\n%s"
                % (st["keystore"], st["alias"], st["fingerprint_sha256"], android_keys.password_hint(st["keystore"], st["alias"], st["password_store"]),
                   st["backup_hint"]))
        elif a.command == "key-status":
            st = android_keys.status(a.keystore)
            say(a, st, "%s: %s\ncertificate SHA-256 %s\npassword: %s" % (
                st["keystore"], "present" if st["exists"] else "none yet (python3 tools/android.py keygen --auto)", st["fingerprint_sha256"] or "-",
                "readable (%s)" % st["password_store"] if st["password_available"] else "not available"))
            return 0 if st["exists"] and st["password_available"] else 1
        elif a.command == "key-backup":
            if not a.to:
                die("key-backup needs --to DIR (a USB stick or a cloud folder; never inside a repository)", "usage")
            r = android_keys.backup(a.to, a.with_password)
            say(a, r, "Copied to %s:\n  %s%s" % (r["backup_dir"], "\n  ".join(r["files"]),
                                                  "" if r["password_exported"] else "\nThe password is not in the copy: see release-key-README.txt for where it is kept (--with-password to include it)."))
        elif a.command == "doctor":
            import android_doctor
            r = android_doctor.report()
            if a.json:
                print(json.dumps(r))
            else:
                android_doctor.print_report(r)
            return 0 if r["ok"] else 1
        elif a.command == "licences":
            import android_doctor
            return android_doctor.main_licences(a.json, a.all_licences)
        elif a.command == "accept-licences":
            import android_doctor
            import android_env
            ok = android_doctor.accept_licences(all_licences=a.all_licences)
            say(a, {"accepted": ok}, "Android SDK licences accepted." if ok else "The licences could not be accepted.")
            return 0 if ok else 1
        elif a.command == "setup":
            import android_doctor
            return android_doctor.setup(a.accept_licences, a.dry_run, a.all_licences)
        elif a.command == "pins":
            print(json.dumps(pins.as_json(), indent=1))
        elif a.command == "fetch-deps":
            android_deps.fetch_all(a.to or os.path.join(OUT, "deps"))
    except android_keys.KeyError_ as e:
        die(str(e), "key_error")
    except android_deps.DepError as e:
        die(str(e), "dependency_failed")
    except Exception as e:  # android_env.InstallError
        if type(e).__name__ == "InstallError":
            die(str(e), "install_failed")
        raise
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["build", "apk", "pack", "install", "push-pack", "log", "touch-check", "device-check", "mods-check", "storage-check", "launcher-check", "keygen", "key-status", "key-backup", "doctor", "licences", "accept-licences", "setup", "pins", "fetch-deps"])
    ap.add_argument("--game", help="sa (San Andreas, the default), bully or stories")
    ap.add_argument("--title", help="stories: which city's pack, vcs or lcs (default: the disc's)")
    ap.add_argument("--release", action="store_true", help="build / apk: the release APK, signed with SA_KEYSTORE (docs/SIDELOAD.md)")
    ap.add_argument("--aab", action="store_true", help="with --release: also the Android App Bundle")
    ap.add_argument("--keystore", help="keygen: where to write the key (default %s)" % DEFAULT_KEYSTORE)
    ap.add_argument("--smoke", action="store_true", help="build: the graphics test only")
    ap.add_argument("--java", action="store_true", help="touch-check: also the retired Java overlay's layout check")
    ap.add_argument("--opt", choices=("quick", "lto"),
                    help="build / pack: quick = no link-time optimisation (the default: the pack's link stays short), "
                         "lto = ThinLTO (a longer link, its own build trees: ...-lto)")
    ap.add_argument("--personal", action="store_true", help="build: the recompiled code inside libmain.so (personal APK)")
    ap.add_argument("--generated", help="the recompiled code's folder (generated-sa, or its ee/)")
    ap.add_argument("--recompile-if-needed", nargs="?", const="", metavar="ISO",
                    help="pack: recompile from the disc first when the code isn't current")
    ap.add_argument("--iso", help="pack: your disc image, for its executable's checksum (default: the one recompiled)")
    ap.add_argument("--out", help="pack: where to write the pack (default build/android/out/%s)" % PACK_NAME)
    ap.add_argument("--auto", action="store_true", help="keygen: no questions: a random password kept in the system's credential store")
    ap.add_argument("--json", action="store_true", help="keygen --auto, key-status, key-backup, doctor, licences: machine-readable output")
    ap.add_argument("--to", help="key-backup: the folder to copy the key into (never inside a repository); storage-check: a folder on "
                                 "another disk to be the card")
    ap.add_argument("--with-password", action="store_true", help="key-backup: also write the password (a private file next to the copy)")
    ap.add_argument("--allow-debug-key", action="store_true", help="build / apk --release: with no release key, sign with the debug key (try-out)")
    ap.add_argument("--allow-stale", action="store_true", help="pack: allow out-of-date code when no disc is selected (for tests)")
    ap.add_argument("--serial", help="install / push-pack / log: the phone (adb serial; default: the chosen one, or the only one)")
    ap.add_argument("--remove", action="store_true", help="push-pack: delete the pack's copy from the phone's storage (the app keeps its own)")
    ap.add_argument("--offline", action="store_true", help="never touch the network: use SA_DEPS_DIR (tools/deps.py fetch --platform android)")
    ap.add_argument("--accept-licenses", "--accept-licences", dest="accept_licences", action="store_true",
                    help="setup: the person has read and accepted the Android SDK licences")
    ap.add_argument("--all-licences", "--all-licenses", dest="all_licences", action="store_true",
                    help="licences / accept-licences / setup: every licence the SDK knows, not only those our packages need")
    ap.add_argument("--dry-run", action="store_true", help="setup: only say what would be installed")
    ap.add_argument("--progress", choices=("text", "json"), default="text", help="json: progress events (the launcher)")
    a = ap.parse_args()
    if a.progress == "json":
        os.environ["SA_PROGRESS"] = "json"
    if a.smoke and a.personal:
        ap.error("--smoke or --personal, not both")
    if a.aab and not a.release:
        ap.error("--aab goes with --release")
    global ALLOW_DEBUG_KEY
    ALLOW_DEBUG_KEY = a.allow_debug_key
    if a.opt:  # read by cmake_defines and the tree names; a variant's own trees, so quick and lto builds keep each other's objects
        os.environ["SA_ANDROID_LTO"] = "THIN" if a.opt == "lto" else "OFF"
        if a.opt == "lto" and not os.environ.get("SA_ANDROID_TREE"):
            os.environ["SA_ANDROID_TREE"] = "-lto"
    if a.offline:
        os.environ["SA_OFFLINE"] = "1"
    if a.command in ("keygen", "key-status", "key-backup", "doctor", "licences", "accept-licences", "setup", "pins", "fetch-deps"):
        sys.exit(admin_command(a) or 0)
    if a.command == "keygen":
        keygen(a.keystore)
        return
    if a.command == "touch-check":
        touch_check(a.java)
        return
    if a.command == "device-check":
        device_check()
        return
    if a.command == "mods-check":
        mods_check()
        return
    if a.command == "storage-check":
        storage_check(a.to)
        return
    if a.command == "launcher-check":
        launcher_check()
        return
    if a.command == "push-pack":
        import phone
        d = phone.pick_device(a.serial)
        src = a.out or os.path.join(OUT, "out", PACK_NAME)
        if a.remove:
            phone.push_pack_to(d, src, remove=True)
            return
        if not os.path.isfile(src):
            die("no pack at %s: python3 tools/android.py pack first" % src, "no_pack")
        phone.push_pack_to(d, src)
        return
    t = tools()
    if a.command == "build":
        mode = "smoke" if a.smoke else "personal" if a.personal else "runtime"
        native(t, generated_dir(a.generated) if mode == "personal" else None, mode)
        apk(t, a.release, a.aab)
    elif a.command == "apk":
        apk(t, a.release, a.aab)
    elif a.command == "pack":
        pack(t, a.generated, a.recompile_if_needed, a.iso, a.out, a.allow_stale)
    elif a.command == "install":
        import phone
        name = APK_RELEASE if a.release else APK_NAME
        apk_path = os.path.join(OUT, "out", name)
        if not os.path.isfile(apk_path):
            die("no app at %s: python3 tools/android.py build%s first" % (apk_path, " --release" if a.release else ""), "no_apk")
        d = phone.pick_device(a.serial)
        phone.adb_run([adb(t), "-s", d["serial"], "install", "-r", "--user", "0", apk_path], "Installing the app")
    elif a.command == "log":
        import phone
        d = phone.pick_device(a.serial)
        subprocess.run([adb(t), "-s", d["serial"], "logcat", "-s", "sa", "SDL", "SDL/APP", "AndroidRuntime", "DEBUG"])


if __name__ == "__main__":
    main()
