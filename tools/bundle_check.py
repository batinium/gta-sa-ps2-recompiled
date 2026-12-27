#!/usr/bin/env python3
"""That a package made by tools/package_bundle.py sets itself up without the network, and that nothing else changed.

    python3 tools/bundle_check.py                          the rules, on made-up files (seconds)
    python3 tools/bundle_check.py --package FILE.zip        also this computer's package (macOS or Linux): unpacked into a scratch
                                                           folder, then its launcher, the shader compilers, FFmpeg and the recompiler
                                                           are built with every proxy closed, a git that fails and no CMake or
                                                           Ninja on PATH (minutes; needs no disc). --keep leaves the folder.
"""
import argparse
import contextlib
import hashlib
import io
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bundled  # noqa: E402
import deps  # noqa: E402
import package_bundle as pb  # noqa: E402
import toolchain as tc  # noqa: E402

failures = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures.append(what)


def quiet(fn, *args, **kw):
    with contextlib.redirect_stdout(io.StringIO()) as out:
        got = fn(*args, **kw)
    return got, out.getvalue()


def put_bytes(path, data):
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def windows_package(work):
    """The Windows package streams its originals, without changing the cached input."""
    os.makedirs(work)
    raw = os.path.join(work, "original.zip")
    put_bytes(raw, b"original archive")
    with open(bundled.LOCK, "rb") as f:
        lock = f.read()
    game = pb.games.Game(id="fixture", assets="Fixture", never=[], release_json=False,
                        packages={"bundle": {"windows": "Windows.zip"}})
    item = {"file": "original.zip", "url": "https://example.invalid/original.zip", "sha256": "0" * 64}
    with contextlib.ExitStack() as stack:
        for obj, attr, value in ((pb.games, "only_game", lambda *a: game),
                                 (pb, "lock_problems", lambda: []), (pb, "system_ids", lambda s: ["original"]),
                                 (pb.package_recomplauncher, "flat_tree", lambda *a: [("tools/bundled_lock.json", 0o644, lock)]),
                                 (pb.package_source, "version_of", lambda f: "1"), (pb, "python_files", lambda c: []),
                                 (bundled, "items", lambda: {"original": item}), (pb, "cached", lambda *a: raw)):
            stack.enter_context(mock.patch.object(obj, attr, value))
        path, _ = quiet(pb.package_for, "windows", "HEAD", work, work, game=game)
    with zipfile.ZipFile(path) as z:
        check(z.read("bundled/original.zip") == b"original archive" and pathlib.Path(raw).read_bytes() == b"original archive",
              "the Windows ZIP contains the original archive and leaves its cache intact")


