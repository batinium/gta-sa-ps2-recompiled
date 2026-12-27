#!/usr/bin/env python3
"""The iOS game pack and the .ipa files around it (docs/IOS.md "The game pack"): only Python, no Xcode, so other tools can import it.

    python3 tools/ios_ipa.py check FILE.ipa|FOLDER.app    exit 0 when no game code and nothing personal is inside (a shell that may be
                                                          given to others), 1 with the reasons when there is

write_ios_pack / read_ios_pack   the .iospack: pack.json and one game's library
shell_problems           what makes an app not a shell: game code, a disc's files, a signature or profile, this computer's folder names
write_ipa                an app folder as an unsigned .ipa
"""
import hashlib
import json
import os
import plistlib
import re
import struct
import sys
import tempfile
import time
import zipfile

PACK_FORMAT = 1
PACK_SUFFIX = ".iospack"
PACK_CONTAINER = "framework-v1"
STAMP = re.compile(rb"recomp-game-pack format=(\d+) abi=(\d+) headers=([0-9a-f]+) game=([a-z0-9]+)(?: layout=([0-9a-f]+))?\0")
MACHO_ARM64 = b"\xcf\xfa\xed\xfe\x0c\x00\x00\x01"  # 64-bit little-endian Mach-O, arm64
# the recompiler's names (fn_001234a0_0x1234a0, inside the C++ symbol); a stripped library keeps none, its stamp and table name stay
GENERATED_NAME = re.compile(rb"(?:FUN|fn|sub|entry)_[0-9a-fA-F]{6,8}_0x[0-9a-fA-F]{5,8}")
TABLE_NAME = b"_g_ps2RecompiledFunctionTableSlotCount\0"
DISC_FILES = re.compile(r"(\.(iso|bin|img|irx|elf|dat|sapack|bullypack|iospack|ps2|vag|pss)$)|(^s[lc][ueka][sm]_\d{3}\.\d{2}$)", re.I)


MEMORY = "com.apple.developer.kernel.increased-memory-limit"  # the right the app's program asks for in its own signature


class PackError(Exception):
    """Said to the player as it is."""


def library_name(game):
    return "librecomp_game_%s.dylib" % game


def framework_name(game):
    """The executable and bundle basename of a game's iOS framework."""
    if not re.fullmatch(r"[a-z][a-z0-9]*", game):
        raise PackError("Invalid game id in the pack.")
    return "RecompGame_" + game


def framework_install_name(game):
    name = framework_name(game)
    return "@rpath/%s.framework/%s" % (name, name)


def framework_info(game, min_os, simulator=False):
    name = framework_name(game)
    return {"CFBundleIdentifier": "org.recomp.game-" + game, "CFBundleName": name,
            "CFBundleExecutable": name, "CFBundlePackageType": "FMWK",
            "CFBundleVersion": "1", "CFBundleShortVersionString": "1.0",
            "CFBundleSupportedPlatforms": ["iPhoneSimulator" if simulator else "iPhoneOS"], "MinimumOSVersion": min_os}


def write_framework(folder, game, data, min_os, simulator=False):
    """Write an unsigned framework around the library. Sign the framework before the app."""
    name = framework_name(game)
    target = os.path.join(folder, name + ".framework")
    os.makedirs(target, exist_ok=True)
    binary = os.path.join(target, name)
    with open(binary, "wb") as f:
        f.write(data)
    os.chmod(binary, 0o755)
    with open(os.path.join(target, "Info.plist"), "wb") as f:
        plistlib.dump(framework_info(game, min_os, simulator), f)
    return target


def pack_stamp(data):
    """{"format", "abi", "headers", "game"} of a pack library's bytes, and "layout" for a game that has one (where the recompiler put the
    game's tables: the app is compiled with the same numbers); PackError without a stamp."""
    m = STAMP.search(data)
    if not m or data[:8] != MACHO_ARM64:
        raise PackError("this is not a game pack library for iPhone / iPad (arm64)")
    stamp = {"format": int(m[1]), "abi": int(m[2]), "headers": m[3].decode(), "game": m[4].decode()}
    return dict(stamp, layout=m[5].decode()) if m[5] else stamp


def unused_output(path):
    """Choose a new name for a default output without replacing a previous file."""
    stem, ext = os.path.splitext(path)
    candidate, n = path, 2
    while os.path.exists(candidate):
        candidate = "%s-%d%s" % (stem, n, ext)
        n += 1
    return candidate


def publish_staged(tmp, out, overwrite=False):
    """Publish a completed file, reserving a new destination unless replacement was requested."""
    reserved = False
    try:
        if not overwrite:
            try:
                fd = os.open(out, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
                os.close(fd)
                reserved = True
            except FileExistsError:
                raise PackError("The output already exists. Choose another name or explicitly allow replacement.")
        os.replace(tmp, out)
        reserved = False
    finally:
        if reserved and os.path.exists(out):
            os.remove(out)


def write_ios_pack(library, out, min_os, overwrite=False):
    """The .iospack of a built library; pack.json's content."""
    if os.path.exists(out) and os.path.samefile(library, out):
        raise PackError("Choose another output name: the library stays as it is.")
    with open(library, "rb") as f:
        data = f.read()
    stamp = pack_stamp(data)
    info = dict(stamp, container=PACK_CONTAINER, platform="ios", arch="arm64", min_os=min_os, library=library_name(stamp["game"]), size=len(data),
                sha256=hashlib.sha256(data).hexdigest(), made=int(time.time()))
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix=".iospack-", suffix=".part", dir=os.path.dirname(os.path.abspath(out)))
    os.close(fd)
    try:
        with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            z.writestr("pack.json", json.dumps(info, indent=1))
            z.writestr(info["library"], data)
        publish_staged(tmp, out, overwrite)
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)
    return info


