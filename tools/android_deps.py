#!/usr/bin/env python3
"""The Android build's source dependencies, fetched at their pinned commits (tools/android_pins.py) and verified.

    python3 tools/android_deps.py fetch [DIR]     SDL, FreeType, imgui, zlib, sse2neon, libadrenotools and the Gradle
                                                  distribution into DIR (default: the data folder's android/deps)
    python3 tools/android_deps.py check [DIR]     is DIR complete and at the pins? (exit 0 / 1; --json: a list)

Where a build looks for a dependency, first match wins:
    1. SA_DEPS_DIR/android/        a prefetched folder (`tools/deps.py fetch DIR --platform android`): offline builds
    2. <android>/deps/             what an earlier online build fetched
    3. the network                 refused with SA_OFFLINE=1 (or `--offline`): the error names the command that fixes it

A fetched tree has no .git; a `.sa-commit` file in it records the commit it was verified at. A folder whose commit is
not the pinned one is never used.
"""
import json
import os
import shutil
import stat
import subprocess
import sys
import urllib.request
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_pins as pins  # noqa: E402
import sa_paths  # noqa: E402
import filehash  # noqa: E402

OUT = sa_paths.PATHS["android"]
MARK = ".sa-commit"


class DepError(Exception):
    pass


def offline():
    return os.environ.get("SA_OFFLINE") == "1"


def deps_dirs():
    """Folders searched for a dependency, best first."""
    dirs = []
    if os.environ.get("SA_DEPS_DIR"):
        dirs.append(os.path.join(os.path.abspath(os.environ["SA_DEPS_DIR"]), "android"))
        dirs.append(os.path.abspath(os.environ["SA_DEPS_DIR"]))
    dirs.append(os.path.join(OUT, "deps"))
    return dirs


def folder_name(name, commit):
    return "%s-%s" % (name, commit[:12])


_rmtree = sa_paths.rmtree_readonly  # also removes git's read-only pack files


def _git(args, cwd=None):
    r = subprocess.run(["git"] + args, cwd=cwd, capture_output=True, text=True)
    if r.returncode != 0:
        raise DepError("git %s failed: %s" % (" ".join(args[:2]), (r.stderr or r.stdout).strip().splitlines()[-1:] or "?"))
    return r.stdout.strip()


def commit_of(path):
    """The commit a fetched tree was verified at ('' when unknown)."""
    try:
        with open(os.path.join(path, MARK), encoding="utf-8") as f:
            return f.read().strip()
    except OSError:
        return ""


def adopt_by_hand(name, repo_name, commit, d):
    """[sa] OFFLINE: a GitHub zip of exactly `commit`, unzipped by hand into d (docs/OFFLINE_SETUP.md), is a folder named
    <repo>-<full commit>. The commit in its name is the pin: it is renamed to <name>-<commit12> and marked, like a fetch. Returns
    the new path, or None. GitHub's zips leave submodules empty: libadrenotools is checked for its linkernsbypass file."""
    src = os.path.join(d, "%s-%s" % (repo_name, commit))
    if not os.path.isdir(src):
        return None
    if name == "libadrenotools" and not os.path.isfile(os.path.join(src, "lib", "linkernsbypass", "CMakeLists.txt")):
        return None  # the submodule's files are missing: not usable (the build goes on without libadrenotools)
    dest = os.path.join(d, folder_name(name, commit))
    if os.path.isdir(dest):
        return None
    try:
        os.replace(src, dest)
        with open(os.path.join(dest, MARK), "w", encoding="utf-8") as f:
            f.write(commit + "\n")
    except OSError:
        return None
    print("[android] %s: used the folder unzipped by hand (commit %s)" % (name, commit[:12]), flush=True)
    return dest


def find(name, commit):
    repo_name = pins.SOURCES[name][0] if name in pins.SOURCES else pins.ADRENOTOOLS[0]
    repo_name = repo_name.rsplit("/", 1)[1][:-4]
    for d in deps_dirs():
        p = os.path.join(d, folder_name(name, commit))
        if os.path.isdir(p) and commit_of(p) == commit:
            return p
        adopted = adopt_by_hand(name, repo_name, commit, d) if os.path.isdir(d) else None
        if adopted:
            return adopted
    return None


