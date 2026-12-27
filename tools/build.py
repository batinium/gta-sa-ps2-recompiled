#!/usr/bin/env python3
"""Build the game (configures CMake the first time).

    python tools/build.py                       build sa (build/sa[.exe], with its DLLs and sa.ini)
    python tools/build.py --recompile [ISO]     recompile from your disc first, then build - the whole pipeline
    python tools/build.py --recompile-if-needed [ISO]   the same, recompiling only when generated code is not current
    python tools/build.py --install-deps        Linux: install the missing packages (the desktop's password prompt)
    python tools/build.py --progress json       also print `@sa {...}` events (toolchain.py)
    python tools/build.py --quick               no link-time optimisation: fast rebuilds while changing code
    python tools/build.py --iop-tests           build and run the IOP / SPU2 unit tests (build/iop_tests, no disc)
    python tools/build.py --launcher            build the launcher (GTASALauncher.app / GTASALauncher[.exe] in the
                                                repository root; no disc, no generated code)
    python tools/build.py --check-deps          Linux: list the missing packages and the command that installs them
    python tools/build.py --opt none|lto|pgo    optimisation of the game, kept until changed: lto (default; ThinLTO with the
                                                profile that comes with the source), none (= --quick), pgo (ThinLTO with a
                                                profile trained here: --train; docs/PERFORMANCE.md)
    python tools/build.py --no-profile          ThinLTO without any profile (also SA_PGO=0), kept until --opt lto
    python tools/build.py [--game sa] [--generated DIR] [--recompile ISO] [--quick]

The optimisation is kept in the CMake cache: after --quick every build stays quick until `--opt lto`. Switching
recompiles the whole game (~6-10 min). The last line of each build says which one was built.

ISO defaults to SA_ISO, iso=... in build/sa.ini or sa.ini, or a '*San Andreas*.iso' (or .chd) in the repository root.
"""
import argparse
import filecmp
import json
import os
import plistlib
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


import bundled  # noqa: E402
import games  # noqa: E402
import progress  # noqa: E402

if __name__ == "__main__":
    import games  # noqa: E402  a source that is for another game (tools/games/*.json): its own script does it, as it was asked for here
    games.hand_to_own_script("build.py")
if __name__ == "__main__":
    progress.apply_game_arg()  # --game NAME -> SA_TOOLS_GAME before toolchain reads it
