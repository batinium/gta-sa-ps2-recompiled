#!/usr/bin/env python3
"""Was this binary built from this tree? The one answer every live tool and tools/release_check.py share.

    python3 tools/freshness.py game [EXE] [--strict]         the game (build/build_info.json: inputs_hash, commit)
    python3 tools/freshness.py bully [EXE] [--strict]        Bully (build/bully/bully_info.json, written by games/bully/tools/build.py)
    python3 tools/freshness.py launcher [PATH] [--strict]    the launcher (build/launcher/launcher_info.json, written by tools/build.py --launcher)
    python3 tools/freshness.py apk PATH [--strict]           the Android app (PATH.build_info.json, written by tools/android.py build / apk)

A binary is CURRENT when the hash of what it is built from equals the tree's today (a commit that only changed docs does not
make it stale: both commits are printed), STALE when it differs, UNKNOWN when it carries no stamp (built before stamps existed).
A live check that runs a stale binary prints ONE loud line (guard()); with strict it stops with exit 1. UNKNOWN stops only in
strict. The environment variable SA_FRESH_STRICT=1 makes every tool strict (tools/release_check.py sets it for the checks it
starts). Exit 0 current, 1 stale / unknown (with --strict, or always for this command line tool), 2 usage.
"""
import hashlib
import json
import os
import re
import subprocess
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
HERE = TOOLS
sys.path.insert(0, TOOLS)

_SKIP_EXT = (".md", ".pyc", ".orig", ".rej")

# what the launcher is built from (launcher/ is its own CMake project; it includes the header-only src/util)
LAUNCHER_INPUTS = ["launcher", "src/util", "VERSION"]
# what the Android app is built from: the game's own inputs plus the app's
# what Bully is built from (games/bully/tools/build.py writes build/bully/bully_info.json): the shared source and Bully's own folder, without
# its Python, its texts and what is the launcher's (changing hidden_run.py or the launcher does not make the game out of date)
BULLY_INPUTS = ["CMakeLists.txt", "src", "games/bully", "third_party"]
BULLY_SKIP_EXT = _SKIP_EXT + (".py",)
BULLY_SKIP = tuple("games/bully/" + n for n in ("launcher", "docs/", "res/", "tests/", "tools/", "."))
# what a GTA Stories game is built from (games/stories/tools/build.py writes the hash into build_info.json): not its docs, tests, tools
# or launcher part, so a changed note does not ask the player to build again
STORIES_INPUTS = ["CMakeLists.txt", "src", "third_party"] + ["games/stories/" + n for n in (
    "VERSION", "game.cmake", "main.cpp", "common", "host", "lcs", "res", "src", "vcs")]
STORIES_SKIP_EXT = _SKIP_EXT + (".py",)
APK_INPUTS = ["CMakeLists.txt", "VERSION", "src", "game", "third_party", "android", "launcher", "tools/android.py", "tools/android_icon.py", "examples/mods/multiplayer-race", "modes"]
# another game's app is built from its own folder besides the shared source
APK_SHARED = ["CMakeLists.txt", "src", "launcher", "third_party", "android", "tools/android.py", "tools/android_icon.py"]


