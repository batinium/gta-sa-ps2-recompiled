#!/usr/bin/env python3
"""File reads into the game's RAM (runtime/ps2_guest_read.h), checked without a game.

    python3 tools/guest_read_check.py [--rule]      --rule: only the look through the source, no compiler needed

"Draw on a second core" write protects pages of guest RAM. fread, istream::read, read, ReadFile, recv into such a page fail: a save said
"Load Failed!" by chance. Two parts:
  the test   (tests/guest_read) reads files into protected memory each way: the plain calls fail, ours do not
  the rule   no call in the code San Andreas runs may read a file straight into memory it was given: it reads into a buffer of its own,
             through ps2_guest_read, or stands in GIVEN below with the reason why guest RAM cannot be there
Exits non-zero on a failure.
"""
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
from i18n_game import blank_comments  # noqa: E402

RUNTIME = "third_party/PS2Recomp/ps2xRuntime"
IOP = "third_party/PS2Recomp/ps2xIOP"
FOLDERS = [RUNTIME + "/src", RUNTIME + "/include", RUNTIME + "/host_include", IOP + "/src", "src"]
HELPER = RUNTIME + "/host_include/runtime/ps2_guest_read.h"

# (file, call and destination as written) -> why it is never guest RAM
GIVEN = {
    (RUNTIME + "/src/lib/ps2_vfs.cpp", "read(destination)"): "PS2Vfs::read hands it to the open file's own read, which is ps2_guest_read::file or a copy",
    (RUNTIME + "/src/lib/ps2_iop_host.cpp", "fread(destination)"): "readHostFile: its callers (iop_cdvd.cpp, iop_module_loader.cpp) read into a std::vector and copy from there",
    ("src/core/mods/disc_files.cpp", "read(dst)"): "the mod files laid over Bully's disc. Bully protects no pages; before San Andreas uses it this has to be ps2_guest_read::stream",
    ("src/core/mods/texture_swap.cpp", "read(img)"): "not a file read: decodes a picture into its own object",
    ("src/game/sa_diag.cpp", "ReadFile(p.buf)"): "the program's own output pipe, a member array",
    ("src/game/sa_mods.cpp", "read(dst)"): "readWhole in the mod scan: every caller gives a std::vector, the disc read copies from it",
    ("src/rhi/vulkan/lsfg/lsfg_dll.c", "fread(b)"): "malloc'ed two lines above",
    ("src/debug/crash_folder.cpp", "read(s)"): "readRaw: its callers' own buffers",
    ("src/debug/crash_folder.cpp", "_read(s)"): "readRaw: its callers' own buffers",
    ("src/util/unarc_io.h", "read(p)"): "archives being installed: the callers' own buffers",
    ("src/util/unarc_codecs.h", "read(p)"): "a decoder's read, no system call",
    ("src/util/unarc_codecs.h", "read(p + done)"): "a decoder's read, no system call",
}

CALL = re.compile(r"(?<![\w>])(?:std::|::)?(?P<name>fread(?:_unlocked)?|fgets|_?read|pread(?:64)?|readv|ReadFile|recv(?:from)?)\s*\(|(?:\.|->)(?P<method>read|readsome|get|getline)\s*\(")
CAST = re.compile(r"^(?:reinterpret_cast|static_cast)\s*<[^<>]*>\s*\((.*)\)$|^\(\s*(?:unsigned\s+)?(?:char|void|uint8_t)\s*\*\s*\)\s*(.*)$", re.S)
OWN = re.compile(r"^&?[\w.\[\]>-]+?(?:\(\))?(?:\.|->)data\(\)(?:\s*\+.*)?$|^&\w[\w.\[\]]*$", re.S)  # a container's bytes, a variable