import toolchain as tc  # noqa: E402
if __name__ == "__main__" and not os.environ.get("SA_NO_SLOT"):
    import slots  # noqa: E402
    slots.acquire("build")  # shared machine: at most SA_BUILD_SLOTS (1) build at a time, see tools/slots.py


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--recompile", nargs="?", const="", metavar="ISO",
                    help="run tools/recompile.py first (disc image optional, see above)")
    ap.add_argument("--target", default="ps2EntryRunner", help="CMake target (default: the game, ps2EntryRunner)")
    ap.add_argument("--reconfigure", action="store_true", help="run CMake configure again")
    ap.add_argument("-v", "--verbose", action="store_true", help="show all build output")
    ap.add_argument("--iop-tests", action="store_true", help="build and run the ps2xIOP unit tests (SPU2 and imports) instead")
    ap.add_argument("--launcher", action="store_true", help="build the launcher (docs/LAUNCHER.md) instead of the game")
    ap.add_argument("--bundle-source", action="store_true",
                    help="with --launcher: put this source (git-tracked files: no game data) into the app, so it builds "
                         "the game on its own, without a clone (docs/LAUNCHER.md \"A self-contained launcher\")")
    ap.add_argument("--no-docs", action="store_true",
                    help="with --bundle-source: leave the documentation out of the package (it is in the repository)")
    ap.add_argument("--opt", choices=("none", "lto", "pgo"), help="optimisation of the game (kept until changed)")
    ap.add_argument("--quick", action="store_true", help="same as --opt none: fast rebuilds, slower game")
    ap.add_argument("--train", action="store_true", help="with --opt pgo: train a new profile first (about 25 minutes)")
    ap.add_argument("--no-profile", action="store_true", help="ThinLTO without the profile that comes with the source")
    ap.add_argument("--check-deps", action="store_true", help="Linux: check the build dependencies and stop")
    ap.add_argument("--install-deps", action="store_true",
                    help="Linux: install the missing packages (pkexec: the desktop's password prompt) and stop")
    ap.add_argument("--recompile-if-needed", nargs="?", const="", metavar="ISO",
                    help="recompile first only when the generated code is not current")
    ap.add_argument("--progress", choices=("text", "json"), default="text", help="json: structured progress events")
    ap.add_argument("--game", choices=tc.GAMES, default="sa", help="the game: sa (default)")
    ap.add_argument("--generated", metavar="DIR",
                    help="generated code folder: the folder recompile.py wrote (or its ee/); default generated-sa/ or generated/")
    a = ap.parse_args()
    if a.game != tc.GAME:
        ap.error("--game %s, but the tools were set up for %s" % (a.game, tc.GAME))
    if a.progress == "json":
        tc.set_json_progress()
    if a.quick:
        if a.opt not in (None, "none"):
            ap.error("--quick is --opt none; it can't be combined with --opt " + a.opt)
        a.opt = "none"
    if a.no_profile:
        if a.opt not in (None, "lto"):
            ap.error("--no-profile is for --opt lto")
        a.opt = "lto"
    if a.recompile is not None and a.recompile_if_needed is not None:
        ap.error("--recompile and --recompile-if-needed: one or the other")

    sign = "" if a.check_deps or a.install_deps else tc.path_sign_message(tc.ROOT, tc.BUILD)
    if sign and (not a.launcher or ";" in tc.ROOT + tc.BUILD):  # the launcher builds beside & and ^: its Folder step can change the folder
        tc.fail(sign, "path_sign")
    if tc.IS_WINDOWS and not (a.check_deps or a.install_deps or a.launcher):
        check_path_room()  # before anything is downloaded (llvm-mingw, CMake, the dependencies)
    env = tc.build_env()
    if a.check_deps:
        if tc.IS_WINDOWS:
            sys.exit(0)
        sys.exit(0 if tc.check_linux_deps(env) else 1)
    if a.install_deps:
        sys.exit(install_deps(env))
    import source_times
    source_times.date_files()  # an updated source: what changed is compiled, the rest not
    if a.launcher:  # its own CMake project: no generated code, no disc
        ok = build_launcher(env, a.verbose)
        if ok and a.bundle_source:
            bundle_source(docs=not a.no_docs, game=tc.GAME)
        sys.exit(0 if ok else 1)
    tc.fix_future_files()  # else Ninja re-runs CMake until it gives up (a release zip from another time zone)
    if not tc.IS_WINDOWS and not os.path.isfile(os.path.join(tc.BUILD_DIR, "build.ninja")) and not tc.check_linux_deps(env):
        tc.fail("missing build dependencies (above)")
    if a.iop_tests:
        sys.exit(iop_tests(env))
    import recompile
    gen = recompile.generated_root(a.game, a.generated)
    import local_codepack
    iso = local_codepack.ensure_generated(tc, recompile, a.game, gen, a.recompile, a.recompile_if_needed,
                                          lambda path: recompile.recompile(path, env, a.verbose, game=a.game, out_dir=gen))
    if not os.path.isdir(os.path.join(gen, "ee")):
        if a.target == "ps2EntryRunner":
            tc.fail("no generated code in " + tc.show(gen) + ": the game's code is translated from your own disc. Run "
                    "`python3 tools/build.py --game sa --recompile /path/to/your/sa.iso` (USA, v1.03)", "no_generated_code")
        print("[build] no generated code yet: run with --recompile (only the tools will be built) - looked in " + tc.show(gen))
    stale = None
    if a.recompile is None and a.recompile_if_needed is None and os.path.isdir(os.path.join(gen, "ee")):
        stale = recompile.why_recompile(a.game, gen)
        if stale:
            print("[build] WARNING: the generated code in %s is stale: %s. Building it anyway; recompile with "
                  "--recompile <your SA iso> (or --recompile-if-needed)" % (tc.show(gen), stale))

    defines = None
    if a.opt == "none":
        defines = {"PS2X_LTO": "OFF", "PS2X_PGO": ""}
    elif a.opt == "lto" or (a.opt is None and follows_shipped_profile()):
        import pgo_profile
        # OFF: switched off by hand, kept; "" : no profile that fits (an older source, an older compiler)
        profile = "OFF" if a.no_profile else pgo_profile.shipped(env) if a.target == "ps2EntryRunner" else ""
        if a.opt == "lto" or profile != (tc.cached_value(tc.BUILD_DIR, "PS2X_PGO") or ""):
            defines = {"PS2X_LTO": "THIN", "PS2X_PGO": profile}
    elif a.opt == "pgo":
        if a.train or not os.path.isfile(PROFDATA):
            train(env, a.verbose, a.game, gen, a.recompile or a.recompile_if_needed)
        defines = {"PS2X_LTO": "THIN", "PS2X_PGO": PROFDATA.replace(os.sep, "/")}
    game_defines = recompile.cmake_game_defines(tc.BUILD_DIR, a.game, gen)
    if game_defines:
        defines = dict(defines or {}, **game_defines)
    import fast_functions
    fast_functions.make_fast(gen)  # second versions of the busiest functions, from the generated code as it is now
    tc.configure(env, force=a.reconfigure or configured_without_game(gen), defines=defines)
    diag = tc.build_diagnostics_line(env)
    print(diag)
    print(f"[build] building {a.target}")
    tc.stage("compile", "Compiling the game" if a.target == "ps2EntryRunner" else "Building " + a.target)
    link_stage = game_link_stage() if a.target == "ps2EntryRunner" else None
    if not build_with_lto_recovery(env, a.target, link_stage, a.verbose, diag):
        sys.exit(1)
    if a.target == "ps2EntryRunner":
        if not os.path.isfile(GAME_EXE):
            tc.fail("build finished but " + tc.show(GAME_EXE) + " is missing", "build_failed")
        move_from_old_place()
        if iso:
            iso = remember_iso(iso)
        write_build_info(iso, a.game, gen)
        print("[build] ok: " + tc.show(GAME_EXE) + " (" + built_opt() + ")")
        if stale:
            print("[build] WARNING: built from stale generated code (%s): recompile" % stale)
        tc.event(result="ok", exe=tc.show(GAME_EXE).replace(os.sep, "/"), opt=built_opt())


