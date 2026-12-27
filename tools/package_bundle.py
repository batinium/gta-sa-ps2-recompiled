#!/usr/bin/env python3
"""The download for one system with what its first setup would fetch: the committed source plus `bundled/`.

    python3 tools/package_bundle.py macos|linux|windows [--ref HEAD] [--out DIR] [--cache DIR] [--leave-out ID ...]
    python3 tools/package_bundle.py lock [--cache DIR]      write tools/bundled_lock.json again (after a pin changed)
    python3 tools/package_bundle.py list                    what each package carries, what it does not and why

Writes <name>-<VERSION>-<System>.zip (the names are in tools/games/<game>.json) into DIR (build/bundle-dist): the committed source
and, in bundled/, one .tar.xz per build tool and library. tools/bundled.py reads them on the player's computer. The Windows package
(package_recomplauncher.py makes it with this) has the libraries, pinned Windows tool archives and, as python/, python.org's embeddable CPython, unchanged: a PC
needs neither Python nor Git. A package holds one game: run it in the game's public repository. docs/RELEASING.md "What the packages carry" is the guide.

Everything comes from where the build itself downloads it, at the same pins, and is checked: the tools against the SHA-256 in
tools/toolchain.py, every item against the hash of its contents in tools/bundled_lock.json. The cache (build/bundle-cache) keeps
the downloads. Parts the build never uses are left out (DROP below: documentation, test data, window programs); no
file is changed, and each item keeps its licence text. Nothing is uploaded.
"""
import argparse
import io
import json
import lzma
import os
import re
import shutil
import sys
import tarfile
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bundled  # noqa: E402
import deps  # noqa: E402
import filehash  # noqa: E402
import freshness  # noqa: E402
import games  # noqa: E402
import package_recomplauncher  # noqa: E402
import package_source  # noqa: E402
import toolchain as tc  # noqa: E402

EPOCH = 1577836800  # 2020-01-01: the same input gives the same archive
SYSTEMS = ("macos", "linux", "windows")
# python.org's embeddable CPython for Windows, put into the package as python/ (recomplauncher.cmd, start-windows.bat and the
# launcher look there first). Take the newest version of a line that still gets installers, not only source (3.14: until
# October 2027); the SHA-256 is python.org's own, in <address>.spdx.json. Then run `lock`.
PYTHON_WINDOWS = {"version": "3.14.11", "url": "https://www.python.org/ftp/python/3.14.11/python-3.14.11-embed-amd64.zip",
                  "sha256": "52b9775fe08eb7344068fb2ea161482cd78fdccbbe921603271cd60aaaec5964"}
PYTHON_LICENCE = "LICENSE.txt"

CMAKE_DROP = (r"^(CMake\.app/Contents/)?(doc/cmake[^/]*/(html/|CMake\.qch)|man|Frameworks|PlugIns|MacOS|_CodeSignature|share/(aclocal|bash-completion|emacs|vim)|"
              r"share/cmake-[0-9.]+/Help|Resources/CMakeSetup|bin/(cmake-gui|ccmake|cpack|ctest)$)|/Modules/.*\.rst$")
# Never used by the build: tests, examples, documentation pages, generators. libdwarf (LGPL) stays whole.
DROP = {
    "SDL3": r"^(test|examples|docs|VisualC|VisualC-GDK)/",
    "elfio": r"^(tests|examples|doc)/",
    "fmt": r"^(test|doc)/",
    "glslang": r"^(Test|gtests|kokoro|ndk_test)/",
    "imgui": r"^(examples|docs)/",
    "libchdr": r"^(\.github|cmake|contrib|docs|tests)/",
    "rabbitizer": r"^(tests|docs|rust)/",
    "rcheevos": r"^test/",
    "spirv_cross": r"^(reference|shaders[^/]*|tests-other|samples)/",
    "toml11": r"^(tests|examples|docs)/",
    "volk": r"^test/",
    "VulkanHeaders": r"^(registry|tests)/",
    "VulkanMemoryAllocator": r"^(docs|bin|media)/",
    "zlib": r"^(doc|examples|amiga|msdos|nintendods|old|os400|qnx|watcom)/|^contrib/(?!crc32vx)",
}
LICENCES = {"SDL3": "LICENSE.txt", "elfio": "LICENSE.txt", "fmt": "LICENSE", "glslang": "LICENSE.txt", "imgui": "LICENSE.txt",
            "libchdr": "LICENSE.txt", "libdwarf": "COPYING", "nlohmann_json": "LICENSE.MIT", "rabbitizer": "LICENSE", "rcheevos": "LICENSE",
            "spirv_cross": "LICENSE", "sse2neon": "LICENSE", "toml11": "LICENSE", "volk": "LICENSE.md",
            "VulkanHeaders": "LICENSE.md", "VulkanMemoryAllocator": "LICENSE.txt", "zlib": "LICENSE"}

