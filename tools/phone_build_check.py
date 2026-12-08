#!/usr/bin/env python3
"""The on-phone build's job (launcher/model/phone_build.h) on a computer: a folder of made-up packages stands for
Termux's server and a script for Python. No network.

Usage:  python3 tools/phone_build_check.py
"""
import gzip
import hashlib
import io
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
USR = "./data/data/com.termux/files/usr/"
# stands for Python: shows what it was given, fails when asked to, else writes the pack
SCRIPT = """#!/bin/sh
echo "$@"
echo "PYTHONHOME=$PYTHONHOME"
echo 'SA_PACK {"stage": "compile", "done": 1, "total": 2}'
[ -f "%s" ] && { echo "device_pack: no luck"; exit 1; }
while [ $# -gt 1 ]; do [ "$1" = --out ] && echo pack > "$2"; shift; done
"""


def tar_bytes(files, links=()):
    data = io.BytesIO()
    with tarfile.open(fileobj=data, mode="w", format=tarfile.GNU_FORMAT) as t:
        for name, text, mode in files:
            info = tarfile.TarInfo(name)
            info.size, info.mode = len(text), mode
            t.addfile(info, io.BytesIO(text))
        for name, target in links:
            info = tarfile.TarInfo(name)
            info.type, info.linkname = tarfile.SYMTYPE, target
            t.addfile(info)
    return data.getvalue()


def deb(data_tar):
    out = b"!<arch>\n"
    for name, body in (("debian-binary", b"2.0\n"), ("data.tar.xz", data_tar)):
        out += ("%-16s%-12s%-6s%-6s%-8s%-10d`\n" % (name, "0", "0", "0", "644", len(body))).encode() + body
        out += b"\n" if len(body) & 1 else b""
    return out


def make_fixture(dir_):
    server = os.path.join(dir_, "server")
    os.makedirs(os.path.join(server, "pool"))
    os.makedirs(os.path.join(server, "dists", "stable", "main", "binary-aarch64"))
    script = (SCRIPT % os.path.join(dir_, "fail")).encode()
    packages = {
        "clang": (deb(tar_bytes([(USR + "bin/clang-21", b"clang", 0o755), (USR + "bin/other", b"x", 0o755),
                                 (USR + "../../../../../../escape", b"x", 0o644)])), "libx"),
        "lld": (deb(tar_bytes([(USR + "bin/lld", b"lld", 0o755)])), ""),
        "libx": (deb(tar_bytes([(USR + "lib/libx.so.1", b"library", 0o644)],
                               [(USR + "lib/libx.so", "libx.so.1"), (USR + "lib/out.so", "/etc/hosts")])), ""),
        "python": (deb(tar_bytes([(USR + "bin/python3.14", script, 0o755)])), "libx"),
    }
    index = ""
    for name, (body, depends) in packages.items():
        index += "Package: %s\nVersion: 1\nFilename: pool/%s.deb\nSize: %d\nSHA256: %s\n%s\n" % (
            name, name, len(body), hashlib.sha256(body).hexdigest(), "Depends: %s\n" % depends if depends else "")
        with open(os.path.join(server, "pool", name + ".deb"), "wb") as f:
            f.write(body)
    # python's file is first a broken one: its checksum differs from the index's
    shutil.move(os.path.join(server, "pool", "python.deb"), os.path.join(dir_, "good.deb"))
    with open(os.path.join(server, "pool", "python.deb"), "wb") as f:
        f.write(b"broken")
    with gzip.open(os.path.join(server, "dists", "stable", "main", "binary-aarch64", "Packages.gz"), "wt") as f:
        f.write(index)
    with open(os.path.join(dir_, "kit.tar"), "wb") as f:
        f.write(tar_bytes([("kit/kit.json", b"{}", 0o644), ("kit/tools/device_pack.py", b"", 0o644)]))


def main():
    work = tempfile.mkdtemp(prefix="sa_phone_build_")
    try:
        fixture, scratch = os.path.join(work, "fixture"), os.path.join(work, "scratch")
        os.makedirs(scratch)
        make_fixture(fixture)
        exe = headless.build_test("phone_build_check", ["tests/phone_build/phone_build_check.cpp", "launcher/model/phone_build.cpp",
                                                        "launcher/model/json.cpp"],
                                  includes=["launcher"], flags=list(headless.FLAGS) + ["-DSA_MODS_ZLIB"], libs=["-lz"],
                                  deps=["launcher/model/phone_build.h"])
        return subprocess.call([exe, fixture, scratch])
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