def fetch_commit(name, url, commit, dest_root, submodule=None):
    """A shallow tree of `url` at exactly `commit` in dest_root/<name>-<commit12>, without .git; returns its path.
    `submodule`: (path, commit) initialised and verified too."""
    if offline():
        raise DepError("%s %s is not in a prefetched folder and SA_OFFLINE=1: run `python3 tools/deps.py fetch DIR "
                       "--platform android` online, then set SA_DEPS_DIR=DIR" % (name, commit[:12]))
    dest = os.path.join(dest_root, folder_name(name, commit))
    work = dest + ".part"
    if os.path.isdir(work):
        _rmtree(work)
    os.makedirs(work)
    print("[android] fetching %s at %s" % (name, commit[:12]), flush=True)
    _git(["init", "--quiet"], work)
    _git(["remote", "add", "origin", url], work)
    try:
        _git(["fetch", "--quiet", "--depth", "1", "origin", commit], work)  # GitHub / GitLab serve a commit by id
    except DepError as e:
        _rmtree(work)
        raise DepError("could not fetch %s (%s): check the network connection, or use a prefetched folder "
                       "(tools/deps.py fetch --platform android)" % (name, e))
    _git(["-c", "advice.detachedHead=false", "checkout", "--quiet", "FETCH_HEAD"], work)
    if _git(["rev-parse", "HEAD"], work) != commit:
        _rmtree(work)
        raise DepError("%s: the server returned another commit than the pinned %s" % (name, commit))
    if submodule:
        sub_path, sub_commit = submodule
        _git(["submodule", "update", "--init", "--quiet", sub_path], work)
        if _git(["rev-parse", "HEAD"], os.path.join(work, sub_path)) != sub_commit:
            _git(["fetch", "--quiet", "origin", sub_commit], os.path.join(work, sub_path))
            _git(["checkout", "--quiet", sub_commit], os.path.join(work, sub_path))
        _rmtree(os.path.join(work, sub_path, ".git")) if os.path.isdir(os.path.join(work, sub_path, ".git")) else None
        if os.path.isfile(os.path.join(work, sub_path, ".git")):
            os.remove(os.path.join(work, sub_path, ".git"))
    _rmtree(os.path.join(work, ".git"))
    with open(os.path.join(work, MARK), "w", encoding="utf-8") as f:
        f.write(commit + "\n")
    if os.path.isdir(dest):
        _rmtree(dest)
    os.replace(work, dest)
    return dest


def source(name):
    """The path of dependency `name` (SDL, freetype, imgui, zlib, sse2neon) at its pin: found, or fetched into deps/."""
    _, _, commit = pins.SOURCES[name]
    url = pins.SOURCES[name][0]
    return find(name, commit) or fetch_commit(name, url, commit, os.path.join(OUT, "deps"))


def adrenotools():
    url, _, commit = pins.ADRENOTOOLS
    sub = os.path.join("lib", "linkernsbypass")
    found = find("libadrenotools", commit)
    if found and os.path.isfile(os.path.join(found, sub, "CMakeLists.txt")):
        return found
    return fetch_commit("libadrenotools", url, commit, os.path.join(OUT, "deps"), (sub, pins.LINKERNSBYPASS_COMMIT))


sha256_of = filehash.file_hash  # hex SHA-256 of a file (tools/filehash.py)


def gradle_zip(dest_root=None, fetch=True):
    """The Gradle distribution (SHA-256 checked): a prefetched copy, or downloaded into dest_root (default deps/)."""
    name = "gradle-%s-bin.zip" % pins.GRADLE_VERSION
    for d in deps_dirs():
        p = os.path.join(d, name)
        if os.path.isfile(p) and sha256_of(p) == pins.GRADLE_SHA256:
            return p
    if not fetch:
        return None
    if offline():
        raise DepError("%s is not in a prefetched folder and SA_OFFLINE=1: tools/deps.py fetch DIR --platform android" % name)
    dest = os.path.join(dest_root or os.path.join(OUT, "deps"), name)
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    print("[android] downloading %s" % name, flush=True)
    try:
        with urllib.request.urlopen(pins.GRADLE_URL, timeout=120) as r, open(dest + ".part", "wb") as f:
            shutil.copyfileobj(r, f, 1 << 20)
    except OSError as e:
        raise DepError("could not download Gradle (%s): check the network connection" % e)
    if sha256_of(dest + ".part") != pins.GRADLE_SHA256:
        os.remove(dest + ".part")
        raise DepError("the downloaded Gradle does not match its pinned SHA-256: not used")
    os.replace(dest + ".part", dest)
    return dest