# (what, why) that stays a download
NOT_BUNDLED = {
    "macos": [("Apple's Command Line Tools", "Apple's licence: from Apple only")],
    "linux": [("compiler and development packages", "from the distribution; the AppImage carries its own")],
    "windows": [("NVIDIA Streamline (DLSS, optional)", "NVIDIA's licence: the player accepts it and downloads it")],
}
NOT_BUNDLED["all"] = [("Android SDK, JDK, Gradle (phone pack from a computer, optional)",
                       "about 1.3 GB, and Google's SDK licence does not allow passing it on")]


def tool_items(system):
    """The build tools of a system's package, as lock items without their hash. The ids are launcher/data/offline_manifest.json's:
    the Manual setup page finds bundled/<id>.tar.xz by them."""
    if system == "windows":
        return []
    cm, ni = tc.CMAKE_DOWNLOADS, tc.NINJA_DOWNLOADS
    key = {"linux": "linux-x86_64"}.get(system, system)
    out = [dict(id="cmake-" + key, name="CMake", pin=cm[key], drop=CMAKE_DROP,
                licence=("CMake.app/Contents/" if system == "macos" else "") + "doc/cmake/LICENSE.rst"),
           dict(id="ninja-" + key, name="Ninja", pin=ni[key], drop=None, licence="LICENSE")]
    return out


def library_items(system):
    return [dict(d, id="lib-" + d["name"].lower(), licence=LICENCES.get(d["name"], ""))
            for d in deps.declared(system, vulkan=system == "windows")[0]]


def windows_files():
    """The original Windows ZIPs, checked against the same pins the build uses."""
    ffmpeg = deps.declared("windows")[1]
    pins = [("cmake-windows", "CMake", tc.CMAKE_DOWNLOADS["windows"][:2]),
            ("ninja-windows", "Ninja", tc.NINJA_DOWNLOADS["windows"][:2]),
            ("llvm-mingw", "llvm-mingw", tc.LLVM_MINGW_DOWNLOADS["windows"][:2]),
            ("ffmpeg-windows", "FFmpeg", (ffmpeg["url"], deps.HASHES[ffmpeg["file"]]))]
    return [{"id": i, "name": name, "file": url.rsplit("/", 1)[1], "url": url, "sha256": sha, "system": "windows"}
            for i, name, (url, sha) in pins]


def archive_url(dep):
    special = deps.ARCHIVES.get(dep["name"].lower())
    if special:
        return special.format(tag=dep["tag"])
    return re.sub(r"\.git$", "", dep["repo"]) + "/archive/" + ("" if deps.is_commit(dep["tag"]) else "refs/tags/") + dep["tag"] + ".tar.gz"


# ---- reading the originals -----------------------------------------------------------------------------------------------

def cached(cache, url, sha256):
    """The file behind url in the cache, its SHA-256 checked; downloaded when it is not there."""
    path = os.path.join(cache, url.rsplit("/", 1)[1])
    if not os.path.isfile(path):
        print("[bundle] downloading " + url)
        os.makedirs(cache, exist_ok=True)
        deps.download(url, path)
    got = filehash.file_hash(path)
    if got != sha256:
        sys.exit("bundle: %s has SHA-256 %s, the pin is %s: delete it and run this again" % (path, got, sha256))
    return path