def arguments(text, at):
    """the arguments of the call whose bracket opens just before `at`"""
    out, depth, start = [], 0, at
    for i in range(at, min(len(text), at + 2000)):
        c = text[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0:
                return out + [text[start:i].strip()]
            depth -= 1
        elif c == "," and depth == 0:
            out.append(text[start:i].strip())
            start = i + 1
    return []


def reads(text):
    """(line, call and destination) of every read by the system whose destination is not plainly the function's own memory"""
    text = blank_comments(text)
    for m in CALL.finditer(text):
        a, name = arguments(text, m.end()), m["name"]
        if m["method"]:
            if len(a) != 2 or m["method"] != "read":  # istream::read(to, n); a disc's read(at, n, to) copies by itself
                continue
            to = a[0]
        elif name.startswith("f"):
            if len(a) != (3 if name == "fgets" else 4):
                continue
            to = a[0]
        else:
            if len(a) < 3 or any(re.match(r"^(?:const\s+)?\w+\s*[*&\s]\s*\w+$", x) for x in a[:3]):
                continue  # a declaration
            if name == "read" and text[m.start():m.start() + 2] != "::" and not re.search(r"#\s*include\s*<(?:unistd|io)\.h>", text):
                continue  # a function of the file's own
            to = a[1]
        while CAST.match(to):
            g = CAST.match(to)
            to = (g[1] or g[2]).strip()
        base = re.match(r"^\w+", to)
        array = base and re.search(r"\b(?:char|uint8_t|uint32_t|int32_t|BYTE)\s+(?:\w+(?:\[[^\]]*\])?(?:\s*=\s*[^,;]*)?,\s*)*%s\s*\[" % base[0], text)
        if not OWN.match(to) and not array:
            yield text.count("\n", 0, m.start()) + 1, "%s(%s)" % (name or "read", " ".join(to.split()))


def rule(root=headless.ROOT, given=None):
    given = GIVEN if given is None else given
    bad, used = [], set()
    for folder in FOLDERS:
        for at, _, names in os.walk(os.path.join(root, folder)):
            for name in sorted(names):
                path = os.path.relpath(os.path.join(at, name), root).replace(os.sep, "/")
                if not name.endswith((".cpp", ".h", ".c", ".mm", ".inl")) or path == HELPER:
                    continue
                with open(os.path.join(root, path), encoding="utf-8", errors="replace") as f:
                    for line, to in reads(f.read()):
                        if (path, to) in given:
                            used.add((path, to))
                        else:
                            bad.append("%s:%d reads a file straight into memory it was given: `%s`" % (path, line, to))
    return bad, sorted(set(given) - used)


def main():
    if set(sys.argv[1:]) - {"--rule"}:
        sys.exit(__doc__)
    bad, old = rule()
    for b in bad:
        print("FAIL " + b)
    if bad:
        print("     Guest RAM can be write protected and the system does not write there: use ps2_guest_read::file / stream / into\n"
              "     (%s), or say in GIVEN of tools/guest_read_check.py why no guest RAM comes there." % HELPER)
    for path, to in old:
        print("FAIL GIVEN of tools/guest_read_check.py names %s `%s`, which is gone: take the line out" % (path, to))
    if not bad and not old:
        print("ok   the rule: no read straight into memory that may be the game's (%d known, with reasons)" % len(GIVEN))
    failed = bool(bad or old)
    if "--rule" not in sys.argv:
        arm = platform.machine().lower() in ("arm64", "aarch64")
        includes = (["tests/guest_read/arm"] if arm else []) + [RUNTIME + "/include", RUNTIME + "/host_include", IOP + "/include"]
        lib = RUNTIME + "/src/lib/"
        exe = headless.build_test("guest_read_check", ["tests/guest_read/guest_read_check.cpp", "src/game/sa_pardraw_mem.cpp", lib + "ps2_vfs.cpp", lib + "ps2_rom_device.cpp",
                                                       lib + "ps2_disc_image.cpp", IOP + "/src/ps2_path.cpp"],
                                  deps=["src/game/sa_pardraw_mem.h", HELPER, RUNTIME + "/include/runtime/ps2_vfs.h"], flags=("-std=c++20",) + headless.FLAGS[1:] + (("-DUSE_SSE2NEON",) if arm else ("-msse4.1",)), includes=includes)
        work = tempfile.mkdtemp(prefix="guest_read_")
        try:
            failed |= subprocess.call([exe, work]) != 0
        finally:
            shutil.rmtree(work, ignore_errors=True)
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
