#!/usr/bin/env python3
"""The downloads RecompLauncher installs: the committed source with recomplauncher.json at the top. No game code or data.

    python3 tools/package_recomplauncher.py [--out DIR] [--ref HEAD]

Writes GTA-SA-PS2-Recompiled-<VERSION>-Windows-x64.zip and ...-Linux-x64.tar.gz (the same files) into DIR
(build/recomplauncher-dist). Only what `git archive REF` holds goes in, so nothing uncommitted, ignored or local does;
run it in a clone of the public repository. It stops if a file looks like game data or a package.
Nothing is uploaded.
"""
import argparse
import io
import os
import re
import subprocess
import sys
import tarfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# what the development tree has and the public one does not
LEFT_OUT = ("internal", ".claude", "docs/media", "docs/trailer", "tools/trailer", "docs/HELPERS.md")
FORBIDDEN = re.compile(r"(?i)\.(iso|elf|chd|pss|irx|img|sapack|apk|ipa|mp4|ps2|mcd)$|(^|/)(SLUS|SLES|SCUS)_|"
                       r"(^|/)generated[^/]*/|(^|/)(mc0|mc1|sa\.ini)(/|$)")
NEEDED = ("recomplauncher.json", "recomplauncher.cmd", "recomplauncher.sh", "tools/recomplauncher.py", "VERSION")


def left_out(name):
    return any(name == p or name.startswith(p + "/") for p in LEFT_OUT)


def committed_tree(ref):
    """[(name, mode, bytes)] of the committed tree (git archive: line endings as .gitattributes says)."""
    tar = subprocess.run(["git", "-C", ROOT, "archive", "--format=tar", ref], check=True, capture_output=True).stdout
    out = []
    with tarfile.open(fileobj=io.BytesIO(tar)) as t:
        for m in t.getmembers():
            if m.isdir() or left_out(m.name):
                continue
            if not m.isfile():
                sys.exit("package: not a plain file: " + m.name)
            if FORBIDDEN.search(m.name):
                sys.exit("package: looks like game data or a package, not shipped: " + m.name)
            out.append((m.name, 0o755 if m.mode & 0o100 else 0o644, t.extractfile(m).read()))
    missing = [n for n in NEEDED if n not in {name for name, _, _ in out}]
    if missing:
        sys.exit("package: %s is not in %s (commit it first)" % (", ".join(missing), ref))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "recomplauncher-dist"))
    ap.add_argument("--ref", default="HEAD", help="the commit or tag to package")
    a = ap.parse_args(argv)
    files = committed_tree(a.ref)
    version = dict((n, d) for n, _, d in files)["VERSION"].decode().strip()
    base = os.path.join(a.out, "GTA-SA-PS2-Recompiled-%s-" % version)
    os.makedirs(a.out, exist_ok=True)
    with zipfile.ZipFile(base + "Windows-x64.zip", "w", zipfile.ZIP_DEFLATED) as z:
        for name, mode, data in files:
            info = zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0))
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, data)
    with tarfile.open(base + "Linux-x64.tar.gz", "w:gz") as t:
        for name, mode, data in files:
            info = tarfile.TarInfo(name)
            info.size, info.mode, info.mtime = len(data), mode, 1577836800
            t.addfile(info, io.BytesIO(data))
    for end in ("Windows-x64.zip", "Linux-x64.tar.gz"):
        print("package: %s (%d files, %.1f MB)" % (base + end, len(files), os.path.getsize(base + end) / (1 << 20)))


if __name__ == "__main__":
    main()