def launcher_inputs(game, root=ROOT):
    """Launcher sources, CMake's shared sources, and their local C/C++ includes."""
    if not isinstance(game, str):
        return []
    own = {"sa": [], "bully": ["games/bully/launcher.h", "games/bully/launcher"],
           "stories": ["games/stories/launcher"]}.get(game)
    if own is None:
        return []
    paths = set(LAUNCHER_INPUTS + own)
    cmake = os.path.join(root, "launcher", "CMakeLists.txt")
    try:
        with open(cmake, encoding="utf-8") as f:
            project = f.read()
    except OSError:  # small source trees used by the headless tests
        project = ""
    paths.update(re.findall(r'[$][{]SA_ROOT[}]/(src/[^"\s)]+)', project))
    paths.update(("src/platform/CMakeLists.txt", "third_party/rcheevos/CMakeLists.txt",
                  "third_party/libchdr/CMakeLists.txt"))
    # Includes may name a header relative to the source, the project's include roots,
    # or the repository. Restrict traversal to shared code and this game's adapter.
    allowed = ("src/", "launcher/", "third_party/") + ((f"games/{game}/",) if game != "sa" else ())
    sources = (".h", ".hpp", ".hh", ".hxx", ".cpp", ".cc", ".c", ".mm", ".inc", ".inl", ".def")
    pending = [p for p in files_of(root, list(paths)) if p.endswith(sources)]
    visited = set()
    while pending:
        rel = pending.pop()
        if rel in visited:
            continue
        visited.add(rel)
        try:
            with open(os.path.join(root, rel), encoding="utf-8", errors="replace") as f:
                text = f.read()
        except OSError:
            continue
        for inc in re.findall(r'^\s*#\s*include\s*[<"]([^>"\n]+)[>"]', text, re.MULTILINE):
            for base in (os.path.dirname(rel), "src", "launcher", ""):
                candidate = os.path.normpath(os.path.join(base, inc)).replace(os.sep, "/")
                if not candidate.startswith(allowed) or not candidate.endswith(sources):
                    continue
                if os.path.isfile(os.path.join(root, candidate)):
                    paths.add(candidate)
                    pending.append(candidate)
                    break
    return sorted(paths)


def launcher_game_hash(game, root=ROOT):
    """Hash the selected adapter and shared inputs used by the launcher."""
    inputs = launcher_inputs(game, root)
    return tree_hash(root, inputs) if inputs else ""


def launcher_stamp_extra(game, root=ROOT):
    """Identify the game adapter as well as the shared launcher inputs in a build stamp."""
    return {"game": game, "launcher_game_hash": launcher_game_hash(game, root)}


def apk_inputs(game):
    """What the Android app of `game` (tools/games/<game>.json) is built from."""
    descriptor = "tools/games/%s.json" % game["id"]
    if game["tools"] == "tools":
        return APK_INPUTS + [descriptor]
    return APK_SHARED + [descriptor, os.path.dirname(game["tools"])]


# Gradle and the Android plugin write these machine-local files into the source tree.
APK_SKIP = ("android/.gradle/", "android/build/", "android/app/build/", "android/app/.cxx/", "android/local.properties")


def apk_hash(root, game=None):
    """Hash app inputs, excluding only the Android build's local caches and settings."""
    if game is None:  # stamps without a game ID were written for San Andreas
        import games
        game = games.load("sa", root=root)
    return tree_hash(root, apk_inputs(game), skip=APK_SKIP)


_SKIP_NAMES = {"__pycache__", ".git", ".DS_Store"}


def files_of(root, paths, skip_ext=_SKIP_EXT, skip=()):
    """The files below `paths`, relative and sorted, without those ending with `skip_ext` or starting with one of `skip`."""
    out = []
    for rel in paths:
        path = os.path.join(root, rel)
        if os.path.isfile(path):
            out.append(rel)
            continue
        for d, dirs, names in os.walk(path):
            dirs[:] = sorted(x for x in dirs if x not in _SKIP_NAMES)
            drel = os.path.relpath(d, root).replace(os.sep, "/")
            out += [drel + "/" + n for n in names if n not in _SKIP_NAMES and not n.lower().endswith(skip_ext)]
    return sorted(rel for rel in out if not rel.startswith(tuple(skip)))


def tree_hash(root, paths, skip_ext=_SKIP_EXT, skip=()):
    """sha256 over the sorted relative paths and the contents (line endings normalised) of the files below `paths`."""
    h = hashlib.sha256()
    for rel in files_of(root, paths, skip_ext, skip):
        try:
            with open(os.path.join(root, rel), "rb") as f:
                data = f.read().replace(b"\r\n", b"\n")
        except OSError:
            continue
        h.update(rel.encode() + b"\0" + data + b"\0")
    return h.hexdigest()


def bully_hash(root=None):
    return tree_hash(root or ROOT, BULLY_INPUTS, BULLY_SKIP_EXT, BULLY_SKIP)