GAME_EXE = tc.SA_EXE


BUILD_INFO = os.path.join(tc.BUILD, "build_info.json")


def write_build_info(iso, game="sa", gen=None):
    """build/build_info.json: what the game in build/ was built from."""
    import recompile
    import local_codepack
    gen = gen or recompile.generated_root(game)
    stamp = recompile.read_stamp(gen) or {}
    info = {"source": tc.source_version(), "inputs_hash": tc.game_inputs_hash(), "generated_inputs": stamp.get("inputs", ""),
            "generated_revision": local_codepack.stamp_revision(stamp), "opt": built_opt(),
            "cpu": tc.cached_value(tc.BUILD_DIR, "PS2X_CPU") or "AVX2", "iso": iso or "", "time": int(time.time()),
            "game": game, "generated": gen}
    # [sa] what the launcher's Graphics block offers (launcher/model/graphics.h): the Vulkan renderer next to D3D11 and
    # DLSS (Streamline) built in, from the CMake cache; absent in an older build_info.json (the launcher then guesses)
    if tc.IS_WINDOWS:
        on = lambda key: (tc.cached_value(tc.BUILD_DIR, key) or "").upper() in ("ON", "1", "TRUE", "YES")
        info["rhi_vulkan"] = on("SA_RHI_VULKAN")
        info["streamline"] = info["rhi_vulkan"] and on("SA_STREAMLINE")
    with open(BUILD_INFO, "w", encoding="utf-8") as f:
        json.dump(info, f, indent=1)


# Windows' 260-character path limit: the deepest file a build makes is the FetchContent stamp of a dependency, measured
# about 160 characters below the build folder (gta-vcs-recomp-android fd35f9b: 159); 180 keeps a margin.
DEEPEST_BELOW_BUILD = 180
WINDOWS_PATH_LIMIT = 260


def check_path_room(build=None):
    """Stop before downloading anything when the build folder is too deep for Windows' path limit (long paths enabled
    in Windows changes nothing for CMake and the compilers)."""
    build = os.path.abspath(build or tc.BUILD)
    room = WINDOWS_PATH_LIMIT - 1 - DEEPEST_BELOW_BUILD
    if len(build) <= room:
        return
    import games
    game = games.load()
    advice = "Choose a shorter data home in the launcher (Settings > Your data > Change folder), for example C:\\GTASA, or set SA_HOME=C:\\GTASA"
    if not game["data_home"]:  # built in this folder, or in the one chosen in Setup
        advice = "Move this folder to a short path, for example C:\\%s, or choose another build folder in the launcher" % game["id"]
    tc.fail("the build folder is too deep for Windows' 260-character path limit: %s (%d characters; at most about %d). %s" % (
        build, len(build), room, advice), "path_too_long")


LAUNCHER_BUILD = os.path.join(tc.BUILD, "launcher")
LAUNCHER_NAME = "GTASALauncher"


