#!/usr/bin/env python3
"""The addresses and sizes of the game tables the recompiler moves, for every build of the app (docs/ANDROID.md "The game
pack", docs/MODS_IDS.md "Wide ids"): one source, and a check of what a build tree was really given.

tools/relocate_tables.py moves the tables inside the recompiled code; the host code (src/game/sa_wideids.h) must be
compiled with the same numbers. The phone apps of 0.1.0 and 0.1.1 were not: tools/android.py and tools/ios.py left
CMakeLists.txt's defaults (the disc's own addresses), so every feature that reads those tables saw stale memory.

    python3 tools/table_layout.py print                   the standard numbers (what every pack's code uses)
    python3 tools/table_layout.py check [TREE ...]        the real compile commands of CMake trees against them; without
                                                          TREE every tree found in build/ (Android runtime and pack, iOS,
                                                          the computer's). Exit 1: some file has other numbers

The standard numbers are not written down here. They are what tools/recompile.py does by default: its own lines that
choose the tables and shifts are run (with an empty environment), and tools/relocate_tables.py's `stamp` writes the same
relocate_tables.json a recompile would. No generated code and no disc is needed, so a release APK gets them too.
tools/recompile.py's cmake_game_defines turns that file into CMake values, for the computer's build and for these.
"""
import ast
import hashlib
import json
import os
import shlex
import subprocess
import sys
import tempfile

import pack_content  # the layout string of a relocate_tables.json / of compile flags

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

STAMP = "relocate_tables.json"
# The layout (hashed) of every pack that says nothing about its layout: 0.1.0 and 0.1.1. The app accepts those packs unseen,
# so it must be compiled with these numbers for as long as pack_content.MIN_REVISION is 0.
UNMARKED_PACKS = "54dd2595fc54cdec"


class LayoutError(Exception):
    pass


def default_options(root=ROOT):
    """tools/relocate_tables.py's arguments of a default recompile, from tools/recompile.py's own statements (from
    `default_tables = ...` to `shift_args = ...` in _convert_sa_sources()), run with an empty environment: what a player's pack gets."""
    path = os.path.join(root, "tools", "recompile.py")
    with open(path, encoding="utf-8") as f:
        tree = ast.parse(f.read())
    body = next((n.body for n in tree.body if isinstance(n, ast.FunctionDef) and n.name == "_convert_sa_sources"), [])

    def assigns(node, name):
        return isinstance(node, ast.Assign) and any(getattr(t, "id", "") == name for t in node.targets)

    first = next((i for i, n in enumerate(body) if assigns(n, "default_tables")), None)
    last = next((i for i, n in enumerate(body) if assigns(n, "shift_args")), None)
    if first is None or last is None or last < first:
        raise LayoutError("tools/recompile.py no longer says which tables it moves (default_tables ... shift_args): update tools/table_layout.py")

    class NoEnvironment:
        environ = {}

    values = {"os": NoEnvironment}
    exec(compile(ast.Module(body[first:last + 1], []), path, "exec"), values)  # our own source file, a dozen assignments
    if not values["reloc"]:
        raise LayoutError("tools/recompile.py does not move the tables by default any more: update tools/table_layout.py")
    return ["--tables", values["reloc_tables"]] + values["shift_args"]


def write_standard(folder, root=ROOT):
    """`folder`/relocate_tables.json as a default recompile writes it."""
    os.makedirs(folder, exist_ok=True)
    cmd = [sys.executable, "-I", "-X", "utf8", os.path.join(root, "tools", "relocate_tables.py"), "stamp", folder] + default_options(root)
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0 or not os.path.isfile(os.path.join(folder, STAMP)):
        raise LayoutError("tools/relocate_tables.py stamp failed: " + (r.stderr or r.stdout).strip()[-400:])
    return folder


def standard_layout(root=ROOT):
    """The layout string (pack_content.py) of the code every player's pack is made of."""
    with tempfile.TemporaryDirectory(prefix="sa_layout_") as d:
        return pack_content.layout_from_json(os.path.join(write_standard(d, root), STAMP))


def app_layout():
    """The layout the shareable app must be compiled with: the standard one. LayoutError when the app would accept packs with
    other numbers: those of 0.1.0 / 0.1.1 carry no layout, only MIN_REVISION can refuse them."""
    layout = standard_layout()
    if pack_content.MIN_REVISION == 0 and hashlib.sha1(layout.encode()).hexdigest()[:16] != UNMARKED_PACKS:
        raise LayoutError("the recompiler moves the game's tables elsewhere than in 0.1.0 / 0.1.1, whose packs carry no layout and would "
                          "still be accepted: raise MIN_REVISION in tools/pack_content.py (players make their pack again)")
    return layout