def head_commit(root=None):
    try:
        r = subprocess.run(["git", "-C", root or ROOT, "rev-parse", "HEAD"], capture_output=True, text=True)
    except OSError:  # no git: the Windows download needs none
        return ""
    return r.stdout.strip() if r.returncode == 0 else ""


def record_stamp(path, kind, root=None, paths=None, extra=None, inputs_hash=None):
    """The build's own record, next to the binary: what it was made from."""
    root = root or ROOT
    info = {"kind": kind, "commit": head_commit(root), "inputs_hash": inputs_hash or tree_hash(root, paths or []), "time": int(time.time())}
    try:
        with open(os.path.join(root, "VERSION"), encoding="utf-8") as f:
            info["version"] = f.read().strip()
    except OSError:
        pass
    info.update(extra or {})
    with open(path, "w", encoding="utf-8") as f:
        json.dump(info, f, indent=1)
    return info


def stamp_verdict(info, now_hash, tree_commit, what="binary", hash_key="inputs_hash"):
    """-> {"status": current|stale|unknown, "detail": str, "built_commit", "tree_commit"} from a stamp (None = no stamp)."""
    if not info or not info.get(hash_key):
        return {"status": "unknown", "detail": "the %s carries no stamp (built before stamps existed): build it again" % what,
                "built_commit": (info or {}).get("commit", ""), "tree_commit": tree_commit}
    built = info.get("commit", "")
    if info[hash_key] != now_hash:
        return {"status": "stale", "detail": "the %s was built from %s, not from this tree (HEAD %s, inputs differ): build it again"
                % (what, built[:10] or "?", tree_commit[:10] or "?"), "built_commit": built, "tree_commit": tree_commit}
    note = "" if built == tree_commit else " (built at %s, HEAD %s: the inputs are the same)" % (built[:10] or "?", tree_commit[:10] or "?")
    return {"status": "current", "detail": "the %s is built from this tree%s" % (what, note), "built_commit": built, "tree_commit": tree_commit}


def stamp_of(path):
    if not os.path.isfile(path):
        return None
    with open(path, encoding="utf-8") as f:
        text = f.read()
    try:
        return json.loads(text)
    except ValueError:
        return None


def game_info_path(exe=None, root=None):
    try:
        import toolchain as tc
        exe = exe or tc.SA_EXE
        base = tc.BUILD
    except Exception:
        base = os.path.join(root or ROOT, "build")
        exe = exe or os.path.join(base, "sa")
    if os.path.abspath(exe).startswith(os.path.abspath(base) + os.sep):
        return os.path.join(base, "build_info.json")
    return os.path.join(os.path.dirname(os.path.abspath(exe)), "build_info.json")


