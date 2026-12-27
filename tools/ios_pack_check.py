#!/usr/bin/env python3
"""Checks of tools/ios_pack.py (docs/IOS.md "The game pack").

    python3 tools/ios_pack_check.py          putting a made-up pack into a made-up .ipa: what goes in, what is refused (any computer)
    python3 tools/ios_pack_check.py --sdk    a Mac with Xcode: the headers in ios_pack_sdk/ against the real SDK - every constant, the
                                             size of every type, and the layout of every class the pack shares with the app. After a
                                             change of those headers or of the compiler"""
import contextlib
import io
import json
import os
import plistlib
import re
import struct
import subprocess
import sys
import tempfile
import zipfile
from unittest import mock

import ios_pack

BAD = []


def check(what, ok, more=""):
    print("%s %s%s" % ("ok  " if ok else "FAIL", what, "" if ok or not more else ": %s" % (more,)))
    if not ok:
        BAD.append(what)


def fake_library(game="lcs", abi=1, headers="0123456789abcdef", platform=2, layout="", extra=b"", min_os="16.0"):
    name = ios_pack.framework_install_name(game).encode() + b"\0"
    name += b"\0" * (-len(name) % 8)
    major, minor, patch = ios_pack.ios_version_tuple(min_os)
    packed_min = (major << 16) | (minor << 8) | patch
    commands = struct.pack("<6I", 0xD, 24 + len(name), 24, 0, 0, 0) + name + struct.pack(
        "<6I", 0x32, 24, platform, packed_min, packed_min, 0)
    header = struct.pack("<8I", 0xFEEDFACF, 0x0100000C, 0, 6, 2, len(commands), 0, 0)
    return header + commands + b"recomp-game-pack format=1 abi=%d headers=%s game=%s%s\0" % (
        abi, headers.encode(), game.encode(), b" layout=" + layout.encode() if layout else b"") + extra