def archive_entries(path):
    """[(name, kind, bytes or link target)] of a .zip / .tar.gz, the folder that holds it all taken off."""
    out = []
    if path.endswith(".zip"):
        with zipfile.ZipFile(path) as z:
            for i in z.infolist():
                if not i.is_dir():
                    out.append((i.filename, "x" if (i.external_attr >> 16) & 0o111 else "-", z.read(i)))
    else:
        with tarfile.open(path) as t:
            for m in t:
                if m.issym():
                    out.append((m.name, "l", m.linkname))
                elif m.isfile():
                    out.append((m.name, "x" if m.mode & 0o111 else "-", t.extractfile(m).read()))
    tops = {n.split("/")[0] for n, _, _ in out}
    if len(tops) == 1 and all("/" in n for n, _, _ in out):
        out = [(n.split("/", 1)[1], k, d) for n, k, d in out]
    return out


def folder_entries(root):
    out = []
    for d, dirs, names in os.walk(root):
        dirs[:] = [x for x in dirs if x != ".git" and not os.path.islink(os.path.join(d, x))]
        for n in names + [x for x in os.listdir(d) if os.path.isdir(os.path.join(d, x)) and os.path.islink(os.path.join(d, x))]:
            path = os.path.join(d, n)
            rel = os.path.relpath(path, root).replace(os.sep, "/")
            if rel == ".git":
                continue
            if os.path.islink(path):
                out.append((rel, "l", os.readlink(path)))
            else:
                with open(path, "rb") as f:
                    out.append((rel, "x" if os.stat(path).st_mode & 0o111 else "-", f.read()))
    return out


def library_folder(cache, dep):
    """The library's source at its pin in the cache (tools/deps.py's own fetch: a clone of the tag, or the pinned archive)."""
    path = os.path.join(cache, "libs", "%s-%s" % (dep["name"], dep["tag"]))
    if not os.path.isdir(path):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        deps.fetch_library(dep, path + ".part")
        os.replace(path + ".part", path)
    return path


def entries_of(item, cache):
    if "repo" in item:
        entries = folder_entries(library_folder(cache, item))
        drop = DROP.get(item["name"])
    else:
        entries = archive_entries(cached(cache, item["pin"][0], item["pin"][1]))
        drop = item["drop"]
    if item["name"] == "Ninja":  # the zip holds the program alone, without a licence text
        with open(os.path.join(tc.ROOT, "tools", "licences", "ninja.txt"), "rb") as f:
            entries = [(n, "x", d) for n, _, d in entries] + [("LICENSE", "-", f.read())]
    kept = [e for e in entries if not (drop and re.search(drop, e[0]))]
    licence = item["licence"]
    if licence not in {n for n, _, _ in kept}:
        sys.exit("bundle: %s has no %s: which file is its licence?" % (item["id"], licence))
    return sorted(kept)


def entries_hash(entries):
    import hashlib
    return bundled.contents_hash([(n, k, d if k == "l" else hashlib.sha256(d).hexdigest()) for n, k, d in entries])


def tar_xz(entries):
    """The entries as a .tar.xz, the same bytes for the same entries."""
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.PAX_FORMAT) as t:
        for name, kind, data in sorted(entries, key=lambda e: (os.path.splitext(e[0])[1], e[0])):  # like files next to each other
            info = tarfile.TarInfo(name)
            info.mtime, info.mode = EPOCH, 0o755 if kind == "x" else 0o644
            if kind == "l":
                info.type, info.linkname = tarfile.SYMTYPE, data
                t.addfile(info)
            else:
                info.size = len(data)
                t.addfile(info, io.BytesIO(data))
    return lzma.compress(raw.getvalue(), preset=9 | lzma.PRESET_EXTREME)


# ---- the lock ------------------------------------------------------------------------------------------------------------

