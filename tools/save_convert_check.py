#!/usr/bin/env python3
"""launcher/model/save_convert.cpp: the save recognition, the checksum and the refusals, on made-up saves (no game data).

    python3 tools/save_convert_check.py [--pc REAL_PC_SAVE.b] [--ps2 REAL_PS2_SAVE.b]

With --pc / --ps2 (your own files, read only) it also checks that a real save is recognised, its checksum verifies, and that
the converter refuses it with a reason instead of writing a save the game would misread. Exits non-zero on a difference.
"""
import json
import os
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SIZE = 202752
failures = []
checks = 0


def check(cond, what):
    global checks
    checks += 1
    if not cond:
        failures.append(what)
        print("FAIL:", what)


def make_test_save(version, title, tags=28):
    b = bytearray(SIZE)
    b[0:5] = b"BLOCK"
    b[5:9] = struct.pack("<I", version)
    b[9:9 + len(title)] = title.encode()
    pos = 400
    for _ in range(tags - 1):  # the other tags, apart from the first; block 1 starts with a global space size
        b[pos:pos + 5] = b"BLOCK"
        pos += 300
    b[405:409] = struct.pack("<I", 43808)
    b[-4:] = struct.pack("<I", sum(b[:-4]) & 0xFFFFFFFF)
    return bytes(b)


def run(exe, *args):
    p = subprocess.run([exe, *args], capture_output=True, text=True)
    return p.returncode, json.loads(p.stdout.strip().splitlines()[-1])


def main(argv):
    exe = headless.build_test("save_convert_check", ["tests/save_convert/save_convert_cli.cpp", "launcher/model/save_convert.cpp"], "save_convert_cli",
                              includes=("launcher",), deps=("launcher/model/save_convert.h",), flags=("-std=c++17", "-O1", "-Wall", "-Wextra"),
                              label="save-convert")
    with tempfile.TemporaryDirectory() as tmp:
        def put(name, data):
            p = os.path.join(tmp, name)
            open(p, "wb").write(data)
            return p

        pc = put("pc.b", make_test_save(0x35DA8175, "End Of The Line"))
        ps2 = put("ps2.b", make_test_save(0x641DDC4C, "Into the Country"))
        other = put("other.b", make_test_save(0x12345678, "x"))
        short = put("short.b", b"BLOCK" + bytes(100))
        bad = bytearray(make_test_save(0x35DA8175, "bad"))
        bad[1000] ^= 0x55
        badp = put("bad.b", bytes(bad))
        few = put("few.b", make_test_save(0x35DA8175, "few", tags=5))

        rc, j = run(exe, "inspect", pc)
        check(j["kind"] == 2 and j["checksumOk"] == 1 and j["blocks"] == 28 and j["title"] == "End Of The Line" and j["globalSpace"] == 43808, "PC save recognised")
        rc, j = run(exe, "inspect", ps2)
        check(j["kind"] == 1 and j["checksumOk"] == 1, "PS2 save recognised")
        check(run(exe, "inspect", other)[1]["kind"] == 3, "other version word is 'other'")
        check(run(exe, "inspect", short)[1]["kind"] == 0, "wrong size is not a save")
        check(run(exe, "inspect", badp)[1]["checksumOk"] == 0, "a flipped byte breaks the checksum")
        for cmd, good, wrong in (("pc2ps2", pc, ps2), ("ps22pc", ps2, pc)):
            rc, j = run(exe, cmd, good)
            check(rc == 1 and j["ok"] == 0 and j["out"] == 0 and j["dropped"] >= 1 and "wrong story state" in j["message"], cmd + " refuses with a reason and writes nothing")
            check(run(exe, cmd, wrong)[1]["ok"] == 0, cmd + " refuses the other kind")
            check(run(exe, cmd, other)[1]["ok"] == 0 and run(exe, cmd, short)[1]["ok"] == 0, cmd + " refuses other versions and non-saves")
        check("damaged" in run(exe, "pc2ps2", badp)[1]["message"], "a damaged PC save is called damaged")
        check("damaged" in run(exe, "pc2ps2", few)[1]["message"], "a save with too few blocks is called damaged")
        for flag, cmd, kind in (("--pc", "pc2ps2", 2), ("--ps2", "ps22pc", 1)):
            if flag in argv:
                real = argv[argv.index(flag) + 1]
                rc, j = run(exe, "inspect", real)
                check(j["kind"] == kind and j["checksumOk"] == 1 and j["blocks"] >= 28, "real %s save recognised: %s" % (flag, j["title"]))
                rc, j = run(exe, cmd, real)
                check(rc == 1 and j["out"] == 0 and j["dropped"] >= 1, "real save is refused with a reason")
    print("%d checks, %d failed" % (checks, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