def rules(work):
    """bundled.py with two libraries and a tool, its folders and the declared pins replaced."""
    os.makedirs(work)
    check(not pb.lock_problems(), "tools/bundled_lock.json has today's pins %s" % (pb.lock_problems() or ""))
    old = [("CMakeLists.txt", "-", b"old"), ("sub/run.sh", "x", b"#!/bin/sh\n"), ("link", "l", "sub/run.sh")]
    new = [("CMakeLists.txt", "-", b"new")]
    tool = [("bin/ninja", "x", b"#!/bin/sh\necho 1.13.2\n")]
    special = "http://127.0.0.1:9/ninja-test.zip"
    newer = os.path.join(work, "newer.tar.gz")
    with tarfile.open(newer, "w:gz") as t:  # as GitHub makes it: one folder around everything, with what the lock leaves out
        for name, data in (("B-2/CMakeLists.txt", b"new"), ("B-2/test/a.c", b"not wanted")):
            info = tarfile.TarInfo(name)
            info.size = len(data)
            t.addfile(info, io.BytesIO(data))
    lock = {"items": [
        {"id": "lib-a", "name": "A", "repo": "r", "tag": "1", "url": "http://127.0.0.1:9/a", "drop": None, "tree": pb.entries_hash(old)},
        {"id": "lib-b", "name": "B", "repo": "r", "tag": "1", "url": "http://127.0.0.1:9/b", "drop": "^test/", "tree": pb.entries_hash(old)},
        {"id": "ninja-test", "name": "Ninja", "url": special, "sha256": "0" * 64, "folder": "ninja-test", "drop": None, "tree": pb.entries_hash(tool)}]}
    pins = {"A": "1", "B": "1"}
    bundled.DIR, bundled.LOCK = os.path.join(work, "bundled"), os.path.join(work, "lock.json")
    libs, none, tree = os.path.join(work, "libs"), os.path.join(work, "deps"), os.path.join(work, "tree")
    deps.declared = lambda platform=None, vulkan=False: ([{"name": n, "repo": "r", "tag": t} for n, t in pins.items()], None)

    def save():
        put_bytes(bundled.LOCK, json.dumps(lock).encode())

    def defines():
        return quiet(bundled.library_defines, tree, libs, none)[0]

    def git(there):
        shutil.which = (lambda name, *a, **k: "/git" if name == "git" and there else None if name == "git" else which(name, *a, **k))

    which = shutil.which
    save()
    git(False)
    check(defines() == [] and bundled.tool_item(special) is None, "no bundled/: nothing is passed to CMake and the tools download as before")
    for name, entries in (("lib-a", old), ("lib-b", old), ("ninja-test", tool)):
        put_bytes(os.path.join(bundled.DIR, name + ".tar.xz"), pb.tar_xz(entries))
    put_bytes(os.path.join(bundled.DIR, "contents.json"), b"{}")
    got = defines()
    check(len(got) == 3 and got[-1].endswith("DISCONNECTED=ON"), "every library in bundled/: CMake is told to download nothing")
    folder = got[0].split("=", 1)[1]
    run = os.path.join(folder, "sub", "run.sh")
    check(os.access(run, os.X_OK) and os.path.realpath(os.path.join(folder, "link")) == os.path.realpath(run), "modes and links are kept")
    tc.TOOLS_DIR = os.path.join(work, "tools")
    tc.download_platform = lambda: "test"
    path, text = quiet(tc._download_tool, "Ninja", {"test": (special, "0" * 64, "ninja-test")}, lambda p: (1, 13), (1, 10), ["ninja"])
    check(os.path.isfile(path) and "bundled/ninja-test.tar.xz" in text, "a build tool is unpacked from bundled/, without a request")
    check(os.path.isfile(os.path.join(bundled.DIR, "ninja-test.tar.xz")), "... and stays there for the next build folder")

    # Windows tools and FFmpeg travel as their original, pinned ZIPs. Exercise the local path without Windows binaries.
    raw = io.BytesIO()
    with zipfile.ZipFile(raw, "w") as z:
        z.writestr("ninja" + (".exe" if tc.IS_WINDOWS else ""), b"fixture")
    data = raw.getvalue()
    sha = hashlib.sha256(data).hexdigest()
    name = "ninja-win.zip"
    local = os.path.join(bundled.DIR, name)
    put_bytes(local, data)
    lock["items"].append({"id": "ninja-windows", "file": name, "sha256": sha})
    save()
    download = tc._download_archive
    tc._download_archive = lambda *a: (_ for _ in ()).throw(AssertionError("unexpected network request"))
    try:
        path, _ = quiet(tc._download_tool, "Ninja", {"test": ("https://example.invalid/" + name, sha, "raw-ninja")},
                        lambda p: (1, 13), (1, 10), ["ninja"])
        check(os.path.isfile(path) and os.path.isfile(local), "a pinned original tool ZIP is unpacked and retained")
        check(bundled.file_item(name, "0" * 64) is None, "a stale tool pin is refused")
        put_bytes(local, data + b"corrupt")
        check(bundled.file_item(name, sha) is None, "a damaged original ZIP is refused")
        ff = {"file": name}
        put_bytes(local, data)
        lock["items"][-1]["id"] = "ffmpeg-windows"
        save()
        declared = deps.declared
        deps.declared = lambda *a, **kw: ([], ff)
        deps.HASHES[name] = sha
        try:
            defs = bundled.library_defines(None, libs, none)
            check("-DFFMPEG_PREBUILT_URL=" + local.replace(os.sep, "/") in defs,
                  "CMake receives the checked local FFmpeg ZIP")
        finally:
            deps.declared = declared
            del deps.HASHES[name]
    finally:
        tc._download_archive = download
        lock["items"].pop()
        save()

    put_bytes(os.path.join(tree, "CMakeCache.txt"), ("FETCHCONTENT_SOURCE_DIR_A:PATH=%s\nFETCHCONTENT_SOURCE_DIR_B:PATH=%s\n" % tuple(
        d.split("=", 1)[1] for d in got[:2])).encode())
    check(not bundled.outdated(tree, libs), "a tree set up from bundled/ is current")
    put_bytes(os.path.join(tree, "CMakeCache.txt"), ("FETCHCONTENT_SOURCE_DIR_A:PATH=%s\nFETCHCONTENT_FULLY_DISCONNECTED:BOOL=ON\n" % got[0].split("=", 1)[1]).encode())
    check(bundled.outdated(tree, libs), "an update that needs one more library than the package had: the tree is set up again, or CMake may not fetch it")
    put_bytes(os.path.join(tree, "CMakeCache.txt"), ("FETCHCONTENT_SOURCE_DIR_A:PATH=%s\nFETCHCONTENT_SOURCE_DIR_B:PATH=%s\n" % tuple(
        d.split("=", 1)[1] for d in got[:2])).encode())
    pins["B"], lock["items"][1]["tag"], lock["items"][1]["tree"] = "2", "2", pb.entries_hash(new)
    save()
    check(bundled.outdated(tree, libs), "an update with a newer library: the tree is set up again")
    got, text = quiet(bundled.library_defines, tree, libs, none)
    check("not the pinned" in text and "-DFETCHCONTENT_SOURCE_DIR_B=" in got and got[-1].endswith("=OFF"),
          "the old copy is refused, and without a connection CMake may fetch the new one")
    lock["items"][1]["url"] = "file://" + newer
    save()
    got = defines()
    check(got[-1].endswith("=ON") and open(os.path.join(got[1].split("=", 1)[1], "CMakeLists.txt")).read() == "new",
          "without git the project's own archive serves, checked against the lock")
    put_bytes(os.path.join(bundled.DIR, "lib-a.tar.xz"), pb.tar_xz(old)[:80])
    shutil.rmtree(libs)
    got, text = quiet(bundled.library_defines, os.path.join(work, "no-tree"), libs, none)
    check("lib-a not used" in text and got[-1].endswith("=OFF"), "a damaged archive is not used")
    for evil in ("../out", "/out", "a/../../out"):
        item = {"id": "evil", "tree": ""}
        raw = io.BytesIO()
        with tarfile.open(fileobj=raw, mode="w") as t:
            t.addfile(tarfile.TarInfo(evil))
        ok, _ = quiet(bundled.unpack_checked, item, os.path.join(work, "evil"), lambda: tarfile.open(fileobj=io.BytesIO(raw.getvalue())))
        check(not ok and not os.path.exists(os.path.join(work, "out")), "a path that leaves the folder is refused: " + evil)
    git(True)
    half = os.path.join(work, "half")  # with git, a tree CMake cloned into itself: a download that was cut off, then a whole one
    put_bytes(os.path.join(half, "_deps", "b-src", "CMakeLists.txt"), b"half")
    check(any(d.startswith("-DFETCHCONTENT_SOURCE_DIR_B=" + libs) for d in quiet(bundled.library_defines, half, libs, none)[0]), "half a clone does not keep the checked copy out")
    put_bytes(os.path.join(half, "_deps", "b-subbuild", "b-populate-prefix", "src", "b-populate-stamp", "b-populate-gitclone-lastrun.txt"), b"")
    check(not any("_B=" in d for d in quiet(bundled.library_defines, half, libs, none)[0]), "a finished clone stays: another path would build everything again")
    shutil.rmtree(bundled.DIR)
    shutil.rmtree(libs, ignore_errors=True)
    check(defines() == [], "bundled/ deleted by hand: as if it never was")
    git(False)
    shutil.rmtree(tree)
    check(any(d.startswith("-DFETCHCONTENT_SOURCE_DIR_B=" + libs) for d in defines()), "a clone on a computer without git: the project's archive, no bundled/ needed")
    refilled = os.path.join(work, "refilled")  # an old Windows bundle's deps/, stale after an update, on a computer without git
    got = None
    try:
        quiet(deps.fetch_library, {"name": "B", "repo": "r", "tag": "2"}, refilled)
        got = open(os.path.join(refilled, "CMakeLists.txt")).read()
    except (Exception, SystemExit) as e:
        got = repr(e)
    check(got == "new", "deps.py fetch without git: the project's archive, checked against the lock (%s)" % got)
    shutil.which = which