def write_bundled_lock(cache):
    items, seen = [], set()
    for system in SYSTEMS:
        for it in tool_items(system):
            url, sha256, folder = it["pin"]
            items.append({"id": it["id"], "name": it["name"], "url": url, "sha256": sha256, "folder": folder, "system": system,
                          "drop": it["drop"], "tree": entries_hash(entries_of(it, cache)), "licence": it["licence"]})
            print("[bundle] %-28s %s" % (it["id"], items[-1]["tree"][:16]))
        for dep in library_items(system):
            if dep["id"] in seen:
                continue
            seen.add(dep["id"])
            items.append({"id": dep["id"], "name": dep["name"], "repo": dep["repo"], "tag": dep["tag"], "url": archive_url(dep),
                          "drop": DROP.get(dep["name"]), "tree": entries_hash(entries_of(dep, cache)), "licence": dep["licence"]})
            print("[bundle] %-28s %s" % (dep["id"], items[-1]["tree"][:16]))
    items.extend(windows_files())
    ffmpeg = deps.declared("macos")[1]
    items.append({"id": "ffmpeg-source", "name": "FFmpeg", "file": ffmpeg["file"], "url": ffmpeg["url"],
                  "sha256": deps.HASHES[ffmpeg["file"]], "licence": "LICENSE.md"})
    archive_entries(cached(cache, PYTHON_WINDOWS["url"], PYTHON_WINDOWS["sha256"]))
    items.append(python_item())
    with open(bundled.LOCK, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"format": 1, "comment": "made by tools/package_bundle.py lock; read by tools/bundled.py", "items": items}, f, indent=1)
        f.write("\n")
    print("[bundle] wrote %s (%d items)" % (bundled.LOCK, len(items)))


def python_item():
    return {"id": "python-windows", "name": "Python", "version": PYTHON_WINDOWS["version"], "url": PYTHON_WINDOWS["url"],
            "sha256": PYTHON_WINDOWS["sha256"], "system": "windows", "licence": PYTHON_LICENCE}


def lock_problems():
    """Pins of this source that the lock does not have ([] = current): reads files only."""
    lock, problems = bundled.items(), []
    for system in SYSTEMS:
        for it in tool_items(system):
            have = lock.get(it["id"], {})
            if (have.get("url"), have.get("sha256"), have.get("folder"), have.get("drop")) != it["pin"] + (it["drop"],):
                problems.append("%s: not at toolchain.py's pin" % it["id"])
        for dep in library_items(system):
            have = lock.get(dep["id"], {})
            if (have.get("repo"), have.get("tag"), have.get("drop")) != (dep["repo"], dep["tag"], DROP.get(dep["name"])):
                problems.append("%s: not at the CMake files' pin (%s)" % (dep["id"], dep["tag"]))
    for item in windows_files():
        if lock.get(item["id"]) != item:
            problems.append("%s: not at the Windows build pin" % item["id"])
    ffmpeg = deps.declared("macos")[1]
    have = lock.get("ffmpeg-source", {})
    if (have.get("url"), have.get("sha256")) != (ffmpeg["url"], deps.HASHES[ffmpeg["file"]]):
        problems.append("ffmpeg-source: not at the pin")
    if lock.get("python-windows") != python_item():
        problems.append("python-windows: not at the pin")
    return problems


# ---- the package ---------------------------------------------------------------------------------------------------------

def system_ids(system):
    return [it["id"] for it in tool_items(system)] + [d["id"] for d in library_items(system)] + \
        (["ffmpeg-source"] if system == "macos" else [it["id"] for it in windows_files()] if system == "windows" else [])


def packed_item(item_id, system, cache):
    """(file name in bundled/, bytes) of one item; what it holds has the lock's hash."""
    lock = bundled.items()[item_id]
    if lock.get("file"):
        with open(cached(cache, lock["url"], lock["sha256"]), "rb") as f:
            return lock["file"], f.read()
    source = {i["id"]: i for i in tool_items(system) + library_items(system)}[item_id]
    entries = entries_of(source, cache)
    if entries_hash(entries) != lock["tree"]:
        sys.exit("bundle: %s is not what tools/bundled_lock.json says: the cache or the pin changed (`lock` writes it again; "
                 "look at what changed first)" % item_id)
    kept = os.path.join(cache, "packed", "%s-%s.tar.xz" % (item_id, lock["tree"][:16]))
    if not os.path.isfile(kept):
        os.makedirs(os.path.dirname(kept), exist_ok=True)
        with open(kept + ".part", "wb") as f:
            f.write(tar_xz(entries))
        os.replace(kept + ".part", kept)
    with open(kept, "rb") as f:
        return item_id + ".tar.xz", f.read()