def generated_layout(generated_root):
    """The layout string of a generated-sa folder ("" when its code was not relocated)."""
    return pack_content.layout_from_json(os.path.join(generated_root, STAMP))


def cmake_table_defines(tree, generated_root=None):
    """The CMake values that give the host code in build tree `tree` the numbers of the generated code in `generated_root`,
    or the standard ones (None). Every value the tree's cache does not have already, so an old cache is corrected."""
    import recompile
    if generated_root:
        values = recompile.cmake_game_defines(tree, "sa", generated_root)
    else:
        with tempfile.TemporaryDirectory(prefix="sa_layout_") as d:
            values = recompile.cmake_game_defines(tree, "sa", write_standard(d))
    return {k: v for k, v in values.items() if k not in ("SA_GAME", "SA_GENERATED_DIR")}


def differences(have, want):
    """["SA_CARGEN_BASE is 0x7BC770, not 0x9F80000", ...] between two layout strings."""
    def parse(text):
        return dict(item.split("=") for item in text.split(",") if item)

    a, b = parse(have), parse(want)
    show = lambda v: "missing" if v is None else "0x%X" % int(v) if int(v) > 0xFFFF else v
    return ["%s is %s, not %s" % (k, show(a.get(k)), show(b.get(k))) for k in sorted(set(a) | set(b)) if a.get(k) != b.get(k)]


def tree_layouts(tree):
    """{layout string: [files]} of a tree's compile commands, and the files of this game's own code that got no numbers.
    The recompiled code itself and the pack's glue are compiled without them (they are in the code already)."""
    with open(os.path.join(tree, "compile_commands.json"), encoding="utf-8") as f:
        commands = json.load(f)
    found, without = {}, []
    for c in commands:
        path = c["file"].replace("\\", "/")
        args = c.get("arguments") or shlex.split(c["command"])
        layout = pack_content.layout_from_flags(args)
        if layout:
            found.setdefault(layout, []).append(path)
        elif path.startswith(ROOT.replace("\\", "/") + "/src/game/"):
            without.append(path)
    return found, without


def check_tree(tree, want=None):
    """Problems (text) of the compile commands in `tree` against the layout `want` (default: the standard one)."""
    want = want or standard_layout()
    found, without = tree_layouts(tree)
    if not found:
        return ["no compile command has the table addresses (SA_MODELINFO_PTRS_BASE ...)"]
    problems = ["%d file(s) of src/game without the table addresses, e.g. %s" % (len(without), without[0])] if without else []
    for layout, files in found.items():
        if layout != want:
            diff = differences(layout, want)
            problems.append("%d file(s), e.g. %s: %s%s" % (len(files), os.path.basename(files[0]), "; ".join(diff[:3]),
                                                          " and %d more" % (len(diff) - 3) if len(diff) > 3 else ""))
    return problems


def require_tree(tree, want=None):
    """The layout string `tree` really compiles with; LayoutError when it is not `want` (default: the standard one)."""
    want = want or standard_layout()
    problems = check_tree(tree, want)
    if problems:
        raise LayoutError("this build would read the game's tables at other addresses than the recompiled code does (%s): %s. "
                          "Delete that folder and build again; if it stays, tools/table_layout.py and CMakeLists.txt disagree"
                          % (tree, " | ".join(problems)))
    return want


def known_trees():
    """The CMake trees of the app in this checkout's build folder."""
    import glob
    out = []
    for pattern in ("android/cxx", "android/cxx-runtime*", "android/cxx-pack*", "ios/runtime/*", "release"):
        for tree in sorted(glob.glob(os.path.join(ROOT, "build", *pattern.split("/")))):
            if os.path.isfile(os.path.join(tree, "compile_commands.json")):
                out.append(tree)
    return out


def main():
    args = sys.argv[1:]
    if args == ["print"]:
        print(standard_layout().replace(",", "\n"))
        return 0
    if args[:1] != ["check"]:
        print(__doc__)
        return 2
    trees, want, bad = args[1:] or known_trees(), standard_layout(), 0
    if not trees:
        print("[layout] no build tree with compile commands in build/")
    for tree in trees:
        problems = check_tree(tree, want)
        bad += bool(problems)
        print("[layout] %s: %s" % (tree, "ok" if not problems else "WRONG: " + " | ".join(problems)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