def insertion(folder):
    def pack(file, **kw):
        library = os.path.join(folder, "librecomp_game_%s.dylib" % kw.get("game", "lcs"))
        with open(library, "wb") as f:
            f.write(fake_library(**kw))
        ios_pack.write_ios_pack(library, os.path.join(folder, file), kw.get("min_os", "16.0"))
        return os.path.join(folder, file)

    def shell(file, takes=True, **more):
        path, app = os.path.join(folder, file), "Payload/Some App.app/"
        info = {"CFBundleDisplayName": "Some App", "CFBundleExecutable": "SomeApp", "MinimumOSVersion": "16.0"}
        if takes:
            info["RecompGamePack"] = {"format": 1, "container": "framework-v1", "abi": 1, "headers": "0123456789abcdef", "games": ["vcs", "lcs"], **more}
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr(app + "Info.plist", plistlib.dumps(info, fmt=plistlib.FMT_BINARY))
            run = zipfile.ZipInfo(app + "SomeApp")
            run.create_system, run.external_attr = 3, 0o100755 << 16
            executable = bytearray(fake_library())
            struct.pack_into("<I", executable, 12, 2)  # MH_EXECUTE
            z.writestr(run, executable)
            z.writestr(app + "picture \u00fc.png", b"picture")
            z.writestr(app + "_CodeSignature/CodeResources", b"old signature")
        return path

    def refused(what, words, *packs, into=None):
        out = os.path.join(folder, "refused.ipa")
        try:
            quiet(ios_pack.insert, into or app, packs, out)
        except ios_pack.PackError as e:
            check(what, words in str(e) and not os.path.exists(out), e)
        else:
            check(what, False, "it went in")

    def quiet(f, *args):
        with contextlib.redirect_stdout(io.StringIO()) as said:
            f(*args)
        return said.getvalue()

    app = shell("shell.ipa")
    with open(app, "rb") as f:
        before = f.read()
    lcs = pack("lcs.iospack")
    first = os.path.join(folder, "one.ipa")
    quiet(ios_pack.insert, app, [lcs], first)
    with zipfile.ZipFile(app) as a, zipfile.ZipFile(first) as b:
        target = "Payload/Some App.app/Frameworks/RecompGame_lcs.framework/RecompGame_lcs"
        plist = plistlib.loads(b.read(target.rsplit("/", 1)[0] + "/Info.plist"))
        check("framework metadata identifies the executable", plist["CFBundleExecutable"] == "RecompGame_lcs"
              and plist["CFBundlePackageType"] == "FMWK")
        binary_mode = b.getinfo(target)
        plist_mode = b.getinfo(target.rsplit("/", 1)[0] + "/Info.plist")
        check("framework files have Unix executable and plist modes",
              binary_mode.create_system == plist_mode.create_system == 3
              and binary_mode.external_attr >> 16 == 0o100755 and plist_mode.external_attr >> 16 == 0o100644)
        kept = [i for i in a.infolist() if "_CodeSignature" not in i.filename]
        check("the pack's library is in Frameworks/, and nothing else is new", sorted(b.namelist()) == sorted([i.filename for i in kept] + [target, target.rsplit("/", 1)[0] + "/Info.plist"]),
              b.namelist())
        check("the library is whole and may be run", b.read(target) == fake_library() and b.getinfo(target).external_attr >> 16 == 0o100755)
        check("the app's own files are the same, with their rights", all(
            a.read(i) == b.read(i.filename) and i.external_attr == b.getinfo(i.filename).external_attr for i in kept))
    with open(app, "rb") as f:
        check("the shell app did not change", f.read() == before)
    name = "Payload/Some App.app/Info.plist"
    higher = os.path.join(folder, "higher.ipa")
    quiet(ios_pack.insert, app, [pack("higher.iospack", min_os="17.1")], higher)
    with zipfile.ZipFile(higher) as z, zipfile.ZipFile(app) as original:
        check("a higher pack minimum raises only the composed app minimum",
              plistlib.loads(z.read(name))["MinimumOSVersion"] == "17.1"
              and plistlib.loads(original.read(name))["MinimumOSVersion"] == "16.0"
              and z.getinfo(name).create_system == 3 and z.getinfo(name).external_attr >> 16 == 0o100644)
    equivalent = os.path.join(folder, "equivalent.ipa")
    quiet(ios_pack.insert, app, [pack("equivalent.iospack", min_os="16")], equivalent)
    with zipfile.ZipFile(equivalent) as z, zipfile.ZipFile(app) as original:
        check("equivalent minimum versions leave the app plist unchanged", z.read(name) == original.read(name))
    two = os.path.join(folder, "two.ipa")
    quiet(ios_pack.insert, first, [pack("lcs2.iospack", extra=b"new"), pack("vcs.iospack", game="vcs")], two)
    shown = ios_pack.file_contents(two)
    with zipfile.ZipFile(two) as z:
        check("a second pack goes in beside it, a new one replaces the old", len(shown["packs"]) == 2 and
              z.read(target) == fake_library(extra=b"new") and z.namelist().count(target) == 1, shown)
    check("other headers with the same interface: in, with a note", "note" in quiet(
        ios_pack.insert, app, [pack("h.iospack", headers="fedcba9876543210")], os.path.join(folder, "h.ipa")))
    refused("another interface is refused", "another version", pack("abi.iospack", abi=2))
    refused("a game the app does not run is refused", "does not run", pack("other.iospack", game="other"))
    refused("a library for the Simulator is refused", "not for an iPhone", pack("sim.iospack", platform=7))
    refused("the same game twice is refused", "same game", lcs, pack("again.iospack"))
    refused("an app that takes no packs is refused", "does not support", lcs, into=shell("plain.ipa", takes=False))
    tables, placed = shell("tables.ipa", layout="00112233445566aa"), pack("placed.iospack", layout="00112233445566aa")
    quiet(ios_pack.insert, tables, [placed], os.path.join(folder, "placed.ipa"))
    refused("tables in other places are refused", "other places", pack("moved.iospack", layout="00112233445566bb"), into=tables)
    refused("a pack that does not name its tables' places is refused where the app does", "other places", lcs, into=tables)
    try:
        quiet(ios_pack.insert, app, [lcs], first)
    except ios_pack.PackError:
        check("existing output is preserved", os.path.isfile(first))
    else:
        check("existing output is preserved", False)
    quiet(ios_pack.insert, app, [lcs], first, True)
    refused("older shells are refused", "framework game packs", lcs, into=shell("old.ipa", container="dylib-v0"))
    # The launcher uses an isolated Python interpreter and consumes structured events.
    cli_out = os.path.join(folder, "cli.ipa")
    cli = subprocess.run([sys.executable, "-I", "-X", "utf8", os.path.join(ios_pack.ROOT, "tools", "ios.py"),
                          "insert", "--shell", app, "--pack", lcs, "--pack", pack("cli-vcs.iospack", game="vcs"),
                          "--out", cli_out, "--progress", "json"], capture_output=True, text=True)
    events = [json.loads(line[4:]) for line in cli.stdout.splitlines() if line.startswith("@sa ")]
    check("isolated launcher CLI inserts multiple packs without a disc", cli.returncode == 0 and os.path.isfile(cli_out)
          and any(e.get("result") == "ok" and e.get("path") == cli_out.replace(os.sep, "/") for e in events)
          and any(e.get("stage") == "validate" for e in events)
          and any(e.get("stage") == "ipa" for e in events), cli.stderr or events)
    # Exercise the disc/freshness decision without a game disc or a converter.
    import ios as ios_tool
    ios_tool.use_game("sa")
    fake_disc = os.path.join(folder, "selected.iso")
    with open(fake_disc, "wb") as f:
        f.write(b"synthetic placeholder")
    valid = subprocess.CompletedProcess([], 0, json.dumps({"ok": True, "game": "sa", "sha1": "supported"}), "")
    invalid = subprocess.CompletedProcess([], 1, json.dumps({"ok": False, "message": "wrong executable"}), "")
    current = subprocess.CompletedProcess([], 0, "current", "")
    stale = subprocess.CompletedProcess([], 1, "stale", "")
    with mock.patch.object(ios_tool.subprocess, "run", side_effect=[valid, current]) as run:
        quiet(ios_tool.refresh_disc_code, "sa", fake_disc)
        check("a validated disc reuses current generated code", run.call_count == 2
              and "check" in run.call_args_list[0].args[0] and "--check" in run.call_args_list[1].args[0])
    with mock.patch.object(ios_tool.subprocess, "run", side_effect=[invalid]) as run:
        try:
            with contextlib.redirect_stderr(io.StringIO()):
                quiet(ios_tool.refresh_disc_code, "sa", fake_disc)
        except SystemExit:
            check("an invalid selected disc is rejected before checking freshness", run.call_count == 1)
        else:
            check("an invalid selected disc is rejected before checking freshness", False)
    with mock.patch.object(ios_tool.subprocess, "run", side_effect=[valid, stale, current]) as run:
        quiet(ios_tool.refresh_disc_code, "sa", fake_disc)
        check("a validated disc recompiles stale generated code", run.call_count == 3
              and fake_disc in run.call_args_list[2].args[0])
    damaged = os.path.join(folder, "damaged.iospack")
    with zipfile.ZipFile(lcs) as a, zipfile.ZipFile(damaged, "w") as b:
        b.writestr("pack.json", a.read("pack.json"))
        b.writestr("librecomp_game_lcs.dylib", fake_library() + b"x")
    refused("a damaged pack is refused", "damaged", damaged)
    with open(damaged, "wb") as f:
        f.write(b"no zip")
    refused("a file that is no pack is refused", "not a game pack", damaged)