def python_files(cache):
    """The files of python/ in the Windows package, as python.org has them."""
    item = bundled.items()["python-windows"]
    entries = archive_entries(cached(cache, item["url"], item["sha256"]))
    names = {n for n, _, _ in entries}
    if not {"python.exe", item["licence"]} <= names or not all(bundled.safe_name(n) for n in names):
        sys.exit("bundle: %s is not the embeddable Python it should be" % item["url"])
    return [("python/" + n, 0o755 if n.endswith(".exe") else 0o644, d) for n, _, d in entries]


def windows_launcher_files(game, ref, launcher, stamp=None):
    """A checked native launcher and its genuine stamp, for the flat Windows source package."""
    if os.path.basename(launcher) != game["launcher"] + ".exe":
        sys.exit("bundle: expected " + game["launcher"] + ".exe")
    stamp = stamp or freshness.launcher_info_path(launcher, tc.ROOT)
    info = freshness.stamp_of(stamp)
    if not isinstance(info, dict):
        sys.exit("bundle: launcher has no valid build stamp: " + stamp)
    if package_source.git("rev-parse", ref + "^{commit}") != package_source.git("rev-parse", "HEAD"):
        sys.exit("bundle: a prebuilt launcher must be packaged from the checked-out commit")
    paths = freshness.LAUNCHER_INPUTS + ["games/" + game["id"] + "/launcher", "games/" + game["id"] + "/launcher.h",
                                        "games/" + game["id"] + "/VERSION",
                                        "games/" + game["id"] + "/VERSION.txt"]
    if package_source.git("status", "--porcelain", "--untracked-files=all", "--", *paths):
        sys.exit("bundle: launcher inputs have uncommitted changes")
    expected = freshness.launcher_stamp_extra(game["id"], tc.ROOT)
    if (info.get("kind") != "launcher" or info.get("inputs_hash") != freshness.tree_hash(tc.ROOT, freshness.LAUNCHER_INPUTS)
            or any(info.get(k) != v for k, v in expected.items())):
        sys.exit("bundle: launcher stamp does not match this game and source; build the launcher again")
    with open(launcher, "rb") as f:
        data = f.read()
    # PE32+ for AMD64. Do not include arbitrary files as a launcher.
    pe = int.from_bytes(data[0x3c:0x40], "little") if len(data) >= 0x40 and data[:2] == b"MZ" else -1
    if pe < 0 or data[pe:pe + 6] != b"PE\0\0\x64\x86" or data[pe + 24:pe + 26] != b"\x0b\x02":
        sys.exit("bundle: launcher must be an x64 Windows executable")
    with open(stamp, "rb") as f:
        stamp_data = f.read()
    return [(game["launcher"] + ".exe", 0o755, data), ("launcher_info.json", 0o644, stamp_data)]