# the tree a setup makes first (tools only), then the one after the disc was read; an empty file stands for the recompiled code, so that
# the runtime's libraries and FFmpeg are set up
BUILD = """
import os, sys
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import toolchain as tc
env = tc.build_env()
tc.configure(env)
for target in ("ps2_recomp", "ps2_analyzer"):
    if not tc.cmake_build(env, target, "check_%s.log" % target):
        sys.exit(1)
ee = os.path.join(os.environ["SA_HOME"], "stand-in", "ee")
os.makedirs(ee, exist_ok=True)
open(os.path.join(ee, "register_functions.cpp"), "w").close()
tc.configure(env, force=True, defines={"SA_GENERATED_DIR": ee})
if tc.IS_MACOS and not tc.cmake_build(env, "ffmpeg_external", "check_ffmpeg.log"):
    sys.exit(1)
"""


def build_package(path, work):
    source, home, stubs = (os.path.join(work, d) for d in ("source", "home", "stubs"))
    with zipfile.ZipFile(path) as z:
        for i in z.infolist():
            out = z.extract(i, source)
            os.chmod(out, (i.external_attr >> 16) & 0o777 or 0o644)
    calls = os.path.join(work, "git-calls.txt")
    for name, text in (("git", '#!/bin/sh\necho "$@" >> "%s"\nexit 1\n' % calls), ("curl", "#!/bin/sh\nexit 1\n")):
        put_bytes(os.path.join(stubs, name), text.encode())
        os.chmod(os.path.join(stubs, name), 0o755)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("SA_", "PS2X_"))}  # CMAKE_BUILD_PARALLEL_LEVEL limits the jobs
    closed = "http://127.0.0.1:9"
    env.update({k: closed for k in ("http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "all_proxy")})
    env.update(PATH=os.pathsep.join([stubs, "/usr/bin", "/bin", "/usr/sbin", "/sbin"]), SA_HOME=home, SA_NO_SLOT="1", SA_CCACHE="0", no_proxy="", NO_PROXY="")
    # a computer without CMake and Ninja: a cmake or ninja outside the package and its home is not found. Done in shutil.which, which
    # every copy of toolchain.py asks (a game with a toolchain.py of its own loads the shared one once more: tools/games.py load_toolchain).
    # The package's game builds with its own toolchain.py (tools/games/<game>.json "tools"), as its scripts do.
    hide = "import sys, os, shutil; sys.argv = sys.argv[1:]; sys.path.insert(0, 'tools'); import games; own = games.only_game().get('tools'); " \
           "sys.path.insert(0, own) if own and os.path.isfile(os.path.join(own, 'toolchain.py')) else None; " \
           "mine = (os.path.realpath(os.getcwd()), os.path.realpath(os.environ['SA_HOME'])); real = shutil.which; " \
           "shutil.which = lambda cmd, mode=os.F_OK | os.X_OK, path=None: (lambda p: None if p and os.path.basename(p).split('.')[0] in " \
           "('cmake', 'ninja') and not os.path.realpath(p).startswith(mine) else p)(real(cmd, mode, path)); " \
           "import toolchain as tc; "

    def run(name, code, *args):
        r = subprocess.run([sys.executable, "-I", "-X", "utf8", "-c", hide + code, "x"] + list(args), cwd=source, env=env, capture_output=True, text=True)
        text = r.stdout + r.stderr
        put_bytes(os.path.join(work, name + ".log"), text.encode())
        check(r.returncode == 0, "%s%s" % (name, "" if r.returncode == 0 else ":\n" + text[-3000:]))
        return text

    # in this process, where the hiding holds: build.py --launcher starts another game's launcher_command as a child
    text = run("launcher", "import runpy; sys.argv = games.only_game().get('launcher_command') or ['tools/build.py', '--launcher']; "
                           "runpy.run_path(sys.argv[0], run_name='__main__')")
    check("bundled/cmake" in text and "bundled/ninja" in text, "CMake and Ninja came from bundled/")
    text += run("recompiler", "exec(os.environ['CODE'])") if env.update(CODE=BUILD) is None else ""
    check("downloading" not in text.lower(), "nothing said it downloads")
    asked = open(calls).read() if os.path.isfile(calls) else ""
    check("clone" not in asked and "fetch" not in asked, "git was not asked for anything from the network (%s)" % (asked.split("\n")[0] or "never called"))
    fetched = [d for root, dirs, _ in os.walk(home) for d in dirs if d.endswith("-src") and os.path.basename(root) == "_deps"]
    check(not fetched, "CMake downloaded no library %s" % (fetched or ""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--package", metavar="FILE")
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--work", help="the scratch folder to make (default: the system's temp)")
    a = ap.parse_args()
    work = a.work or tempfile.mkdtemp(prefix="sa_bundle_")
    os.makedirs(work, exist_ok=True)
    try:
        if a.package:
            build_package(os.path.abspath(a.package), os.path.join(work, "p"))
        windows_package(os.path.join(work, "windows"))
        rules(os.path.join(work, "rules"))
    finally:
        if not a.keep:
            shutil.rmtree(work, ignore_errors=True)
    print("bundle_check: " + ("%d FAILED" % len(failures) if failures else "ok"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