def read_ios_pack(path):
    """(pack.json, the library's bytes) of a .iospack, checked against itself."""
    try:
        with zipfile.ZipFile(path) as z:
            info = json.loads(z.read("pack.json"))
            if not isinstance(info, dict) or info.get("container") != PACK_CONTAINER:
                raise PackError("%s uses an older pack format. Rebuild it with this version." % os.path.basename(path))
            game = info.get("game")
            if not isinstance(game, str):
                raise PackError("Invalid game id in the pack.")
            framework_name(game)
            name = library_name(game)
            if info.get("library") != name or info.get("platform") != "ios" or info.get("arch") != "arm64":
                raise PackError("%s is not an iPhone / iPad game pack." % os.path.basename(path))
            if sorted(z.namelist()) != sorted(["pack.json", name]):
                raise PackError("%s contains unexpected files." % os.path.basename(path))
            if z.getinfo(name).file_size != info.get("size"):
                raise PackError("%s is damaged: make it or copy it again" % os.path.basename(path))
            data = z.read(name)
    except (OSError, KeyError, ValueError, zipfile.BadZipFile) as e:
        raise PackError("%s is not a game pack: %s" % (os.path.basename(path), e))
    if info.get("size") != len(data) or info.get("sha256") != hashlib.sha256(data).hexdigest():
        raise PackError("%s is damaged: make it or copy it again" % os.path.basename(path))
    if any(info.get(k) != v for k, v in pack_stamp(data).items()):
        raise PackError("%s says something else than the library in it" % os.path.basename(path))
    return info, data


def app_files(app):
    """(name inside the app, bytes) of every file of an .app folder or an .ipa."""
    if os.path.isdir(app):
        for folder, _, names in os.walk(app):
            for name in sorted(names):
                path = os.path.join(folder, name)
                with open(path, "rb") as f:
                    yield os.path.relpath(path, app).replace(os.sep, "/"), f.read()
        return
    with zipfile.ZipFile(app) as z:
        for name in z.namelist():
            if not name.endswith("/"):
                yield re.sub(r"^Payload/[^/]+\.app/", "", name), z.read(name)


def program_signature(data):
    """(the entitlements in a program's own signature, whether an identity signed it); (None, False) without a signature."""
    at, count = 32, struct.unpack_from("<I", data, 16)[0]
    for _ in range(count):
        cmd, size = struct.unpack_from("<2I", data, at)
        if cmd == 0x1D:  # LC_CODE_SIGNATURE: an offset in the file; what stands there is big-endian
            start = struct.unpack_from("<I", data, at + 8)[0]
            magic, _, blobs = struct.unpack_from(">3I", data, start)
            if magic != 0xFADE0CC0:
                return None, False
            entitlements, identity = {}, False
            for i in range(blobs):
                kind, offset = struct.unpack_from(">2I", data, start + 12 + 8 * i)
                length = struct.unpack_from(">I", data, start + offset + 4)[0]
                if kind == 5:
                    entitlements = plistlib.loads(data[start + offset + 8:start + offset + length])
                identity |= kind == 0x10000 and length > 8  # a certificate's signature; an ad-hoc one has none
            return entitlements, identity
        at += size
    return None, False


def shell_problems(app):
    """Why `app` (an .app folder or an .ipa) must not be given to others; [] for a clean shell."""
    problems, programs = [], 0
    home = os.path.expanduser("~").encode()
    for name, data in app_files(app):
        macho = data[:4] in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")
        programs += macho
        if name.startswith("Frameworks/") or (macho and "/" in name):
            problems.append("%s: a library; a shell has none" % name)
        if "/" not in name and data[:8] == MACHO_ARM64:
            entitlements, identity = program_signature(data)
            if identity:
                problems.append("%s: signed by somebody" % name)
            if entitlements != {MEMORY: True}:
                problems.append("%s: its own signature must ask for more memory (%s) and nothing else" % (name, MEMORY))
        if STAMP.search(data):
            problems.append("%s: a game pack's stamp" % name)
        if macho and (GENERATED_NAME.search(data) or TABLE_NAME in data):
            problems.append("%s: recompiled game code" % name)
        if DISC_FILES.search(os.path.basename(name)):
            problems.append("%s: a disc's or a pack's file" % name)
        if name == "embedded.mobileprovision" or name.startswith("_CodeSignature/"):
            problems.append("%s: somebody's signature" % name)
        if len(home) > 5 and home + b"/" in data:
            problems.append("%s: this computer's folder names" % name)
    if programs != 1:
        problems.append("%d programs in it, not one" % programs)
    return problems


def write_ipa(app, out):
    """The .app folder as an unsigned .ipa: a zip with Payload/<name>.app; the executables keep their mode."""
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    root = "Payload/" + os.path.basename(app.rstrip("/")) + "/"
    with zipfile.ZipFile(out + ".part", "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for name, data in app_files(app):
            info = zipfile.ZipInfo(root + name, time.localtime()[:6])
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3  # Unix: the mode below counts
            info.external_attr = (0o100755 if data[:4] == b"\xcf\xfa\xed\xfe" else 0o100644) << 16
            z.writestr(info, data)
    os.replace(out + ".part", out)
    return os.path.getsize(out)


def main(argv):
    if len(argv) != 2 or argv[0] != "check":
        sys.exit(__doc__)
    problems = shell_problems(argv[1])
    for p in problems[:40]:
        print("NOT A SHELL  " + p)
    print("ios_ipa: %s: %s" % (os.path.basename(argv[1].rstrip("/")), "%d problem(s)" % len(problems) if problems else "no game code, nothing personal"))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