def check(kind, path=None, root=None, info_path=None):
    """The state of one binary: kind game | bully | launcher | apk. A missing binary is state "missing"."""
    root = root or ROOT
    commit = head_commit(root)
    hash_key = "inputs_hash"
    if kind == "game":
        import toolchain as tc
        exe = path or (tc.SA_EXE if root == ROOT else os.path.join(root, "build", "sa"))
        tree = tc.game_inputs_hash(root, cache=(root == ROOT))
        ip = info_path or game_info_path(exe, root)
        what = "game " + os.path.basename(exe)
    elif kind == "bully":
        exe = path or os.path.join(root, "build", "bully", "bully.exe" if os.name == "nt" else "bully")
        ip = info_path or os.path.join(os.path.dirname(os.path.abspath(exe)), "bully_info.json")
        tree, what = bully_hash(root), "game " + os.path.basename(exe)
    elif kind == "launcher":
        exe = path or launcher_in_root(root)
        ip = info_path or launcher_info_path(exe, root)
        info = stamp_of(ip)
        if isinstance(info, dict) and "game" in info:
            tree, hash_key = launcher_game_hash(info["game"], root), "launcher_game_hash"
        else:  # older stamps identify only the shared launcher
            tree = tree_hash(root, LAUNCHER_INPUTS)
        what = "launcher"
    elif kind == "apk":
        exe = path
        ip = info_path or (exe + ".build_info.json")
        what = "APK"
        info = stamp_of(ip)
        if info is not None and not isinstance(info, dict):
            return {"status": "unknown", "detail": "the APK stamp is invalid", "built_commit": "", "tree_commit": commit, "path": exe}
        if info is not None and "game" in info:
            import games
            try:
                if not isinstance(info["game"], str) or not info["game"]:
                    raise ValueError("invalid game id")
                game = games.load(info["game"], root=root)
                if game["id"] != info["game"]:
                    raise ValueError("invalid game descriptor")
                tree = apk_hash(root, game)
            except (SystemExit, OSError, ValueError, KeyError, TypeError):
                return {"status": "unknown", "detail": "the APK stamp names an unknown or invalid game",
                        "built_commit": info.get("commit", ""), "tree_commit": commit, "path": exe}
        else:
            # Older stamps predate game IDs and were written for San Andreas.
            try:
                tree = apk_hash(root)
            except (SystemExit, OSError, ValueError, KeyError, TypeError):
                return {"status": "unknown", "detail": "the legacy APK stamp needs the San Andreas descriptor",
                        "built_commit": (info or {}).get("commit", ""), "tree_commit": commit, "path": exe}
    else:
        raise ValueError(kind)
    if not exe or not os.path.exists(exe):
        return {"status": "missing", "detail": "no %s at %s" % (what, exe), "built_commit": "", "tree_commit": commit, "path": exe}
    r = stamp_verdict(stamp_of(ip), tree, commit, what, hash_key)
    r["path"] = exe
    return r


def launcher_info_path(exe, root=None):
    """launcher_info.json next to the launcher when there is one, else in the build's launcher folder (the app itself sits in
    the repository root, where a stray file would make the tree dirty)."""
    resources = os.path.join(os.path.abspath(exe), "Contents", "Resources", "launcher_info.json")
    if os.path.isfile(resources):
        return resources
    near = os.path.join(os.path.dirname(os.path.abspath(exe)), "launcher_info.json")
    if os.path.isfile(near):
        return near
    try:
        import toolchain as tc
        base = tc.BUILD
    except Exception:
        base = os.path.join(root or ROOT, "build")
    return os.path.join(base, "launcher", "launcher_info.json")


def launcher_in_root(root=None):
    root = root or ROOT
    for n in ("GTASALauncher.app", "GTASALauncher", "GTASALauncher.exe"):
        if os.path.exists(os.path.join(root, n)):
            return os.path.join(root, n)
    return os.path.join(root, "GTASALauncher")


def strict_default():
    return os.environ.get("SA_FRESH_STRICT", "") not in ("", "0")


def guard(kind, path=None, strict=None, root=None, out=print, info_path=None):
    """What the live tools call before they start a binary. Prints one loud line when it is stale; exits 1 when `strict`
    (default: SA_FRESH_STRICT) and it is stale / unstamped / missing. -> the state."""
    strict = strict_default() if strict is None else strict
    try:
        r = check(kind, path, root, info_path)
    except Exception as e:  # a tree without the build tools: say so, do not guess
        r = {"status": "unknown", "detail": "freshness not checked (%s)" % e}
    bad = r["status"] in ("stale", "unknown", "missing")
    if r["status"] == "stale" or (strict and bad):
        out("*** %s BINARY: %s%s ***" % ("STALE" if r["status"] == "stale" else r["status"].upper(), r["detail"],
                                         "; refusing (strict)" if strict else "; this run proves nothing about the tree"))
    if strict and bad:
        sys.exit(1)
    return r


def main(argv=None):
    a = list(sys.argv[1:] if argv is None else argv)
    strict = "--strict" in a
    a = [x for x in a if x != "--strict"]
    if not a or a[0] not in ("game", "bully", "launcher", "apk") or (a[0] == "apk" and len(a) < 2):
        print(__doc__)
        return 2
    r = check(a[0], a[1] if len(a) > 1 else None)
    print("%s: %s" % (r["status"], r["detail"]))
    return 0 if r["status"] == "current" else 1


if __name__ == "__main__":
    sys.exit(main())