def build_launcher(env, verbose, game="sa", program=LAUNCHER_NAME):
    """launcher/ is a CMake project of its own (no generated code, no disc): built in build/launcher, the app in the
    repository root (next to tools/, which it runs). Another game than San Andreas (games/bully/bully.py launcher) gives its
    LAUNCHER_GAME and the launcher's file name."""
    tc.stage("launcher", "Building the launcher")
    if not tc.IS_WINDOWS and not tc.IS_MACOS and not tc.check_linux_deps(env, tc.LAUNCHER_LINUX_DEPS):
        tc.fail("missing packages for the launcher (above)", "missing_packages")
    # Refresh existing builds once, even if they cached an icon from a player's disc.
    icon = "disctailor" if game == "sa" else game
    mark = os.path.join(LAUNCHER_BUILD, "icon_source")
    was = ""
    if os.path.isfile(mark):
        with open(mark, encoding="utf-8") as f:
            was = f.read()
    if was != icon:
        for name in ("build.ninja", os.path.join("shaders", "launcher.icns"), os.path.join("shaders", "launcher_icon.h")):
            if os.path.isfile(os.path.join(LAUNCHER_BUILD, name)):
                os.remove(os.path.join(LAUNCHER_BUILD, name))
    if tc.drop_foreign_cache(LAUNCHER_BUILD, os.path.join(tc.ROOT, "launcher")) or tc.foreign_paths_dropped(LAUNCHER_BUILD, env) is not None or \
            tc.stale_tools(LAUNCHER_BUILD) or \
            tc.drop_other_compiler(LAUNCHER_BUILD, env) is not None or tc.python_changed(LAUNCHER_BUILD) or \
            bundled.outdated(LAUNCHER_BUILD, tc.LIBS_DIR) or not tc.is_set_up(LAUNCHER_BUILD):
        cmd = ["cmake", "-S", os.path.join(tc.ROOT, "launcher"), "-B", LAUNCHER_BUILD, "-G", "Ninja",
               "-DCMAKE_BUILD_TYPE=Release", "-DLAUNCHER_GAME=" + game] + tc.launcher_compiler_defines(env) + tc.ccache_defines() + tc.python_defines()
        cmd += tc.deps_defines(build_dir=LAUNCHER_BUILD)  # a release's deps/ or bundled/ (rcheevos, SDL3, ...): the launcher needs no git and no network either
        if tc.IS_MACOS or tc.bundled_tools():  # its Metal / Vulkan shader's compilers (built once from pinned sources)
            import shader_tools
            cmd += shader_tools.cmake_defines(env)
        if os.environ.get("SA_WAYLAND_PROTOCOLS_DIR"):
            cmd.append("-DSA_WAYLAND_PROTOCOLS_DIR=" + os.environ["SA_WAYLAND_PROTOCOLS_DIR"])
        log = os.path.join(tc.BUILD, "configure_launcher.log")
        before = os.path.isfile(os.path.join(LAUNCHER_BUILD, "CMakeCache.txt"))
        failed = tc.run_with_progress(cmd, log, "[build] configure launcher", env=env) != 0
        if failed and before:  # an old or half-made one can be the reason
            print("[build] setting the launcher up once more without its old CMake cache")
            tc.reset_cache(LAUNCHER_BUILD)
            failed = tc.run_with_progress(cmd, log, "[build] configure launcher", env=env) != 0
        if failed:
            print(tc.tail(log, 30))
            tc.fail("CMake configure of the launcher failed (build/configure_launcher.log)", tc.configure_failure(log), log)
    if not tc.cmake_build(env, program, "build_launcher.log", verbose, build_dir=LAUNCHER_BUILD):
        return False
    with open(mark, "w", encoding="utf-8") as f:
        f.write(icon)
    exe = program + ".app" if tc.IS_MACOS else tc.exe(program)
    import freshness  # the stamp tools/release_check.py and the live checks compare with the tree
    freshness.record_stamp(os.path.join(LAUNCHER_BUILD, "launcher_info.json"), "launcher", tc.ROOT, freshness.LAUNCHER_INPUTS,
                           extra=freshness.launcher_stamp_extra(game, tc.ROOT))
    print("[build] ok: " + exe)
    tc.event(result="ok", exe=exe)
    return True


# what never goes into the app's source copy, whatever a tree holds (the launcher's release.h rule, for a tree)
NEVER_IN_BUNDLE = (".iso", ".bin", ".cue", ".chd", ".cso", ".elf", ".img", ".mcd", ".ps2")


def not_needed(rel):
    """Whether a file of the source is left out of a package that builds the game (bundle_source, tools/package_appimage.py): the tests
    and the example mods, which carry game-like file names. Not the one example that is part of the game."""
    low = rel.lower()
    return low.startswith(("examples/", "tests/")) and not low.startswith(tc.RACES_SOURCE + "/")


def source_files():
    """The files of this source: git's list when this is a clone (nothing ignored can come along: no disc, no
    generated code, no build output), else the tree without build*/ generated*/ .git and what a package adds
    (bundled/)."""
    try:
        out = subprocess.run(["git", "ls-files", "-z"], cwd=tc.ROOT, capture_output=True, check=True).stdout
        return [f for f in out.decode("utf-8").split("\0") if f]
    except (OSError, subprocess.CalledProcessError):
        files = []
        for d, dirs, names in os.walk(tc.ROOT):
            rel = os.path.relpath(d, tc.ROOT)
            dirs[:] = [x for x in dirs if not (rel == "." and (x.startswith(("build", "generated", ".")) or x.endswith(".app") or
                                                               x in ("bundled", "python")))]
            files += [os.path.normpath(os.path.join(rel, n)) for n in names]
        return files