def package_for(system, ref, out, cache, leave_out=(), game=None, launcher=None, launcher_stamp=None):
    game = games.only_game(game["id"] if game else None)
    if (launcher or launcher_stamp) and (system != "windows" or not launcher):
        sys.exit("bundle: --launcher and --launcher-stamp require a Windows launcher")
    end = game["packages"].get("bundle", {}).get(system)
    if not end:
        sys.exit("bundle: %s has no %s package (tools/games/%s.json)" % (game["name"], system, game["id"]))
    problems = lock_problems()
    if problems:
        sys.exit("bundle: tools/bundled_lock.json is old (run `package_bundle.py lock`):\n  " + "\n  ".join(problems))
    ids = [i for i in system_ids(system) if i not in leave_out]
    files = package_recomplauncher.flat_tree(ref, game)
    version = package_source.version_of(files)
    lock_there = dict((n, d) for n, _, d in files).get("tools/bundled_lock.json")
    with open(bundled.LOCK, "rb") as f:
        if lock_there != f.read():
            sys.exit("bundle: tools/bundled_lock.json of %s is not this tree's: commit it, or package from that commit" % ref)
    if game["release_json"]:
        files.append((package_source.RELEASE_JSON, 0o644, package_source.update_manifest(game, version, ref, [n for n, _, _ in files])))
    if launcher:
        additions = windows_launcher_files(game, ref, launcher, launcher_stamp)
        if any(n in {name for name, _, _ in files} for n, _, _ in additions):
            sys.exit("bundle: source already contains the launcher or its stamp")
        files += additions
    contents, raw_files = [], []
    for item_id in ids:
        item = bundled.items()[item_id]
        if item.get("file"):
            name = item["file"]
            path = cached(cache, item["url"], item["sha256"])
            raw_files.append(("bundled/" + name, path))
            size = os.path.getsize(path)
        else:
            name, data = packed_item(item_id, system, cache)
            files.append(("bundled/" + name, 0o644, data))
            size = len(data)
        contents.append({"id": item_id, "archive": name, "bytes": size})
        print("[bundle] %-28s %7.1f MB" % (item_id, size / 1e6))
    if system == "windows":
        python = python_files(cache)
        files += python
        contents.append({"id": "python-windows", "archive": "../python/python.exe", "bytes": sum(len(d) for _, _, d in python)})
        print("[bundle] %-28s %7.1f MB" % ("python-windows", contents[-1]["bytes"] / 1e6))
    left = [{"id": i, "why": why} for i, why in NOT_BUNDLED[system] + NOT_BUNDLED["all"]]
    left += [{"id": i, "why": "left out of this package"} for i in leave_out]
    manifest = {"format": 1, "system": system, "items": contents, "not_bundled": left}
    files.append(("bundled/contents.json", 0o644, (json.dumps(manifest, indent=1) + "\n").encode()))
    os.makedirs(out, exist_ok=True)
    path = os.path.join(out, game.asset(end, version))
    with zipfile.ZipFile(path + ".part", "w", zipfile.ZIP_DEFLATED) as z:
        for name, mode, data in files:
            info = zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0))
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_STORED if name.endswith((".xz", ".zip")) else zipfile.ZIP_DEFLATED
            z.writestr(info, data)
        for name, source in raw_files:  # the compiler ZIP is large; stream it without a second in-memory copy
            info = zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0))
            info.external_attr = (0o100644 << 16)
            info.compress_type = zipfile.ZIP_STORED
            with open(source, "rb") as src, z.open(info, "w", force_zip64=True) as dest:
                shutil.copyfileobj(src, dest, 1 << 20)
    os.replace(path + ".part", path)
    print("[bundle] %s: %d files, %.1f MB (bundled: %.1f MB)" % (
        path, len(files) + len(raw_files), os.path.getsize(path) / 1e6, sum(c["bytes"] for c in contents) / 1e6))
    for e in left:
        print("[bundle] still downloads: %s: %s" % (e["id"], e["why"]))
    return path


def show_contents():
    lock = bundled.items()
    for system in SYSTEMS:
        print(system + ":")
        for item_id in system_ids(system) + (["python-windows"] if system == "windows" else []):
            e = lock.get(item_id, {})
            print("  %-28s %s" % (item_id, e.get("tag") or e.get("url", "?")))
        for item_id, why in NOT_BUNDLED[system] + NOT_BUNDLED["all"]:
            print("  not: %s: %s" % (item_id, why))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=SYSTEMS + ("lock", "list"))
    ap.add_argument("--game", help="only checked: the tree holds one game")
    ap.add_argument("--ref", default="HEAD", help="the commit or tag to package")
    ap.add_argument("--out", default=os.path.join(tc.ROOT, "build", "bundle-dist"))
    ap.add_argument("--cache", default=os.path.join(tc.ROOT, "build", "bundle-cache"))
    ap.add_argument("--leave-out", action="append", default=[], metavar="ID", help="an item this package does not carry")
    ap.add_argument("--launcher", help="include this current x64 Windows launcher at the source root")
    ap.add_argument("--launcher-stamp", help="the launcher's build stamp (default: next to it or in build/launcher)")
    a = ap.parse_args(argv)
    if a.what == "list":
        show_contents()
    elif a.what == "lock":
        write_bundled_lock(os.path.abspath(a.cache))
    else:
        package_for(a.what, a.ref, os.path.abspath(a.out), os.path.abspath(a.cache), a.leave_out,
                    games.load(a.game), a.launcher, a.launcher_stamp)


if __name__ == "__main__":
    main()
