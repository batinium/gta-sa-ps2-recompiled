#!/usr/bin/env python3
"""Check that every relative link in the Markdown files resolves.

    python3 tools/check_docs.py [--quiet]

Looks at the tracked *.md files (README.md, THIRD_PARTY_NOTICES.md, docs/, ...),
finds [text](target) links and `[ref]: target` definitions, skips web and mailto
links, and checks that the file or folder exists. A "#heading" fragment into a
Markdown file is checked against that file's headings. Also checks that `path/file.ext`
mentions of repository files exist. Code blocks are ignored.
Everything under internal/ is skipped: those are private, historical agent notes and status
reports that name files which have since moved or gone, not documentation.
Exit code 0 when everything resolves, 1 otherwise.
"""
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LINK = re.compile(r"(?<!!)\[[^\]]*\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)|^\[[^\]]+\]:\s*(\S+)", re.M)
# `path/to/file.ext` mentions of files in the repository (docs/PS2RECOMP_PATCHES.md is the history
# of the fork base and names files this repository does not carry, so it is skipped)
REF = re.compile(r"`((?:docs|tools|src|launcher|android|examples|tests|game|cmake)/[\w./-]+\.(?:md|py|cpp|h|mm|java|json|cmake|txt|sh|ini|in|hlsl|toml|csv|lang))`")
REF_SKIP = ("docs/PS2RECOMP_PATCHES.md",)
FENCE = re.compile(r"^(```|~~~).*?^\1", re.M | re.S)


def tracked_markdown():
    try:
        out = subprocess.run(["git", "ls-files", "*.md"], cwd=ROOT, capture_output=True,
                             text=True, check=True).stdout.split()
        if out:
            return out
    except (OSError, subprocess.CalledProcessError):
        pass
    found = []
    for base, dirs, files in os.walk(ROOT):
        dirs[:] = [d for d in dirs if d not in (".git", "build", "third_party", "deps")]
        found += [os.path.relpath(os.path.join(base, f), ROOT) for f in files if f.endswith(".md")]
    return found


def slug(heading):
    h = re.sub(r"[`*_]", "", heading.strip().lower())
    h = re.sub(r"[^\w\- ]", "", h)
    return h.replace(" ", "-")


def anchors(path):
    try:
        text = open(path, encoding="utf-8").read()
    except OSError:
        return set()
    text = FENCE.sub("", text)
    return {slug(m.group(1)) for m in re.finditer(r"^#{1,6}\s+(.*?)\s*#*\s*$", text, re.M)}


def main():
    quiet = "--quiet" in sys.argv
    bad = 0
    checked = 0
    for rel in sorted(tracked_markdown()):
        # internal/ = historical agent notes (private repo only); they legitimately name files
        # that no longer exist, so they are not documentation and are not checked.
        if rel.startswith(("third_party/", "internal/")):
            continue
        path = os.path.join(ROOT, rel)
        if not os.path.isfile(path):
            continue
        text = FENCE.sub("", open(path, encoding="utf-8").read())
        if rel not in REF_SKIP:
            for m in REF.finditer(text):
                checked += 1
                if not os.path.exists(os.path.join(ROOT, m.group(1))):
                    print(f"{rel}: names a file that is not there -> {m.group(1)}")
                    bad += 1
        for m in LINK.finditer(text):
            target = m.group(1) or m.group(2)
            if re.match(r"^[a-z][a-z0-9+.-]*:", target, re.I):
                continue
            file_part, _, frag = target.partition("#")
            dest = path if file_part == "" else os.path.normpath(os.path.join(os.path.dirname(path), file_part))
            checked += 1
            if not os.path.exists(dest):
                print(f"{rel}: broken link -> {target}")
                bad += 1
            elif frag and dest.endswith(".md") and slug(frag) not in anchors(dest):
                print(f"{rel}: no heading '#{frag}' in {os.path.relpath(dest, ROOT)}")
                bad += 1
    if not quiet or bad:
        print(f"{checked} links and file mentions checked, {bad} broken")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