def gradle_home_dist():
    """bin/gradle of the Gradle distribution unpacked from a prefetched zip (used instead of the wrapper offline), or None."""
    z = gradle_zip(fetch=False)
    if not z:
        return None
    target = os.path.join(OUT, "deps", "gradle-%s" % pins.GRADLE_VERSION)
    exe = os.path.join(target, "bin", "gradle.bat" if os.name == "nt" else "gradle")
    if not os.path.isfile(exe):
        tmp = target + ".part"
        shutil.rmtree(tmp, ignore_errors=True)
        with zipfile.ZipFile(z) as zf:
            zf.extractall(tmp)
            for info in zf.infolist():
                mode = info.external_attr >> 16
                if mode and os.name != "nt":
                    os.chmod(os.path.join(tmp, info.filename), mode)
        shutil.rmtree(target, ignore_errors=True)
        os.replace(os.path.join(tmp, "gradle-%s" % pins.GRADLE_VERSION), target)
        shutil.rmtree(tmp, ignore_errors=True)
    return exe


def all_items():
    return [(n, u, c) for n, (u, _, c) in pins.SOURCES.items()] + [("libadrenotools", pins.ADRENOTOOLS[0], pins.ADRENOTOOLS[2])]


def fetch_all(dest):
    """Everything into dest (the layout deps_dirs() reads). Skips what is already there at the pin."""
    os.makedirs(dest, exist_ok=True)
    items = all_items()
    for i, (name, url, commit) in enumerate(items):
        if os.environ.get("SA_PROGRESS") == "json":
            print("@sa " + json.dumps({"stage": "dep_" + name, "title": "Fetching " + name, "progress": i,
                                       "total": len(items) + 1}), flush=True)
        print("[deps] %s %s" % (name, commit[:12]), flush=True)
        if os.path.isdir(os.path.join(dest, folder_name(name, commit))) and \
                commit_of(os.path.join(dest, folder_name(name, commit))) == commit:
            continue
        if name == "libadrenotools":
            fetch_commit(name, url, commit, dest, (os.path.join("lib", "linkernsbypass"), pins.LINKERNSBYPASS_COMMIT))
        else:
            fetch_commit(name, url, commit, dest)
    gradle_zip(dest)
    with open(os.path.join(dest, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump({"platform": "android", "pins": pins.as_json()}, f, indent=1)


def problems(dest):
    """[what is missing or at another pin] in dest."""
    out = []
    for name, _, commit in all_items():
        p = os.path.join(dest, folder_name(name, commit))
        if not (os.path.isdir(p) and commit_of(p) == commit):
            out.append("%s at %s is missing" % (name, commit[:12]))
    z = os.path.join(dest, "gradle-%s-bin.zip" % pins.GRADLE_VERSION)
    if not (os.path.isfile(z) and sha256_of(z) == pins.GRADLE_SHA256):
        out.append("gradle-%s-bin.zip is missing or does not match its SHA-256" % pins.GRADLE_VERSION)
    return out


def main():
    a = sys.argv[1:]
    cmd = a[0] if a else "check"
    rest = [x for x in a[1:] if not x.startswith("--")]
    dest = os.path.abspath(rest[0]) if rest else os.path.join(OUT, "deps")
    try:
        if cmd == "fetch":
            fetch_all(dest)
            print("[deps] Android dependencies in " + dest)
        elif cmd == "check":
            p = problems(dest)
            if "--json" in a:
                print(json.dumps({"dir": dest, "complete": not p, "problems": p}))
            else:
                print("\n".join(p) or "complete: " + dest)
            return 1 if p else 0
        else:
            print(__doc__)
            return 2
    except DepError as e:
        print("android_deps.py: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
