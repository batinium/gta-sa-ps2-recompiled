#!/usr/bin/env python3
"""Check that every relative link and picture in the Markdown files resolves, and that the index names every page.

    python3 tools/check_docs.py [--quiet]

Looks at the tracked *.md files (README.md, THIRD_PARTY_NOTICES.md, docs/, ...),
finds [text](target) links and `[ref]: target` definitions, skips web and mailto
links, and checks that the file or folder exists. Pictures count too: ![text](file), <img src="file"> and
<source srcset="file">. A "#heading" fragment into a
Markdown file is checked against that file's headings. Also checks that `path/file.ext`
mentions of repository files exist. Code blocks are ignored.
Every page in docs/ has to be linked from the index, docs/README.md; a folder with a README.md of its own
is named by that one page, which links the rest of its folder.
A way through the settings menu, "F2 > Graphics > Quality and speed > ...", is checked against the menu's own pages, groups and row names (menu_ways).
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
# pictures: the Markdown form, and the HTML one (the first address of a srcset)
PICTURE = re.compile(r"!\[[^\]]*\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)"
                     r"|<(?:img|source)\b[^>]*?\ssrc(?:set)?\s*=\s*[\"']([^\"'\s,]+)", re.I)
INLINE_CODE = re.compile(r"`[^`\n]*`")
INDEX = "docs/README.md"
# `path/to/file.ext` mentions of files in the repository (the runtime patch lists, docs/PS2RECOMP_PATCHES.md and each game's, are
# history: they name files of the fork base and files that have moved since, so they are skipped)
REF = re.compile(r"`((?:docs|tools|src|launcher|android|examples|tests|game|cmake)/[\w./-]+\.(?:md|py|cpp|h|mm|java|json|cmake|txt|sh|ini|in|hlsl|toml|csv|lang))`")
REF_SKIP = ("docs/PS2RECOMP_PATCHES.md", "docs/SA_PATCHES.md", "games/bully/docs/PATCHES.md", "games/stories/docs/PATCHES.md")
FENCE = re.compile(r"^(```|~~~).*?^\1", re.M | re.S)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from parked import is_parked  # noqa: E402  tools/parked_paths.txt: folders not yet ported onto the shared code


def tracked_markdown():
    try:
        out = subprocess.run(["git", "ls-files", "*.md"], cwd=ROOT, capture_output=True,
                             text=True, check=True).stdout.split()
        if out:  # parked folders (tools/parked_paths.txt) keep their old links until their port stage
            return [f for f in out if not is_parked(f, "docs")]
    except (OSError, subprocess.CalledProcessError):
        pass
    found = []
    for base, dirs, files in os.walk(ROOT):
        dirs[:] = [d for d in dirs if d not in (".git", "build", "third_party", "deps")]
        found += [os.path.relpath(os.path.join(base, f), ROOT).replace(os.sep, "/") for f in files if f.endswith(".md")]
    return [f for f in found if not is_parked(f, "docs")]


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


def doc_targets(text):
    """Every (kind, address) a page points at. A picture leaves its place, so that a link around it is found too."""
    text = FENCE.sub("", text)
    found = [("picture", m.group(1) or m.group(2)) for m in PICTURE.finditer(INLINE_CODE.sub("", text))]
    found += [("link", m.group(1) or m.group(2)) for m in LINK.finditer(PICTURE.sub("picture", text))]
    return [(kind, t) for kind, t in found if not re.match(r"^([a-z][a-z0-9+.-]*:|//)", t, re.I)]


def doc_path(rel, target):
    """The repository path a relative address on the page `rel` means, with '/'."""
    file_part = target.partition("#")[0]
    return os.path.normpath(os.path.join(os.path.dirname(rel), file_part)).replace(os.sep, "/") if file_part else rel


def index_holes(pages):
    """(page, the index that has to link it) for each page in docs/ that its index leaves out."""
    linked = {}
    for page in pages:
        if not page.startswith("docs/") or page == INDEX:
            continue
        own = os.path.dirname(page) + "/README.md"
        index = own if own in pages and own != page else INDEX
        if index not in linked:
            with open(os.path.join(ROOT, index), encoding="utf-8") as f:
                linked[index] = {doc_path(index, t) for kind, t in doc_targets(f.read()) if kind == "link"}
        if page not in linked[index]:
            yield page, index


# where the settings menu's rows are named: "Page", "Group" side by side (the shared table, each game's own rows) and every text of the menus
MENU_PLACES = ("src/settings/settings_layout.cpp", "src/game/sa_profile.cpp", "games/bully/options.cpp", "games/bully/menu_settings.cpp", "games/stories/common/stories_menus.cpp")
MENU_TEXTS = ("src/ui/lang/en.lang", "games/stories/lang/en.lang")
MENU_FIRST = ("Search settings", "Multiplayer", "Saves", "Achievements", "Create your CJ")  # rows of the first page that are no page of settings
MENU_WAY = re.compile(r"F2\*{0,2}\)? (?:>|&gt;) ([^\n|`]{3,120})")
MENU_SKIP = REF_SKIP + ("games/stories/docs/UPSTREAM_README.md", "games/stories/docs/releases/")  # (each release's page: as it was)


def menu_ways():
    """A function that says what is wrong with the text after "F2 > ", None when it leads somewhere."""
    code = "".join(open(os.path.join(ROOT, p), encoding="utf-8").read() for p in MENU_PLACES if os.path.exists(os.path.join(ROOT, p)))
    texts = {line.split("\t")[0] for p in MENU_TEXTS if os.path.exists(os.path.join(ROOT, p)) for line in open(os.path.join(ROOT, p), encoding="utf-8") if "\t" in line}
    found = re.search(r"kCategories = \{([^}]*)\}", code)
    pages = re.findall(r'"([^"]+)"', found.group(1)) if found else []
    groups = {p: {g for g in re.findall(r'"%s",\s*"([^"]+)"' % re.escape(p), code)} | {"Advanced"} for p in pages}
    shortest = {t for t in texts if len(t) > 2}

    def starts(text, names):  # the longest of `names` that `text` begins with, as whole words
        return max((n for n in names if text.startswith(n) and not text[len(n):len(n) + 1].isalnum()), key=len, default=None)

    def wrong(way):
        steps = [re.sub(r"^[*\"']+", "", p).strip() for p in re.split(r"\s*(?:>|&gt;)\s*", re.split(r" F2|\.\s", way)[0])]
        page = starts(steps[0], pages)
        if not page:
            return None if starts(steps[0], MENU_FIRST) else "no such page"
        if len(steps) == 1:
            return None
        if not starts(steps[1], groups[page]):
            return "no such group on " + page if len(steps) > 2 or not starts(steps[1], shortest) else None
        return "no such row or heading" if len(steps) > 2 and not starts(steps[2], shortest | set(re.findall(r'"([^"]{3,60})"', code))) else None
    return wrong if pages else lambda way: None


def main():
    quiet = "--quiet" in sys.argv
    bad = 0
    checked = 0
    pages = sorted(p for p in tracked_markdown() if os.path.isfile(os.path.join(ROOT, p)))
    wrong_way = menu_ways()
    for rel in pages:
        # internal/ = historical agent notes (private repo only); they legitimately name files
        # that no longer exist, so they are not documentation and are not checked.
        if rel.startswith(("third_party/", "internal/")):
            continue
        path = os.path.join(ROOT, rel)
        with open(path, encoding="utf-8") as f:
            text = FENCE.sub("", f.read())
        if rel not in REF_SKIP:
            for m in REF.finditer(text):
                checked += 1
                if not os.path.exists(os.path.join(ROOT, m.group(1))):
                    print(f"{rel}: names a file that is not there -> {m.group(1)}")
                    bad += 1
        if not rel.startswith(MENU_SKIP):
            for m in MENU_WAY.finditer(re.sub(r"\n(?!\n)[ \t]*", " ", text)):  # (a way may go on in the next line)
                checked += 1
                if why := wrong_way(m.group(1)):
                    print(f"{rel}: {why} in the settings menu -> F2 > {m.group(1)[:80]}")
                    bad += 1
        for kind, target in doc_targets(text):
            checked += 1
            dest = os.path.join(ROOT, doc_path(rel, target))
            frag = target.partition("#")[2]
            if not os.path.exists(dest):
                print(f"{rel}: {'picture is not there' if kind == 'picture' else 'broken link'} -> {target}")
                bad += 1
            elif frag and dest.endswith(".md") and slug(frag) not in anchors(dest):
                print(f"{rel}: no heading '#{frag}' in {os.path.relpath(dest, ROOT)}")
                bad += 1
    for page, index in index_holes(pages):
        print(f"{index}: no link to {os.path.relpath(page, os.path.dirname(index))}")
        bad += 1
    if not quiet or bad:
        print(f"{checked} links, pictures and file mentions checked, {bad} broken")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