def app_identity(app):
    """The identifier and executable from this game's built bundle."""
    with open(os.path.join(app, "Contents", "Info.plist"), "rb") as f:
        info = plistlib.load(f)
    return info["CFBundleIdentifier"], info["CFBundleExecutable"]


def sign_app(app, identity=None, entitlements=None):
    """Signs the launcher bundle and checks the result; returns a label for what was done.
    identity: a codesign identity ("Developer ID Application: ..."; SA_CODESIGN_IDENTITY in the environment when None):
    hardened runtime and a secure timestamp, what notarization needs. Without one: ad hoc ("-"), which runs on this Mac
    and on others after the user clears the quarantine flag (docs/MACOS.md), and is labelled as such.
    entitlements: a plist path (SA_ENTITLEMENTS) for the hardened runtime; the launcher needs none by itself."""
    identity = identity if identity is not None else os.environ.get("SA_CODESIGN_IDENTITY", "")
    entitlements = entitlements or os.environ.get("SA_ENTITLEMENTS", "")
    bundle_id, program = app_identity(app)
    cmd = ["codesign", "--force", "--sign", identity or "-", "--identifier", bundle_id]
    if identity:
        cmd += ["--options", "runtime", "--timestamp"]
        if entitlements:
            cmd += ["--entitlements", entitlements]
    # the main executable first, then the bundle (Resources/source holds scripts, no code to sign separately)
    exe = os.path.join(app, "Contents", "MacOS", program)
    for target in (exe, app):
        r = subprocess.run(cmd + [target], capture_output=True, text=True, errors="replace")
        if r.returncode != 0:
            tc.fail("codesign failed on %s:\n%s" % (tc.show(target), (r.stderr or r.stdout).strip()), "codesign_failed")
    r = subprocess.run(["codesign", "--verify", "--deep", "--strict", "--verbose=2", app], capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        tc.fail("the signature of %s doesn't verify:\n%s" % (tc.show(app), (r.stderr or r.stdout).strip()), "codesign_failed")
    label = "signed: " + identity if identity else "ad hoc signature (not a Developer ID: Gatekeeper will ask on other Macs)"
    print("[build] " + label)
    return label


def bundle_source(docs=True, game="sa"):
    """The source the launcher builds the game from, inside the app (Resources/source on macOS, source/ next to the
    exe elsewhere): the app then needs no clone. At its first start it copies it to <data home>/source."""
    program = games.load(game, tc.ROOT)["launcher"]
    app = os.path.join(tc.ROOT, program + ".app") if tc.IS_MACOS else None
    # Windows / Linux: build/launcher-dist/ with the exe and source/ next to it - zip that folder to hand it on
    dist = os.path.join(tc.ROOT, "build", "launcher-dist")
    dest = os.path.join(app, "Contents", "Resources", "source") if app else os.path.join(dist, "source")
    shutil.rmtree(dest, ignore_errors=True)
    if not app:
        os.makedirs(dist, exist_ok=True)
        shutil.copy2(os.path.join(tc.ROOT, tc.exe(program)), os.path.join(dist, tc.exe(program)))
    count = size = 0
    for rel in source_files():
        low = rel.lower()
        if not_needed(rel):
            continue
        # private to the development checkout: the same folders the public tree leaves out
        if low.startswith(("internal/", ".claude/", "docs/media/", "docs/trailer/", "tools/trailer/")) or                 rel == "docs/HELPERS.md":
            continue
        # --no-docs: only the guide the launcher's Manual setup page opens stays
        if not docs and low.startswith("docs/") and rel != "docs/OFFLINE_SETUP.md":
            continue
        name = os.path.basename(rel)
        if low.endswith(NEVER_IN_BUNDLE) or name.upper().startswith(("SLUS_", "SLES_", "SCUS_")) or \
                low.split("/")[0].startswith("generated") or low.endswith(".app") or "/.app/" in low:
            tc.fail("refusing to bundle %s (game data must never be packaged)" % rel, "packaging_refused")
        src = os.path.join(tc.ROOT, rel)
        if not os.path.isfile(src):
            continue
        out = os.path.join(dest, rel)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        shutil.copy2(src, out)
        count += 1
        size += os.path.getsize(src)
    # the licences where somebody finds them without opening source/: in the app's Resources, or next to the launcher
    licences = os.path.join(app, "Contents", "Resources") if app else dist
    shutil.copy2(os.path.join(LAUNCHER_BUILD, "launcher_info.json"), os.path.join(licences, "launcher_info.json"))
    for name in ("LICENSE", "THIRD_PARTY_NOTICES.md"):
        shutil.copy2(os.path.join(tc.ROOT, name), os.path.join(licences, name))
    if tc.IS_MACOS:  # the bundle changed after the link: sign it again (ad hoc), as the link step does
        sign_app(app)
    print("[build] source bundled: %d files, %.1f MB in %s" % (count, size / 1e6, tc.show(dest)))
    tc.event(result="ok", bundled=dest, files=count, bytes=size)


def install_deps(env):
    """Linux: the packages the game's build lacks, installed through pkexec."""
    if tc.IS_WINDOWS:
        tc.fail("--install-deps is for Linux (on Windows the build downloads its tools by itself)", "unsupported")
    if tc.IS_MACOS:
        return install_clt()
    tc.stage("packages", "Installing the packages the build needs")
    missing = tc.linux_missing(env, quiet=True)
    if not missing:
        print("[deps] nothing to install: every build dependency is there")
        tc.event(result="ok", installed=[])
        return 0
    packages = [p for _, p in missing]
    for label, pkgs in missing:
        print("[deps] missing: %s (%s)" % (label, pkgs))
    if tc.steamos():  # pacman cannot write to the read-only system: the advice of --check-deps instead
        tc.fail(tc.STEAMOS_TEXT, "missing_packages")
    terminal = " ".join(tc.linux_packages_command(missing))
    if not terminal:
        tc.fail(tc.NO_PACKAGE_LIST_TEXT, "missing_packages")
    if not shutil.which("pkexec"):
        tc.fail("pkexec isn't installed: run this in a terminal, then check again:\n    " + terminal, "no_polkit")
    cmd = tc.linux_packages_command(missing, elevate="pkexec")
    if "--llvm-repo" in cmd:
        print("[deps] this release's clang is too old for the game: LLVM's repository (apt.llvm.org) is added first")
    print("[deps] " + " ".join(cmd))
    code = subprocess.call(cmd)
    if code == 126:
        tc.fail("the password prompt was cancelled; nothing was installed", "elevation_denied")
    if code == 127:
        tc.fail("no password prompt could be shown (no polkit agent): run this in a terminal, then check again:\n    " +
                terminal, "no_polkit")
    if code != 0:
        tc.fail("the package manager stopped with exit code %d (above)" % code, "install_failed")
    still = tc.linux_missing(env, quiet=True)
    if still:
        tc.fail("still missing after the install: " + ", ".join(label for label, _ in still), "install_failed")
    print("[deps] installed: " + " ".join(packages))
    tc.event(result="ok", installed=packages)
    return 0


def install_clt():
    """macOS: Apple's Command Line Tools through xcode-select --install."""
    tc.stage("packages", "Installing Apple's Command Line Tools")
    missing = tc.macos_missing()
    if not missing:
        print("[deps] nothing to install: the Command Line Tools are there (%s)" % tc.macos_developer_dir())
        tc.event(result="ok", installed=[])
        return 0
    print("[deps] " + " ".join(tc.CLT_INSTALL))
    code = subprocess.call(tc.CLT_INSTALL)
    if code != 0 and tc.macos_missing():
        tc.fail("xcode-select --install stopped with exit code %d: install the Command Line Tools from "
                "https://developer.apple.com/download/all/ (or Xcode), then check again" % code, "install_failed")
    print("[deps] macOS' installer is open: finish it, then check again")
    tc.event(result="started", installed=["Command Line Tools"])
    return 0


def configured_without_game(gen=None):
    """True when build/release was configured before the generated code existed."""
    if not os.path.isfile(os.path.join(gen or os.path.join(tc.ROOT, "generated"), "ee", "register_functions.cpp")):
        return False
    try:
        with open(os.path.join(tc.BUILD_DIR, "CMakeCache.txt"), encoding="utf-8", errors="replace") as f:
            return any(line.strip() == "PS2X_BUILD_RUNTIME:BOOL=OFF" for line in f)
    except OSError:
        return False


def move_from_old_place():
    """sa.exe used to be built in build/release/third_party/PS2Recomp/ps2xRuntime; it is now at the top of build/.
    The player's sa.ini moves with it (when build/ has none yet), and the old exe goes, so nobody starts a stale one."""
    new_dir = os.path.dirname(tc.game_exe(tc.BUILD_DIR))
    if os.path.normcase(new_dir) == os.path.normcase(tc.OLD_GAME_DIR):
        return
    old_ini, new_ini = os.path.join(tc.OLD_GAME_DIR, "sa.ini"), os.path.join(new_dir, "sa.ini")
    if os.path.isfile(old_ini) and not os.path.isfile(new_ini):
        shutil.copy2(old_ini, new_ini)
        print("[build] settings moved: " + tc.show(old_ini) + " -> " + tc.show(new_ini))
    for name in ("sa.exe", "sa.pdb", "sa", "sa.ini"):
        path = os.path.join(tc.OLD_GAME_DIR, name)
        # the old sa.ini only once build/'s is the same file (a different one stays for the player to look at)
        if os.path.isfile(path) and (name != "sa.ini" or (os.path.isfile(new_ini) and filecmp.cmp(path, new_ini, shallow=False))):
            try:
                os.remove(path)
                print("[build] removed the old " + tc.show(path) + " (the game is now in build/)")
            except OSError as e:
                print("[build] could not remove the old " + tc.show(path) + ": " + str(e))


def remember_iso(given):
    """Writes iso=<disc> into the sa.ini next to sa.exe when it has none, so the exe started on its own (a double
    click) finds the disc the build used. An iso= already there is the player's and stays. Returns the disc (None when
    none is known)."""
    try:
        iso = tc.find_iso(given, required=bool(given))
    except SystemExit:
        return None  # no disc known here: sa.exe looks next to itself, or is given one
    if not iso:
        return None
    ini = os.path.join(os.path.dirname(GAME_EXE), "sa.ini")
    lines = []
    if os.path.isfile(ini):
        with open(ini, encoding="utf-8", errors="replace") as f:
            lines = f.read().splitlines()
    if any(line.strip().lower().startswith("iso=") for line in lines):
        return iso
    with open(ini, "w", encoding="utf-8") as f:
        f.write("\n".join(lines + ["iso=" + iso]) + "\n")
    print("[build] disc for %s: %s (iso= in %s)" % (os.path.basename(GAME_EXE), iso, tc.show(ini)))
    return iso


def build_with_lto_recovery(env, target, link_stage, verbose, diag):
    """Build `target`, retrying ONCE if an LTO link crashes on an identifiable TU (excluding only that TU from LTO)."""
    lto_on = tc.lto_enabled(tc.BUILD_DIR)
    if tc.cmake_build(env, target, "build.log", verbose, link=link_stage, header=diag + "\n", emit_error=not lto_on):
        return True
    if not lto_on:
        return False
    log_path = os.path.join(tc.BUILD, "build.log")
    crash = tc.analyze_lto_link_crash(log_path, tc.BUILD_DIR)
    if not crash or (not crash["sources"] and not crash["unity_objs"]):
        tc.emit_build_error(target, "build.log")
        return False
    try:
        shutil.copy2(log_path, os.path.join(tc.BUILD, "build_lto_crash.log"))
    except OSError:
        pass
    recovered = []
    if crash["sources"]:
        existing = [p for p in (tc.cached_value(tc.BUILD_DIR, "SA_NO_LTO_SOURCES") or "").split(";") if p.strip()]
        merged = list(existing)
        for src in crash["sources"]:
            norm = src.replace(os.sep, "/")
            if norm not in merged:
                merged.append(norm)
        recovered += [os.path.basename(p) for p in crash["sources"]]
        print("[build] LTO link crashed on %s; retrying once with only that TU excluded from LTO (-fno-lto)" %
              ", ".join(recovered))
        tc.configure(env, force=True, defines={"SA_NO_LTO_SOURCES": ";".join(merged)})
    unity_ok = True
    for uobj in crash["unity_objs"]:
        recovered.append(os.path.basename(uobj))
        print("[build] LTO link crashed on %s; recompiling that unity batch without LTO and retrying link once" % uobj)
        if not tc.recompile_obj_without_lto(tc.BUILD_DIR, uobj, env):
            unity_ok = False
    if not unity_ok and not crash["sources"]:
        tc.emit_build_error(target, "build.log")
        return False
    retry_diag = tc.build_diagnostics_line(env, note="lto-crash-retry=" + ",".join(recovered))
    print(retry_diag)
    tc.stage("compile", "Compiling the game" if target == "ps2EntryRunner" else "Building " + target)
    return tc.cmake_build(env, target, "build.log", verbose, link=link_stage, header=retry_diag + "\n", emit_error=True)


def game_link_stage():
    """(kind, title) of the game's link when it is a step of its own (toolchain.cmake_build): with link-time
    optimisation it is the longest step of a build. A quick build's link takes seconds: no stage."""
    lto = tc.cached_value(tc.BUILD_DIR, "PS2X_LTO") or "OFF"
    if lto.upper() not in ("THIN", "FULL"):
        return None
    if (tc.cached_value(tc.BUILD_DIR, "PS2X_PGO") or "") not in NO_PROFILE:
        return "pgo", "Linking and optimising the game (ThinLTO + profile)"
    return lto.lower(), "Linking and optimising the game (%s)" % ("ThinLTO" if lto.upper() == "THIN" else "LTO")


def built_opt():
    """The optimisation the CMake cache of build/release holds, for the last line of a build."""
    cache = {}
    try:
        with open(os.path.join(tc.BUILD_DIR, "CMakeCache.txt"), encoding="utf-8", errors="replace") as f:
            for line in f:
                key, sep, value = line.partition("=")
                if sep and key.split(":")[0] in ("PS2X_LTO", "PS2X_PGO"):
                    cache[key.split(":")[0]] = value.strip()
    except OSError:
        return "optimisation unknown"
    cpu = tc.cached_value(tc.BUILD_DIR, "PS2X_CPU") or "AVX2"
    cpu = "" if cpu == "AVX2" else ", for %s CPUs" % cpu
    if cache.get("PS2X_PGO", "") not in NO_PROFILE and cache.get("PS2X_LTO") == "THIN":
        return "optimised: ThinLTO + profile-guided" + cpu
    if cache.get("PS2X_LTO") == "THIN":
        return "optimised: ThinLTO" + cpu
    if cache.get("PS2X_LTO") == "FULL":
        return "optimised: full LTO" + cpu
    return "quick build, not optimised - python tools/build.py --opt lto for the game to play" + cpu


PGO_DIR = os.path.join(tc.BUILD, "pgo")
PROFDATA = os.path.join(PGO_DIR, "sa.profdata")
PGO_BUILD = os.path.join(tc.BUILD, "pgo-gen")


NO_PROFILE = ("", "OFF", "GEN")  # values of PS2X_PGO that are not a profile


def follows_shipped_profile():
    """Without --opt a tree keeps its choice: one that is new or built with ThinLTO takes the profile of the source (a new one after an
    update); a quick build, a profile trained here and --no-profile stay."""
    pgo = tc.cached_value(tc.BUILD_DIR, "PS2X_PGO") or ""
    return (tc.cached_value(tc.BUILD_DIR, "PS2X_LTO") or "THIN").upper() == "THIN" and \
        (pgo == "" or os.path.basename(pgo).startswith("shipped-"))


def train(env, verbose, game="sa", gen=None, iso=None):
    """Instrumented build (build/pgo-gen), the training tour (tools/pgo_train.py), build/pgo/sa.profdata."""
    import recompile
    import tempfile
    defines = dict(recompile.cmake_game_defines(PGO_BUILD, game, gen) or {}, PS2X_LTO="OFF", PS2X_PGO="GEN")
    tc.configure(env, build_dir=PGO_BUILD, defines=defines)
    print("[build] building the instrumented game (build/pgo-gen)")
    if not tc.cmake_build(env, "ps2EntryRunner", "build_pgo_gen.log", verbose, build_dir=PGO_BUILD):
        sys.exit(1)
    raw = os.path.join(PGO_DIR, "sa.profraw")
    if os.path.isfile(raw):
        os.remove(raw)
    with tempfile.TemporaryDirectory(prefix="sa_pgo_data_") as data:  # never the player's own saves
        code = subprocess.call(tc.PY + [tool("pgo_train.py"), "--exe", tc.game_exe(PGO_BUILD), "--iso", tc.find_iso(iso or None),
                                "--data", data, "--out", raw])
    if code != 0 or not os.path.isfile(raw):
        tc.fail("the training run wrote no profile (build/pgo/sa.profraw)")
    subprocess.check_call([tc.llvm_profdata(env), "merge", "-o", PROFDATA, raw], env=env)
    os.remove(raw)
    print("[build] profile: " + tc.show(PROFDATA) + " (tools/pgo_profile.py --pack puts it into the source)")


def tool(name):
    return os.path.join(os.path.dirname(os.path.abspath(__file__)), name)


def iop_tests(env):
    """ps2xIOP on its own with PS2X_IOP_BUILD_TESTS=ON in build/iop_tests; runs the SPU2 and import checks."""
    out = os.path.join(tc.BUILD, "iop_tests")
    if not os.path.isfile(os.path.join(out, "build.ninja")) or tc.stale_tools(out) or \
            tc.drop_other_compiler(out, env) is not None:
        subprocess.check_call(tc.resolve(["cmake", "-S", os.path.join(tc.ROOT, "third_party", "PS2Recomp", "ps2xIOP"),
                                          "-B", out, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                                          "-DPS2X_IOP_BUILD_TESTS=ON", "-DPS2X_CPU=" + tc.check_cpu()] +
                                         tc.compiler_defines(env), env), env=env)
    for target in ("ps2_iop_spu2_tests", "ps2_iop_import_tests"):
        if not tc.cmake_build(env, target, "build_iop_tests.log", build_dir=out):
            return 1
        result = subprocess.call([tc.exe(os.path.join(out, target))])
        if result:
            return result
    return 0


if __name__ == "__main__":
    try:
        main()
    except SystemExit as stop:
        tc.remember_error(stop.code)  # for tools/setup_report.py
        raise