def sdk(folder):
    sdk_path = subprocess.check_output(["xcrun", "--sdk", "iphoneos", "--show-sdk-path"], text=True).strip()
    llvm = ios_pack.llvm_root()
    own = ios_pack.compile_flags({}, llvm, folder)
    real, i = [], 0
    while i < len(own):
        if own[i] == "-isystem":
            i += 2
            continue
        real += [own[i]] if own[i] not in ("--no-default-config", "-nostdinc", "-nostdinc++") else []
        i += 1
    builds = {"own": [os.path.join(llvm, "bin", "clang++")] + own, "sdk": ["xcrun", "clang++"] + real + ["-isysroot", sdk_path]}

    def both(name, text, extra):
        path, out = os.path.join(folder, name), {}
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        for k, cmd in builds.items():
            r = subprocess.run(cmd + extra + [path, "-o", "-"], capture_output=True, text=True)
            if r.returncode:
                raise SystemExit("%s: %s" % (k, r.stderr[-2000:]))
            out[k] = r.stdout
        return out["own"], out["sdk"]

    include = os.path.join(ios_pack.SDK, "include")
    headers = sorted(os.path.relpath(os.path.join(d, f), include).replace(os.sep, "/") for d, _, files in os.walk(include) for f in files)
    texts = {h: open(os.path.join(include, h), encoding="utf-8").read() for h in headers}
    skip = r"_PACK|__DARWIN_C_LEVEL|.*_INITIALIZER$|PTHREAD_ONCE_INIT|errno|std(in|out|err)$|PRI|SCN|HUGE_VAL|INFINITY|NAN$|M_|math_errhandling|MB_CUR_MAX|FE_DFL"
    names = sorted({n for t in texts.values() for n in re.findall(r"^#define (\w+) ", t, re.M) if not re.match(skip, n)})
    types = sorted({n for h, t in texts.items() for n in re.findall(r"^typedef .*?(\w+);$", t, re.M)} - {"FILE", "__uint8_t"})
    source = "".join("#include <%s>\n" % h for h in headers if not h.startswith("_"))
    source += "".join("extern \"C\" { extern const long long c_%s; const long long c_%s = (long long)(%s); }\n" % (n, n, n) for n in names)
    source += "".join("extern \"C\" { extern const long long s_%s; const long long s_%s = sizeof(%s) * 100 + alignof(%s); }\n" % (
        t, t, t, t) for t in types)
    values = [dict(re.findall(r"^@([cs]_\w+) = .*constant i64 (-?\d+)", text, re.M)) for text in both("constants.cpp", source, ["-S", "-emit-llvm"])]
    wrong = ["%s %s, SDK %s" % (n, v, values[1].get(n)) for n, v in values[0].items() if values[1].get(n) != v]
    check("%d constants and %d types are the SDK's" % (len(names), len(types)), not wrong and len(values[0]) == len(names) + len(types), wrong)

    source = "".join('#include "%s"\n' % h for h in ("ps2_runtime_macros.h", "ps2_runtime.h", "ps2_syscalls.h", "ps2_stubs.h",
                                                      "runtime/ps2_vu1.h", "runtime/ps2_vu1_compiled.h"))
    source += "int a = sizeof(PS2Runtime) + sizeof(PS2Memory) + sizeof(R5900Context) + sizeof(VU1Interpreter);\n"
    layouts = []
    for text in both("layouts.cpp", source, ["-Xclang", "-fdump-record-layouts-complete", "-fsyntax-only"]):
        found = {}
        for block in text.split("*** Dumping AST Record Layout")[1:]:
            lines = [x for x in block.splitlines() if "|" in x]
            # the class: its size, and where its own members (one step in) are
            found[lines[0].split("|", 1)[1].strip()] = (lines[-1].strip(), [
                (x.split("|")[0].strip(), x.split()[-1]) for x in lines if re.match(r"\s*[\d:-]+ \|   \S.*\bm_\w+$", x)])
        layouts.append(found)
    common = set(layouts[0]) & set(layouts[1])
    wrong = sorted(n for n in common if layouts[0][n] != layouts[1][n])
    ours = [n for n in common if re.search(r"PS2Runtime$|PS2Memory$|R5900Context$|VU1Interpreter$", n)]
    check("%d classes have the same layout in both, PS2Runtime (%d members) among them" % (
        len(common), max([len(layouts[0][n][1]) for n in ours] or [0])), len(ours) >= 4 and not wrong, wrong[:10])


def main():
    with tempfile.TemporaryDirectory() as folder:
        (sdk if "--sdk" in sys.argv[1:] else insertion)(folder)
    print("%s: %s" % (os.path.basename(__file__), "%d FAILED" % len(BAD) if BAD else "all right"))
    return 1 if BAD else 0


if __name__ == "__main__":
    sys.exit(main())
