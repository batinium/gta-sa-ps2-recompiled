#!/usr/bin/env python3
"""Downloads the compiler and Python for the phone build's tests: official Termux packages for aarch64 from
packages-cf.termux.dev, each checked against the SHA256 in the repository's index, unpacked and never run here.
Nothing it fetches is committed or shipped. Adapted from the GTA Stories port's tool of the same name (GPL-3.0).

    python3 -I tools/phonebuild/termux_fetch.py DEST [--max-mb 100] [--list]

Termux keeps only the current version of each package: a stored file name or checksum is a 404 within days (the Stories
port's issue #19). So nothing here is pinned: the repository's index is read first and says which files and checksums
are current; a file that vanished between the two is looked up again once. clang, lld and libllvm must be one version.

DEST must be new or empty and outside any git checkout. The packages: clang, lld, python and all the index says they
depend on (SKIP left out), so a library the compiler starts to need is picked up. The total is worked out from the index first; above
--max-mb nothing but the index is fetched. --list stops there. Files: DEST/deb/, DEST/root/ (unpacked),
DEST/symlinks.txt (links are listed, not made), DEST/SOURCES.txt. Standard library only.
"""
import argparse
import gzip
import hashlib
import io
import os
import re
import sys
import tarfile
import urllib.request

BASE = "https://packages-cf.termux.dev/apt/termux-main/"
INDEX = "dists/stable/main/binary-aarch64/Packages.gz"
ROOTS = ("clang", "lld", "python")
SKIP = ("ndk-sysroot", "libcompiler-rt")  # a second sysroot: the headers and link stubs come from the NDK's instead
ONE_VERSION = ("clang", "lld", "libllvm")


def get(base, path):
    # the CDN refuses Python's default User-Agent
    with urllib.request.urlopen(urllib.request.Request(base + path, headers={"User-Agent": "Debian APT-HTTP/1.3"})) as r:
        return r.read()


def parse_index(index):
    packages = {}
    for block in index.split("\n\n"):
        d = dict(re.findall(r"^([\w-]+): (.*)$", block, re.M))
        if "Package" in d:
            packages[d["Package"]] = d
    return packages


def choose(packages):
    """ROOTS with all they depend on, from the index as it is today."""
    want, todo = [], list(reversed(ROOTS))
    while todo:
        name = todo.pop()
        if name in want or name in SKIP:
            continue
        if name not in packages:
            sys.exit("termux_fetch: the index has no package " + name)
        want.append(name)
        for dep in packages[name].get("Depends", "").split(","):
            dep = dep.split("|")[0].split("(")[0].strip()
            if dep:
                todo.append(dep)
    versions = {packages[n]["Version"] for n in ONE_VERSION if n in want}
    if len(versions) > 1:
        sys.exit("termux_fetch: Termux is part way through a compiler update (%s): try again later"
                 % ", ".join(sorted(versions)))
    return want


def read_index(base):
    return parse_index(gzip.decompress(get(base, INDEX)).decode("utf-8"))


def unpack(name, data, dest):
    if data[:8] != b"!<arch>\n":
        sys.exit(name + ": not a .deb")
    off = 8
    while off < len(data):  # the .deb's ar members: debian-binary, control.tar.*, data.tar.*
        member = data[off:off + 16].decode().strip()
        size = int(data[off + 48:off + 58].decode().strip())
        body = data[off + 60:off + 60 + size]
        off += 60 + size + (size & 1)
        if not member.startswith("data.tar"):
            continue
        with tarfile.open(fileobj=io.BytesIO(body)) as t:
            for m in t.getmembers():
                if m.issym() or m.islnk():
                    with open(os.path.join(dest, "symlinks.txt"), "a") as f:
                        f.write("%s -> %s\n" % (m.name, m.linkname))
                else:
                    if hasattr(tarfile, "data_filter"):  # Python 3.12 / backports
                        t.extract(m, os.path.join(dest, "root"), filter="data")  # py-ok: behind hasattr
                    elif m.name.startswith("/") or ".." in m.name.split("/") or not (m.isfile() or m.isdir()):
                        sys.exit("termux_fetch: unsafe entry in a package: " + m.name)
                    else:
                        t.extract(m, os.path.join(dest, "root"))


def fetch_tools(dest, max_mb, only_list, base=BASE):
    dest = os.path.abspath(dest)
    if os.path.isdir(dest) and os.listdir(dest):
        sys.exit("termux_fetch: %s is not empty" % dest)
    here = dest
    while os.path.dirname(here) != here:
        if os.path.exists(os.path.join(here, ".git")):
            sys.exit("termux_fetch: %s is inside a git checkout (%s)" % (dest, here))
        here = os.path.dirname(here)
    packages = read_index(base)
    want = choose(packages)
    total = sum(int(packages[n]["Size"]) for n in want)
    for n in want:
        print("%-28s %-14s %10s" % (n, packages[n]["Version"], packages[n]["Size"]))
    print("total %d packages, %.1f MB" % (len(want), total / 1e6))
    if total > max_mb * 1e6:
        sys.exit("termux_fetch: more than %d MB: not downloaded" % max_mb)
    if only_list:
        return
    os.makedirs(os.path.join(dest, "deb"), exist_ok=True)
    for n in want:
        d = packages[n]
        try:
            data = get(base, d["Filename"])
        except OSError:  # replaced since the index was read: ask again
            packages = read_index(base)
            choose(packages)  # the compiler still one version
            d = packages[n]
            data = get(base, d["Filename"])
        sha = hashlib.sha256(data).hexdigest()
        if sha != d["SHA256"]:
            sys.exit("%s: sha256 %s, the index says %s" % (n, sha, d["SHA256"]))
        with open(os.path.join(dest, "deb", os.path.basename(d["Filename"])), "wb") as f:
            f.write(data)
        with open(os.path.join(dest, "SOURCES.txt"), "a") as f:
            f.write("%s %s %s%s sha256=%s\n" % (n, d["Version"], base, d["Filename"], sha))
        unpack(n, data, dest)
    print("ok: " + dest)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dest")
    ap.add_argument("--max-mb", type=int, default=100)
    ap.add_argument("--list", action="store_true", help="only the index: names, versions, sizes")
    a = ap.parse_args()
    fetch_tools(a.dest, a.max_mb, a.list)
