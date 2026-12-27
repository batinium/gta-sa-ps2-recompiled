#!/usr/bin/env python3
"""The app's host code and the recompiled code agree on where the game's tables are (tools/table_layout.py), on every
platform. 0.1.0 and 0.1.1 shipped phone apps that did not.

    python3 tools/table_layout_check.py          no disc, no NDK, no Xcode: the numbers, the checks, src/game/sa_wideids.h
                                                 compiled with right and wrong numbers, and the real compile commands of
                                                 every build tree that is in build/ (Android runtime and pack, iOS, desktop)
"""
import json
import os
import shlex
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402  Checks
import headless  # noqa: E402  the C++ compiler
import pack_content  # noqa: E402
import table_layout as tl  # noqa: E402

check = gamectl.Checks()
# what 0.1.1's phone builds were compiled with: CMakeLists.txt's defaults, only the extra ids right
PHONE_011 = {"SA_MODELINFO_PTRS_BASE": "0x007A8780", "SA_STREAMINFO_BASE": "0x007C3C70", "SA_CARGEN_BASE": "0x007BC770", "SA_CARGEN_CAPACITY": "400",
             "SA_ID_EXTRA": "5900", "SA_TXD_EXTRA": "2390", "SA_COL_EXTRA": "145", "SA_IPL_EXTRA": "0"}


def flags(values):
    return " ".join("-D%s=%su" % kv for kv in sorted(values.items()))


def fake_tree(folder, files):
    """A CMake tree's compile_commands.json: {file under the repository: {definition: number}}."""
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "compile_commands.json"), "w", encoding="utf-8") as f:
        json.dump([{"file": os.path.join(tl.ROOT, p), "command": "c++ %s -c %s" % (flags(v), p)} for p, v in files.items()], f)
    return folder


def standard_numbers(work):
    # A moved or incomplete source block must fail closed instead of silently using guessed addresses.
    bad_root = os.path.join(work, "incomplete")
    os.makedirs(os.path.join(bad_root, "tools"))
    with open(os.path.join(bad_root, "tools", "recompile.py"), "w", encoding="utf-8") as f:
        f.write("def _convert_sa_sources():\n    default_tables = ''\n")
    try:
        tl.default_options(bad_root)
        check(False, "an incomplete relocation block stops the build")
    except tl.LayoutError:
        check(True, "an incomplete relocation block stops the build")
    standard = tl.standard_layout()
    names = {n for pair in pack_content.TABLE_DEFINES.values() for n in pair if n} | {n for _, n in pack_content.EXTRAS}
    check(names <= {item.split("=")[0] for item in standard.split(",")}, "the standard numbers, all of them, without generated code or a disc")
    os.environ["SA_RELOCATE_IDS"], os.environ["SA_ID_EXTRA"] = "0", "100"
    check(tl.standard_layout() == standard, "the environment of the build does not change them")
    del os.environ["SA_RELOCATE_IDS"], os.environ["SA_ID_EXTRA"]
    check(tl.app_layout() == standard, "they are the numbers of 0.1.0 / 0.1.1 packs (or MIN_REVISION refuses those)")
    was, tl.UNMARKED_PACKS = tl.UNMARKED_PACKS, "0" * 16
    try:
        tl.app_layout()
        check(False, "moving a table without MIN_REVISION stops the build")
    except tl.LayoutError as e:
        check("MIN_REVISION" in str(e), "moving a table without MIN_REVISION stops the build")
    tl.UNMARKED_PACKS = was
    for folder in ("generated-sa", "generated"):
        if tl.generated_layout(os.path.join(tl.ROOT, folder)):
            check(tl.generated_layout(os.path.join(tl.ROOT, folder)) == standard, "the recompiled code in %s/ has them too" % folder)
    return standard


def builds(work, standard):
    values = tl.cmake_table_defines(os.path.join(work, "none"))
    ours = dict(item.split("=") for item in standard.split(","))
    check(all(int(v, 0) == int(ours.get(k, -1)) for k, v in values.items()), "CMake gets the same numbers")
    cache = os.path.join(work, "old")
    os.makedirs(cache)
    with open(os.path.join(cache, "CMakeCache.txt"), "w") as f:
        f.write("".join("%s:STRING=%s\n" % kv for kv in PHONE_011.items()))
    again = tl.cmake_table_defines(cache)
    check(all(int(again[k], 0) == int(ours[k]) for k in PHONE_011 if int(PHONE_011[k], 0) != int(ours[k])), "a CMake cache with the old numbers is corrected")
    right = {k: v for k, v in ours.items()}
    good = fake_tree(os.path.join(work, "good"), {"src/game/sa_newids.cpp": right, "src/android/pack_loader.cpp": right, "src/android/pack_entry.cpp": {}})
    check(tl.check_tree(good) == [], "a tree with the right numbers passes")
    for name, files in (("the numbers of 0.1.1's phone builds", {"src/game/sa_newids.cpp": PHONE_011}),
                        ("one file with other numbers", {"src/game/sa_newids.cpp": right, "src/game/sa_trainer.cpp": dict(right, SA_CARGEN_CAPACITY="400")}),
                        ("a game file without numbers", {"src/game/sa_newids.cpp": right, "src/game/sa_trainer.cpp": {}}),
                        ("no numbers at all", {"src/main.cpp": {}})):
        bad = fake_tree(os.path.join(work, "bad " + name), files)
        try:
            tl.require_tree(bad)
            check(False, "stops: " + name)
        except tl.LayoutError:
            check(True, "stops: " + name)
    import android
    command = "c++ --target=aarch64-none-linux-android29 %s -c x.cpp" % flags(right)
    content = pack_content.content_id(tl.ROOT, "abi", ["--target=aarch64-none-linux-android29"])
    got = android.app_pack_ids(good, "abi")
    check(got[1] == standard == pack_content.layout_from_flags(shlex.split(command)), "the app's pack layout is what it was compiled with")
    check(content == pack_content.content_id(tl.ROOT, "abi", android.device_pack.codegen_flags(command)), "the numbers do not change the pack's content id")


def header(work, standard):
    cxx = headless.compiler()
    if not cxx:
        return print("skip sa_wideids.h: no C++ compiler")
    src = os.path.join(work, "t.cpp")
    with open(src, "w") as f:
        f.write('#include "game/sa_wideids.h"\nint main() { return gtasa::wideids::relocated() ? 0 : 1; }\n')

    def compiles(values):
        return subprocess.run([cxx, "-std=c++20", "-fsyntax-only", "-I", os.path.join(tl.ROOT, "src")] + shlex.split(flags(values)) + [src],
                              capture_output=True, text=True)
    r = compiles(dict(item.split("=") for item in standard.split(",")))
    check(r.returncode == 0, "sa_wideids.h compiles with the standard numbers %s" % r.stderr[-200:])
    r = compiles(PHONE_011)
    check(r.returncode != 0 and "tools/table_layout.py" in r.stderr, "and refuses those of 0.1.1's phone builds")
    check(compiles({}).returncode == 0, "and compiles for code that was not relocated")


def main():
    with tempfile.TemporaryDirectory(prefix="sa layout ") as work:
        standard = standard_numbers(work)
        builds(work, standard)
        header(work, standard)
    for path in tl.known_trees():
        problems = tl.check_tree(path, standard)
        check(not problems, "%s: %s" % (os.path.relpath(path, tl.ROOT), " | ".join(problems) or "the compile commands have the numbers"))
    print("table_layout_check: " + ("%d FAILED" % len(check.fails) if check.fails else "ok"))
    sys.exit(1 if check.fails else 0)


if __name__ == "__main__":
    main()
