#!/usr/bin/env python3
"""A CMake file must not need a file that a package leaves out: the build then works in a clone and stops for the player
(the AppImage could not configure: tests/vk_legacy/check.cpp).

    python3 tools/package_paths_check.py [ROOT]

The leave-out lists are the packagers' own (tools/build.py, tools/package_appimage.py, tools/package_recomplauncher.py). A
left-out path is allowed when the same CMake file asks `EXISTS "<that path>"` first. Read: paths after ${CMAKE_SOURCE_DIR},
${SA_ROOT}, ${CMAKE_CURRENT_SOURCE_DIR} or ${CMAKE_CURRENT_LIST_DIR}, and bare ones that begin with tests/ or examples/.
A path held in another variable is not seen.

It also must not put a ${variable} behind SHELL: without \\" around it: CMake splits that text at spaces, so the game did not compile
in a folder such as "My Games".
"""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import build  # noqa: E402
import package_appimage  # noqa: E402
import package_recomplauncher  # noqa: E402

FROM_ROOT = ("CMAKE_SOURCE_DIR", "SA_ROOT")
FROM_FILE = ("CMAKE_CURRENT_SOURCE_DIR", "CMAKE_CURRENT_LIST_DIR")
REF = re.compile(r'\$\{(%s)\}/([^\s")]+)|(?<![\w/}.-])((?:\.\./)*(?:tests|examples)/[^\s")]+)' % "|".join(FROM_ROOT + FROM_FILE))


def any_package_drops(path):
    """Whether any package that builds the game leaves `path` (from the repository's root) out."""
    return (build.not_needed(path) or path.lower().startswith(package_appimage.SOURCE_LEFT_OUT)
            or package_recomplauncher.left_out(path))


def missing_paths(name, text):
    """[(line, path)] of one CMake file `name` (from the root, with /) whose content is `text`."""
    code = [line.split("#", 1)[0] for line in text.split("\n")]
    guarded = set(re.findall(r'EXISTS\s+"([^"]+)"', "\n".join(code)))
    found = []
    for number, line in enumerate(code, 1):
        if line.lstrip().startswith("message("):  # a text that names a folder, not a file the build opens
            continue
        for m in REF.finditer(line):
            variable, tail, bare = m.groups()
            base = "" if variable in FROM_ROOT else os.path.dirname(name)
            path = os.path.normpath(os.path.join(base, tail or bare)).replace(os.sep, "/")
            if m.group(0) not in guarded and any_package_drops(path):
                found.append((number, path))
    return found


def unquoted_shell(text):
    """[(line, variable)]: what stands behind SHELL: and would be cut at a space of its value."""
    found = []
    for number, line in enumerate(text.split("\n"), 1):
        for m in re.finditer(r"SHELL:(.*)", line.split("# ", 1)[0]):
            bare = re.sub(r'\\"[^"]*\\"', "", m.group(1))  # \"...\" is one argument
            found += [(number, v) for v in re.findall(r"\$\{\w+\}", bare)]
    return found


def main(argv):
    root = os.path.abspath(argv[1] if len(argv) > 1 else os.path.dirname(HERE))
    listed = subprocess.run(["git", "ls-files", "-z"], cwd=root, capture_output=True, check=True).stdout.decode("utf-8")
    count = bad = 0
    for name in listed.split("\0"):
        if not (name.endswith(".cmake") or os.path.basename(name) == "CMakeLists.txt") or any_package_drops(name):
            continue
        with open(os.path.join(root, name), encoding="utf-8", errors="replace") as f:
            text = f.read()
        found = missing_paths(name, text)
        count += 1
        for line, variable in unquoted_shell(text):
            print('%s:%d SHELL: cuts %s at spaces: write \\"%s\\"' % (name, line, variable, variable))
            bad += 1
        for line, path in found:
            print('%s:%d needs %s, which a package leaves out: guard it with if(EXISTS "...") or ship it' % (name, line, path))
        bad += len(found)
    print("package paths: %d CMake files, %d problem(s)" % (count, bad))
    return 1 if bad or not count else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
