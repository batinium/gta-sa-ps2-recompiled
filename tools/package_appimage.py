#!/usr/bin/env python3
"""The Linux AppImage: the launcher plus everything the game's build needs, for a computer without a compiler (the Steam Deck).

    python3 tools/package_appimage.py lock  [--arch ARCH] [--cache DIR]
                                                                resolve the pinned versions from the projects' package
                                                                indexes into tools/appimage/lock.json, for ARM64 lock-aarch64.json
                                                                (network; reviewed, committed)
    python3 tools/package_appimage.py build [--arch ARCH] [--out DIR] [--cache DIR] [--deps DIR] [--launcher EXE | --no-launcher] [--ref REF]
                                                                make the AppDir and the AppImage from the lock
    python3 tools/package_appimage.py guard APPDIR              the never-ship guard over a folder (build runs it too)
    python3 tools/package_appimage.py sizes APPDIR              what the folder holds, by part

ARCH is x86_64 or aarch64 (64-bit ARM: Raspberry Pi, ARM handhelds), by default this machine's. The launcher in the image is
compiled by the image's own tools, so an image is packed on (or in a container of) the processor it is for. It holds one game's
source: run `build` in that game's public repository (tools/games/<game>.json has the names and folders).

What is inside (docs/LINUX.md "AppImage", the sizes in docs/RELEASING.md): clang + lld + a few llvm tools (LLVM 20 from
apt.llvm.org's Ubuntu 22.04 build, the project's own packages), a sysroot (glibc 2.35 and libstdc++ 12 headers and start
files, and the headers / link stubs of the libraries SDL3 and the launcher use, from Ubuntu 22.04 through snapshot.ubuntu.com),
CMake and Ninja (the same pins as tools/toolchain.py), GNU make, pkgconf, wayland-scanner, a portable CPython 3.12
(python-build-standalone), our source and the fetched library sources (deps/: SDL3, FFmpeg, glslang ...). Nothing from the
game: no disc image, no generated code, no built game, no pack.

Needs on the machine that packages: Python 3.8+, patchelf, squashfs-tools (mksquashfs with zstd) - e.g. a Debian container.
Every download is checked against the SHA-256 in the lock; nothing is downloaded without one. Nothing is uploaded or published.
"""
import argparse
import bz2
import glob
import gzip
import hashlib
import io
import json
import lzma
import os
import platform
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import games  # noqa: E402
import filehash  # noqa: E402  the home of "hash of a file" (tools/find_helper.py sha256 file)

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
APPIMAGE_DIR = os.path.join(HERE, "appimage")

UBUNTU_SNAPSHOT = "20261201T000000Z"  # snapshot.ubuntu.com: the archive as it was then (old .debs stay available)
UBUNTU = "https://snapshot.ubuntu.com/ubuntu/" + UBUNTU_SNAPSHOT
LLVM_APT = "https://apt.llvm.org/jammy"
LLVM = 20  # LLVM_PACKAGE_VERSION of tools/toolchain.py
GCC = 12   # jammy's libstdc++
PBS_TAG = "20261211"
PBS_FILE = "cpython-3.12.16+%s-%s-unknown-linux-gnu-install_only_stripped.tar.gz"  # tag, processor
PBS_URL = "https://github.com/astral-sh/python-build-standalone/releases/download/%s/%s"
RUNTIME_URL = "https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-"
# what differs by processor: Debian's name, the library folders' name, the lock, the name in the image's file name
# (RecompLauncher reads it), the SHA-256 of Python and of the AppImage runtime, build tools only this one needs
ARCHES = {
    "x86_64": {"deb": "amd64", "triplet": "x86_64-linux-gnu", "lock": "lock.json", "label": "x64", "tools": ["nasm"],
               "python_sha256": "cd332a11067f6b347839bc5f88a350b0bc00437a1e1db7629d66e03a7d4fba56",
               "runtime_sha256": "617aa77314d57c8b8e4fae9c3f0b35af7b30d5529cb69e98f64f92510ed98a46"},
    "aarch64": {"deb": "arm64", "triplet": "aarch64-linux-gnu", "lock": "lock-aarch64.json", "label": "arm64", "tools": [],
                "python_sha256": "f6ef16a71467610f47734e0621aaf4e7d3ea14e8000ca62999e43a02e25065a0",
                "runtime_sha256": "9a72a744d221576c9347ec074243acc5c3c7568896b12714e0e82e9f0bf47900"},
}


def lock_path(arch):
    return os.path.join(APPIMAGE_DIR, ARCHES[arch]["lock"])


# ---- what is taken from which package ---------------------------------------------------------------------------
# Runtime libraries of the LLVM tools (their RUNPATH is $ORIGIN/../lib): only the shared objects, into llvm/lib.
TOOL_LIBS = ["libffi8", "libedit2", "libbsd0", "libmd0", "libxml2", "libicu70", "liblzma5", "zlib1g", "libzstd1",
             "libstdc++6", "libgcc-s1", "libtinfo6"]
LLVM_DEBS = ["clang-%d" % LLVM, "libclang-cpp%d" % LLVM, "libllvm%d" % LLVM, "libclang-common-%d-dev" % LLVM,
             "lld-%d" % LLVM, "llvm-%d" % LLVM]
# the llvm tools kept (llvm-%d is 90 MB of tools; the build needs the archiver and a few binutils)
LLVM_TOOLS = ["clang", "lld", "llvm-ar", "llvm-nm", "llvm-objcopy", "llvm-readobj", "llvm-objdump"]
# the C library and the C++ headers / start files: the compiler's --sysroot
SYSROOT_CORE = ["libc6", "libc6-dev", "linux-libc-dev", "libcrypt1", "libcrypt-dev", "libgcc-s1", "libgcc-%d-dev" % GCC,
                "libstdc++-%d-dev" % GCC, "libstdc++6", "gcc-%d-base" % GCC]
# libraries the launcher LINKS (pkg-config modules x11 xcursor xrandr wayland-client wayland-cursor xkbcommon freetype2
# fontconfig dbus-1, launcher/CMakeLists.txt): their -dev packages with the runtime libraries they need (link stubs)
SYSROOT_LINK = ["libx11-dev", "libxcursor-dev", "libxrandr-dev", "libwayland-dev", "libxkbcommon-dev", "libfreetype-dev",
                "libfontconfig-dev", "libdbus-1-dev", "libzstd-dev",  # libzstd: libdwarf (the analyzer) includes zstd.h
                # SDL3's CMake looks for the libraries themselves (find_library: the link stubs) next to the headers, though
                # SDL opens them at run time
                "libxext-dev", "libxi-dev", "libxfixes-dev", "libxss-dev", "libxrender-dev", "libxinerama-dev", "libxtst-dev",
                # SDL's audio, Wayland, KMS/DRM and udev backends are built to open their libraries at run time only when
                # CMake finds the library files; with headers alone it turns Wayland / ALSA off and links the others statically
                "libdrm-dev", "libgbm-dev", "libpulse-dev", "libpipewire-0.3-dev", "libspa-0.2-dev", "libasound2-dev",
                "libudev-dev", "libdecor-0-dev", "libegl-dev"]
# libraries only SDL3 / the renderer need HEADERS of (SDL opens the libraries at run time): -dev packages, no runtime
SYSROOT_HEADERS = ["libvulkan-dev", "libxcb1-dev", "x11proto-dev"]
# never taken into the closure of a package (data, daemons, the maintainer scripts' tools; the system has them)
CLOSURE_SKIP = {"debconf", "dpkg", "perl-base", "tzdata", "ucf", "bash", "coreutils", "sed", "grep", "debianutils",
                "libc-bin", "fontconfig-config", "fontconfig", "fonts-dejavu-core", "xkb-data", "dbus", "dbus-session-bus-common",
                "dbus-system-bus-common", "shared-mime-info", "sgml-base", "xml-core", "ca-certificates", "init-system-helpers",
                "lsb-base", "adduser", "base-files", "libc6", "libgcc-s1", "libstdc++6", "libpam0g", "libselinux1",
                # build tools the -dev packages drag in (the system or this AppImage has its own), sanitizer runtimes
                "pkg-config", "perl", "perl-modules-5.34", "libperl5.34", "dpkg-dev", "libdpkg-perl", "binutils", "binutils-common",
                "binutils-x86-64-linux-gnu", "binutils-aarch64-linux-gnu", "libbinutils", "libctf0", "libctf-nobfd0", "lto-disabled-list", "patch", "tar", "bzip2",
                "xz-utils", "libc-dev-bin", "rpcsvc-proto", "libglib2.0-0", "libglib2.0-dev", "libpcre3", "libpcre3-dev", "libpcre2-dev",
                "libselinux1-dev", "libsepol-dev", "libblkid1", "libblkid-dev", "libmount1", "libmount-dev", "libgdbm6",
                "libgdbm-compat4", "libdb5.3", "libtirpc3", "libtirpc-dev", "libtirpc-common", "libnsl2", "libnsl-dev",
                "libgssapi-krb5-2", "libkrb5-3", "libk5crypto3", "libkrb5support0", "libkeyutils1", "libcom-err2", "libssl3",
                "libicu70", "libxml2", "libacl1", "libasan8", "libtsan2", "libubsan1", "liblsan0", "libhwasan0", "libgomp1", "libitm1",
                "libquadmath0", "libgcc-s1",
                # the Mesa drivers (and the LLVM 15 they bring) and PipeWire's plugins: runtime parts of a desktop, never linked
                "libllvm15", "libgl1-mesa-dri", "libglx-mesa0", "libegl-mesa0", "libspa-0.2-modules", "libwebrtc-audio-processing1"}
# others taken as they are (tools with their runtime libraries), no dependency walk
EXTRA_DEBS = ["make", "pkgconf", "libpkgconf3", "libwayland-bin", "libexpat1", "libffi8"]
WAYLAND_PROTOCOLS = ("noble", "wayland-protocols")  # jammy's 1.25 lacks the staging protocols the launcher uses

# ---- small things -----------------------------------------------------------------------------------------------


def say(text):
    print("[appimage] " + text, flush=True)


def die(text):
    print("[appimage] ERROR: " + text, file=sys.stderr)
    sys.exit(1)


def fetch_pinned(url, dest, sha256=None, size=None):
    """url into dest (a .part file first); stops when the size or the SHA-256 differs from the lock."""
    if os.path.isfile(dest) and (not sha256 or filehash.file_hash(dest) == sha256):
        return dest
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    req = urllib.request.Request(url, headers={"User-Agent": "gta-sa-recompiled-package/1"})
    h = hashlib.sha256()
    n = 0
    with urllib.request.urlopen(req, timeout=120) as r, open(dest + ".part", "wb") as f:
        for block in iter(lambda: r.read(1 << 20), b""):
            f.write(block)
            h.update(block)
            n += len(block)
    if (size and n != size) or (sha256 and h.hexdigest() != sha256):
        os.remove(dest + ".part")
        die("%s: %d bytes, sha256 %s - the lock says %s bytes, %s. The download changed or is damaged" % (
            url, n, h.hexdigest(), size, sha256))
    os.replace(dest + ".part", dest)
    return dest


# ---- Debian package indexes (lock) ------------------------------------------------------------------------------


def _split(v):
    return re.findall(r"\d+|[A-Za-z]+|[~]|[^A-Za-z\d~]+", v)


def _order(c):
    if c == "~":
        return -1
    if c.isalpha():
        return ord(c)
    return ord(c) + 256


def _cmp_part(a, b):
    """dpkg's comparison of one version part (upstream or revision)."""
    while a or b:
        # non-digit prefix
        ma, mb = re.match(r"\D*", a).group(0), re.match(r"\D*", b).group(0)
        a, b = a[len(ma):], b[len(mb):]
        for i in range(max(len(ma), len(mb))):
            ca = _order(ma[i]) if i < len(ma) else 0
            cb = _order(mb[i]) if i < len(mb) else 0
            if ca != cb:
                return -1 if ca < cb else 1
        na, nb = re.match(r"\d*", a).group(0), re.match(r"\d*", b).group(0)
        a, b = a[len(na):], b[len(nb):]
        ia, ib = int(na or 0), int(nb or 0)
        if ia != ib:
            return -1 if ia < ib else 1
    return 0


def version_cmp(a, b):
    def parts(v):
        epoch, _, rest = v.rpartition(":") if ":" in v else ("0", "", v)
        up, _, rev = rest.rpartition("-") if "-" in rest else (rest, "", "0")
        return int(epoch or 0), up, rev
    ea, ua, ra = parts(a)
    eb, ub, rb = parts(b)
    if ea != eb:
        return -1 if ea < eb else 1
    return _cmp_part(ua, ub) or _cmp_part(ra, rb)


def parse_packages(text, base):
    """{name: [entries]} of a Packages file; entry: version, depends [names], filename, size, sha256."""
    out = {}
    for block in text.split("\n\n"):
        fields = {}
        key = None
        for line in block.split("\n"):
            if line[:1] in (" ", "\t") and key:
                fields[key] += "\n" + line
            elif ":" in line:
                key, _, value = line.partition(":")
                fields[key] = value.strip()
        if "Package" not in fields or "Filename" not in fields:
            continue
        deps = []
        for field in ("Pre-Depends", "Depends"):
            for alt in fields.get(field, "").split(","):
                first = alt.split("|")[0].strip()
                name = re.match(r"[^\s(:]+", first)
                if name:
                    deps.append(name.group(0))
        out.setdefault(fields["Package"], []).append({
            "name": fields["Package"], "version": fields["Version"], "depends": deps, "provides": [
                re.match(r"[^\s(]+", p.strip()).group(0) for p in fields.get("Provides", "").split(",") if p.strip()],
            "url": base + "/" + fields["Filename"], "size": int(fields["Size"]), "sha256": fields["SHA256"]})
    return out


def load_index(url, cache, name):
    path = fetch_pinned(url, os.path.join(cache, "index", name))
    with open(path, "rb") as f:
        raw = f.read()
    data = lzma.decompress(raw) if url.endswith(".xz") else gzip.decompress(raw)
    return data.decode("utf-8", "replace")


def merged(indexes):
    """The newest version of every package over several indexes."""
    best = {}
    provides = {}
    for index in indexes:
        for name, entries in index.items():
            for e in entries:
                if name not in best or version_cmp(e["version"], best[name]["version"]) > 0:
                    best[name] = e
    for name, e in best.items():
        for p in e["provides"]:
            provides.setdefault(p, name)
    return best, provides


def closure(roots, best, provides, skip, dev_only=False):
    """The roots and what they depend on (first alternatives), without `skip`. dev_only: only packages named *-dev and
    x11proto / xorgproto style header packages follow (headers, no runtime libraries)."""
    todo, seen = list(roots), []
    while todo:
        name = todo.pop(0)
        name = name if name in best else provides.get(name, name)
        if name in seen or name in skip:
            continue
        if name not in best:
            say("note: %s is not in the indexes (virtual, or not needed)" % name)
            continue
        seen.append(name)
        for d in best[name]["depends"]:
            if dev_only and not (d.endswith("-dev") or d.startswith(("x11proto", "xorg-sgml", "xtrans"))):
                continue
            todo.append(d)
    return seen


def lock_command(cache, arch):
    a = ARCHES[arch]
    tag = "" if arch == "x86_64" else arch + "-"  # in the cache: one index file a processor
    suites = ["jammy", "jammy-updates", "jammy-security"]
    ub = []
    for s in suites:
        for comp in ("main", "universe"):
            ub.append(parse_packages(load_index("%s/dists/%s/%s/binary-%s/Packages.xz" % (UBUNTU, s, comp, a["deb"]), cache,
                                                "ubuntu-%s%s-%s.xz" % (tag, s, comp)), UBUNTU))
    best, provides = merged(ub)
    llvm = parse_packages(load_index("%s/dists/llvm-toolchain-jammy-%d/main/binary-%s/Packages.gz" % (LLVM_APT, LLVM, a["deb"]), cache,
                                     "llvm-%s%d.gz" % (tag, LLVM)), LLVM_APT)
    llvm_best, _ = merged([llvm])
    noble = []
    for s in ("noble", "noble-updates"):
        noble.append(parse_packages(load_index("%s/dists/%s/main/binary-%s/Packages.xz" % (UBUNTU, s, a["deb"]), cache,
                                               "ubuntu-%s%s-main.xz" % (tag, s)), UBUNTU))
    noble_best, _ = merged(noble)  # wayland-protocols is architecture "all", listed in every binary-* index

    sysroot = closure(SYSROOT_CORE + SYSROOT_LINK, best, provides, CLOSURE_SKIP - set(SYSROOT_CORE))
    sysroot = [n for n in sysroot if n not in ("libwayland-bin",)]
    headers = [p for p in closure(SYSROOT_HEADERS, best, provides, CLOSURE_SKIP | set(sysroot), dev_only=True)]
    tool_libs = TOOL_LIBS
    extra = EXTRA_DEBS + a["tools"]
    packages = {}
    for role, names in (("sysroot", sysroot), ("headers", headers), ("toollib", tool_libs), ("tool", extra)):
        for n in names:
            e = best.get(n)
            if not e:
                die("%s (role %s) is not in the Ubuntu 22.04 indexes" % (n, role))
            rec = packages.setdefault(n, dict(e, roles=[]))
            rec["roles"].append(role)
    for n in LLVM_DEBS:
        e = llvm_best.get(n)
        if not e:
            die("%s is not in apt.llvm.org's jammy-%d index" % (n, LLVM))
        packages[n] = dict(e, roles=["llvm"])
    e = noble_best.get(WAYLAND_PROTOCOLS[1])
    if not e:
        die("wayland-protocols is not in the Ubuntu 24.04 index")
    packages[WAYLAND_PROTOCOLS[1]] = dict(e, roles=["wayland-protocols"])
    for n, e in list(packages.items()):  # libc6 and libgcc-s1 etc. are taken whole into the sysroot
        pass
    out = {"format": 1, "ubuntu_snapshot": UBUNTU_SNAPSHOT, "llvm": LLVM, "gcc": GCC,
           "downloads": [{"id": n, "kind": "deb", "roles": sorted(set(e["roles"])), "version": e["version"], "url": e["url"],
                          "size": e["size"], "sha256": e["sha256"]} for n, e in sorted(packages.items())]}
    # the other pinned files: python, the runtime; CMake and Ninja come from tools/toolchain.py's pins at build time
    python = PBS_FILE % (PBS_TAG, arch)
    out["downloads"] += [
        {"id": "python", "kind": "tar", "roles": ["python"], "version": python,
         "url": PBS_URL % (PBS_TAG, python.replace("+", "%2B")), "sha256": a["python_sha256"], "size": None},
        {"id": "runtime", "kind": "file", "roles": ["runtime"], "version": "type2-runtime continuous", "url": RUNTIME_URL + arch,
         "sha256": a["runtime_sha256"], "size": None},
    ]
    with open(lock_path(arch), "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1)
        f.write("\n")
    say("%s: %d files" % (lock_path(arch), len(out["downloads"])))
    total = sum(d["size"] or 0 for d in out["downloads"])
    say("download size of the debs: %.1f MB" % (total / 1e6))


# ---- reading archives -------------------------------------------------------------------------------------------


def deb_members(path):
    """The data.tar of a .deb as a TarFile."""
    with open(path, "rb") as f:
        if f.read(8) != b"!<arch>\n":
            die("%s is not a .deb" % path)
        while True:
            head = f.read(60)
            if len(head) < 60:
                break
            name, size = head[:16].decode().strip(), int(head[48:58])
            body_at = f.tell()
            if name.startswith("data.tar"):
                f.seek(body_at)
                raw = f.read(size)
                if name.endswith(".xz"):
                    raw = lzma.decompress(raw)
                elif name.endswith(".gz"):
                    raw = gzip.decompress(raw)
                elif name.endswith(".bz2"):
                    raw = bz2.decompress(raw)
                elif name.endswith(".zst"):
                    raw = subprocess.run(["zstd", "-dc"], input=raw, capture_output=True, check=True).stdout
                return tarfile.open(fileobj=io.BytesIO(raw))
            f.seek(body_at + size + (size & 1))
    die("%s has no data.tar" % path)


def usr_merged(name):
    name = name.lstrip("./")
    for old in ("lib/", "lib64/", "bin/", "sbin/"):
        if name.startswith(old):  # usr-merge: Ubuntu 22.04's libc6 still ships /lib
            name = "usr/" + name
            break
    return name


def put(tar, member, dest):
    """One tar member written below dest (a file, a directory or a symlink); returns the path or None."""
    out = os.path.join(dest, member.name)
    if member.isdir():
        os.makedirs(out, exist_ok=True)
        return out
    os.makedirs(os.path.dirname(out), exist_ok=True)
    if os.path.lexists(out):
        os.remove(out)
    if member.issym():
        os.symlink(member.linkname, out)
    elif member.islnk():  # hard link inside the package: a copy
        src = os.path.join(dest, usr_merged(member.linkname))
        if os.path.exists(src):
            shutil.copy2(src, out)
    elif member.isfile():
        with tar.extractfile(member) as s, open(out, "wb") as f:
            shutil.copyfileobj(s, f, 1 << 20)
        os.chmod(out, 0o755 if member.mode & 0o111 else 0o644)
    else:
        return None
    return out


def extract_deb(path, dest, keep, rename=None):
    """Members of a .deb whose normalised path `keep` accepts, into dest. keep(name, member) -> bool."""
    n = 0
    with deb_members(path) as tar:
        for m in tar:
            name = usr_merged(m.name)
            if not name or not keep(name, m):
                continue
            m.name = rename(name) if rename else name
            if put(tar, m, dest):
                n += 1
    return n


# ---- the parts --------------------------------------------------------------------------------------------------
SYSROOT_DROP = re.compile(
    r"^usr/(share/(doc|man|info|locale|lintian|bash-completion|gdb|zsh|common-licenses|bug|menu|applications|pixmaps|icons|"
    r"aclocal|gtk-doc|vala|dbus-1|polkit-1|pipewire|alsa|X11)|bin|sbin|libexec|games|src)/"
    r"|^(etc|var|run|tmp|boot|dev|proc|sys)/|^usr/lib/(systemd|udev|locale|gconv|audit|python|valgrind|dbus-1.0|sysctl.d|tmpfiles.d)"
    r"|^usr/lib/gcc/[^/]+/[^/]+/(include|plugin|cc1|cc1plus|collect2|lto|g\+\+-mapper|install-tools|finclude)"
    r"|(lib(a|t|l|ub|hwa)san|libgomp|libitm|libquadmath|libobjc|libgfortran)[^/]*$|\.la$")
# static C libraries a dynamic build never links (libc.a is 5 MB). Not libpthread.a, libdl.a, librt.a, libutil.a: glibc 2.34
# made them empty stubs, and `-lpthread` / `-ldl` (CMake's Threads, glslang) finds nothing without them
STATIC_DROP = re.compile(r"^usr/lib/(?:%s)/lib(c|m|mvec|resolv|anl|nsl|BrokenLocale|crypt|thread_db|"
                         r"c_malloc_debug|ssp_nonshared)\.a$" % "|".join(re.escape(a["triplet"]) for a in ARCHES.values()))


def sysroot_keep(name, m):
    if SYSROOT_DROP.search(name) or STATIC_DROP.search(name):
        return False
    return m.isdir() or m.issym() or m.isfile() or m.islnk()


def relink(root):
    """Absolute symlinks become relative to `root` (a sysroot's libgcc_s.so points at /lib/...: with --sysroot the
    kernel would follow it into the computer's own /lib)."""
    for d, dirs, names in os.walk(root):
        for n in names + dirs:
            p = os.path.join(d, n)
            if os.path.islink(p):
                target = os.readlink(p)
                if target.startswith("/"):
                    t = usr_merged(target[1:]) if not target[1:].startswith("usr/") else target[1:]
                    rel = os.path.relpath(os.path.join(root, t), os.path.dirname(p))
                    os.remove(p)
                    os.symlink(rel, p)


def build_sysroot(debs, dest):
    for name, path in debs:
        n = extract_deb(path, dest, sysroot_keep)
    relink(dest)
    for link, to in (("lib", "usr/lib"), ("lib64", "usr/lib64"), ("bin", "usr/bin"), ("sbin", "usr/sbin")):
        path = os.path.join(dest, link)
        if os.path.isdir(path) and not os.path.islink(path) and not os.listdir(path):
            os.rmdir(path)  # the packages leave /lib and /lib64 empty; libc.so's linker script names /lib/<triplet>/...
        if not os.path.lexists(path):
            os.symlink(to, path)


def build_headers(debs, dest):
    """-dev packages whose libraries are opened at run time: headers and pkg-config files, no dangling .so stubs."""
    def keep(name, m):
        if name.startswith("usr/include/") or "/pkgconfig/" in name or name.startswith("usr/share/pkgconfig/"):
            return not SYSROOT_DROP.search(name)
        return False
    for name, path in debs:
        extract_deb(path, dest, keep)


def build_llvm(debs, dest, triplet):
    """llvm/bin (a few tools), llvm/lib (the shared objects the tools need, the compiler's own headers)."""
    keep_bin = set(LLVM_TOOLS)
    bin_dir, lib_dir = os.path.join(dest, "bin"), os.path.join(dest, "lib")
    prefix = "usr/lib/llvm-%d/" % LLVM
    for name, path in debs:
        def keep(n, m):
            if n.startswith(prefix + "bin/"):
                return os.path.basename(n) in keep_bin and not m.issym()
            if n.startswith(prefix + "lib/clang/"):
                return True
            # the real files only: the packages' links point at each other across folders, and every name is flattened here
            if m.issym():
                return False
            if n.startswith(prefix + "lib/lib") and ".so" in n:
                return True
            return n.startswith("usr/lib/%s/lib" % triplet) and (".so" in n) and "LLVM" in n or \
                n.startswith("usr/lib/%s/libclang-cpp.so" % triplet)

        def rename(n):
            if n.startswith(prefix + "bin/"):
                return "bin/" + os.path.basename(n)
            if n.startswith(prefix + "lib/clang/"):
                return "lib/clang/" + n[len(prefix + "lib/clang/"):]
            return "lib/" + os.path.basename(n)
        extract_deb(path, dest, keep, rename)
    # the usual names: the symlinks the packages carry, as relative links (clang++ is clang with another name)
    for link, to in (("clang++", "clang"), ("clang-%d" % LLVM, "clang"), ("clang-cpp", "clang"), ("ld.lld", "lld"),
                     ("ld64.lld", "lld"), ("llvm-ranlib", "llvm-ar"), ("llvm-strip", "llvm-objcopy"),
                     ("llvm-readelf", "llvm-readobj")):
        if os.path.exists(os.path.join(bin_dir, to)) and not os.path.lexists(os.path.join(bin_dir, link)):
            os.symlink(to, os.path.join(bin_dir, link))
    for real in sorted(os.listdir(lib_dir)):  # a library without a file is a build error (clang would not start)
        if os.path.islink(os.path.join(lib_dir, real)) and not os.path.exists(os.path.join(lib_dir, real)):
            sys.exit("package_appimage: dangling %s in llvm/lib" % real)


def build_tool_libs(debs, llvm_lib):
    def keep(n, m):
        return (n.startswith(("usr/lib/", "usr/lib64/")) and re.search(r"\.so(\.|$)", n) is not None
                and "/gconv/" not in n and "/python" not in n and m.name != "") and not n.endswith("/")

    for name, path in debs:
        extract_deb(path, llvm_lib, keep, lambda n: os.path.basename(n))
    # stray directories made by the keep rule are not wanted
    for n in os.listdir(llvm_lib):
        if os.path.isdir(os.path.join(llvm_lib, n)) and n != "clang":
            shutil.rmtree(os.path.join(llvm_lib, n))


def build_small_tools(debs, tools, triplet):
    """make, pkgconf, wayland-scanner and their libraries: tools/bin and tools/lib."""
    bin_dir, lib_dir = os.path.join(tools, "bin"), os.path.join(tools, "lib")
    wanted = {"make", "nasm", "pkgconf", "wayland-scanner"}

    def keep(n, m):
        if n.startswith("usr/bin/"):
            return os.path.basename(n) in wanted | {"pkg-config", triplet + "-pkgconf", "gmake"} and not m.isdir()
        return n.startswith("usr/lib/") and re.search(r"/lib[^/]*\.so(\.|$)", n) is not None and "/gconv/" not in n

    def rename(n):
        return ("bin/" if n.startswith("usr/bin/") else "lib/") + os.path.basename(n)
    for name, path in debs:
        extract_deb(path, tools, keep, rename)
    for link, to in (("pkg-config", "pkgconf"),):
        if os.path.exists(os.path.join(bin_dir, to)) and not os.path.lexists(os.path.join(bin_dir, link)):
            os.symlink(to, os.path.join(bin_dir, link))


# python's stdlib minus what a build never uses
PY_DROP = re.compile(r"(^|/)(test|tests|idlelib|tkinter|turtledemo|lib2to3|ensurepip|idle_test|__pycache__|"
                     r"pydoc_data|site-packages/(pip|setuptools|wheel).*|config-3\.\d+-[^/]*|tcl[0-9.]*|tk[0-9.]*|"
                     r"itcl[0-9.]*|thread[0-9.]*|share|include)(/|$)|\.pyc$|libtcl|libtk|_tkinter|\.a$|python3-config|idle3|pydoc3")


def build_python(archive, dest):
    n = 0
    with tarfile.open(archive) as t:
        for m in t:
            rel = m.name.split("/", 1)[1] if "/" in m.name else ""
            if not rel or PY_DROP.search(rel):
                continue
            m.name = rel
            if put(t, m, dest):
                n += 1
    return n


def build_tarball_tool(url, sha256, cache, dest, drop, strip=1):
    """CMake / Ninja (the pins of tools/toolchain.py)."""
    path = fetch_pinned(url, os.path.join(cache, url.rsplit("/", 1)[1]), sha256)
    if path.endswith(".zip"):
        import zipfile
        with zipfile.ZipFile(path) as z:
            for info in z.infolist():
                if info.filename.endswith("/"):
                    continue
                out = os.path.join(dest, info.filename)
                os.makedirs(os.path.dirname(out), exist_ok=True)
                with z.open(info) as s, open(out, "wb") as f:
                    shutil.copyfileobj(s, f)
                os.chmod(out, 0o755)
        return
    with tarfile.open(path) as t:
        for m in t:
            rel = "/".join(m.name.split("/")[strip:])
            if not rel or drop.search(rel):
                continue
            m.name = rel
            put(t, m, dest)


CMAKE_DROP = re.compile(r"^(doc|man|share/(aclocal|bash-completion|emacs|vim)|share/cmake-[0-9.]+/Help|"
                        r"bin/(cmake-gui|ccmake|cpack)|share/cmake-[0-9.]+/Modules/.*\.rst)")


# ---- the whole -------------------------------------------------------------------------------------------------


def elf_files(folder):
    """The shared objects and programs (ELF types 2 and 3) directly in `folder`."""
    for n in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
        p = os.path.join(folder, n)
        if os.path.islink(p) or not os.path.isfile(p):
            continue
        with open(p, "rb") as f:
            head = f.read(18)
        if head[:4] == b"\x7fELF" and head[16] in (2, 3):
            yield p


def set_runpaths(tools):
    """$ORIGIN based RUNPATHs so the tools find their own libraries with no LD_LIBRARY_PATH (which a parent such as Steam
    sets to its own runtime): the programs of llvm/bin look in ../lib, those of bin in ../lib and ../llvm/lib (libxml2), the libraries in their own folder. CMake,
    Ninja and Python carry their own (static, or $ORIGIN already); the sysroot's files are only linked against."""
    patchelf = shutil.which("patchelf")
    if not patchelf:
        die("patchelf is needed (apt install patchelf)")
    for folder, rpath in (("llvm/bin", "$ORIGIN/../lib"), ("llvm/lib", "$ORIGIN"), ("bin", "$ORIGIN/../lib:$ORIGIN/../llvm/lib"), ("lib", "$ORIGIN")):
        for p in elf_files(os.path.join(tools, folder)):
            subprocess.run([patchelf, "--set-rpath", rpath, p], check=True)


def tool_pins(arch):
    sys.path.insert(0, HERE)
    import toolchain as tc  # the pins of CMake and Ninja are there, once
    cm, ni = tc.CMAKE_DOWNLOADS["linux-" + arch], tc.NINJA_DOWNLOADS["linux-" + arch]
    return cm, ni


def source_epoch(ref):
    try:
        out = subprocess.run(["git", "-C", ROOT, "log", "-1", "--format=%ct", ref], capture_output=True, text=True,
                             check=True).stdout.strip()
        return int(out)
    except (OSError, subprocess.CalledProcessError, ValueError):
        return int(os.environ.get("SOURCE_DATE_EPOCH", "1577836800"))


# ---- the guard --------------------------------------------------------------------------------------------------
NEVER_EXT = (".iso", ".bin", ".cue", ".chd", ".cso", ".elf", ".img", ".mcd", ".ps2", ".irx", ".pss", ".vag", ".sapack", ".bullypack")
# folders the game's own data or code would sit in: anywhere in the project's source and the toolchain (a library's sources
# under deps/ may have a folder called generated/ - rabbitizer's include/generated - and test files: only the file rules apply there)
NEVER_DIR = re.compile(r"(^|/)(generated[^/]*|mc0(_[^/]*)?|mc1|gamefiles|overlays_recomp|save_shots)$", re.I)
NEVER_NAME = re.compile(r"^(slus_|sles_|scus_|slpm_|slps_|system\.cnf|ioprp)", re.I)
SOURCE = re.compile(r"usr/share/[^/]+/source(/|$)")


def image_guard(root):
    """The packaging guard (tools/build.py NEVER_IN_BUNDLE, launcher/model/release.h, launcher/cmake/check_bundle.cmake) over
    every file of a folder: a disc image and the disc's other file types, SLUS_209.46 and its siblings, generated code,
    memory cards. Returns the offending paths."""
    bad = []
    for d, dirs, names in os.walk(root):
        rel = os.path.relpath(d, root)
        ours = SOURCE.match(rel.replace(os.sep, "/"))
        in_source = rel[ours.end():].replace(os.sep, "/") if ours else ""
        in_deps = (in_source + "/").startswith("deps/")
        for n in names + dirs:
            p = os.path.normpath(os.path.join(rel, n))
            full = os.path.join(d, n)
            low = p.lower()
            if os.path.isdir(full) and not os.path.islink(full):
                if not in_deps and NEVER_DIR.search(p):
                    bad.append(p + "/")
                if ours and not in_source and n == "disc":  # the disc's own folder, not src/disc (the project's code that reads one)
                    bad.append(p + "/")
            elif low.endswith(NEVER_EXT) or NEVER_NAME.match(n) or low.endswith(".app"):
                bad.append(p)
    return bad


def bytes_below(path):
    total = 0
    for d, _, names in os.walk(path):
        for n in names:
            p = os.path.join(d, n)
            if not os.path.islink(p):
                total += os.path.getsize(p)
    return total


def sizes(root):
    """[(part, bytes)]: what the folder holds, each file counted once."""
    tools = "usr/lib/sa-tools"
    parts = [("llvm (clang, lld, tools, libs)", tools + "/llvm"), ("sysroot (glibc, libstdc++, headers)", tools + "/sysroot"),
             ("python 3.12", tools + "/python"), ("cmake", tools + "/cmake"), ("source (project)", "usr/share/*/source"),
             ("launcher binary", "usr/lib/[!s]*")]
    rows, counted = [], 0
    for title, rel in parts:
        for p in glob.glob(os.path.join(glob.escape(root), rel)):
            size = bytes_below(p)
            if title.startswith("source"):  # deps/ is the libraries' sources
                deps = bytes_below(os.path.join(p, "deps"))
                rows += [("source (project)", size - deps), ("deps/ (SDL3, FFmpeg, glslang... sources)", deps)]
            else:
                rows.append((title, size))
            counted += size
    rows.append(("make, nasm, ninja, pkgconf, wayland-scanner, libs", bytes_below(os.path.join(root, tools)) - sum(
        bytes_below(os.path.join(root, tools, d)) for d in ("llvm", "sysroot", "python", "cmake") if os.path.isdir(os.path.join(root, tools, d)))))
    return rows


# ---- build ------------------------------------------------------------------------------------------------------
APPRUN = os.path.join(APPIMAGE_DIR, "AppRun")


def game_lines(text, game):
    """AppRun with the game's own names in its APP_... lines (the file in the repository has San Andreas')."""
    values = {"APP_ID": game["id"], "APP_NAME": game["product"], "APP_FOLDER": game["folder"], "APP_LAUNCHER": game["launcher"],
              "APP_BUILD": " ".join(game["launcher_command"]), "APP_TOOLS": game["tools"], "APP_DATA_HOME": str(int(game["data_home"])),
              "APP_RECOMPLAUNCHER": str(int("appimage" in game["recomplauncher"]))}
    for key, value in values.items():
        text, n = re.subn(r"(?m)^%s=.*$" % key, lambda _: "%s='%s'" % (key, value) if " " in value else "%s=%s" % (key, value), text)
        if n != 1:
            die("AppRun has no line %s=" % key)
    return text


def appimage_manifest(arch, game):
    """recomplauncher.json for the AppImage: the repository's, with the AppImage as the program (RecompLauncher unpacks it and
    runs AppRun; the entry is rebound to the installed file name)."""
    with open(os.path.join(ROOT, "recomplauncher.json"), encoding="utf-8") as f:
        m = json.load(f)
    program = [image_name(arch, game)]
    m["prepare"]["program"] = program
    m["start"]["program"] = program
    m["prepare"]["label"] = ("Building the game from your disc. The first time takes a long while (the compiler and the "
                             "libraries are in this download; nothing else is downloaded).")
    return m


def image_name(arch, game):
    """<name>-<version>-Linux-x64.AppImage (64-bit ARM: -Linux-arm64): the system and the processor in the name, as RecompLauncher reads
    them (the names are in tools/games/<game>.json)."""
    return game.asset(game["packages"]["appimage"].format(arch=ARCHES[arch]["label"]))


def compile_image_launcher(appdir, home, game):
    """The launcher, compiled by the image's own tools the way its AppRun would: an image without one compiles it at the first
    start, minutes in which a player sees no window."""
    say("launcher (compiled with the image's own tools)")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("SA_", "VCS_", "BULLY_", "RECOMP")) and k != "APPDIR"}
    env.update(SA_HOME=home, SA_HOME_DEFAULT=home, APPDIR=appdir)
    subprocess.run([os.path.join(appdir, "AppRun"), "--build-launcher"], check=True, env=env)
    for cache in glob.glob(os.path.join(glob.escape(appdir), "**", "__pycache__"), recursive=True):
        shutil.rmtree(cache)  # written by this run, with dates in them: the image would differ every time
    return os.path.join(home, "source", game["launcher"])


def make_appimage(a):
    game = games.only_game(a.game)
    folder = game["folder"]
    for tool in ("patchelf", "mksquashfs"):
        if not shutil.which(tool):
            die("%s is needed (Debian / Ubuntu: apt install patchelf squashfs-tools)" % tool)
    if a.arch != machine() and not (a.no_launcher or a.launcher):
        die("the launcher in the image is compiled with the image's tools: pack the %s image on that processor (or in a container of "
            "it), or give it a --launcher made there" % a.arch)
    triplet = ARCHES[a.arch]["triplet"]
    os.umask(0o022)  # the same modes in the image whoever packs it (a 077 umask gave folders only their owner could open)
    with open(lock_path(a.arch), encoding="utf-8") as f:
        lock = json.load(f)
    cache = os.path.abspath(a.cache)
    out = os.path.abspath(a.out)
    if a.source_dir:
        bad = inside_source(a.source_dir, (cache, out, a.deps))
        if bad:
            die("%s is inside --source-dir %s and would be packed into the image: give --cache, --out and --deps outside it"
                % (os.path.abspath(bad), os.path.abspath(a.source_dir)))
    work = os.path.join(out, "work")
    appdir = os.path.join(work, "AppDir")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(appdir)
    epoch = source_epoch(a.ref)
    say("%s %s, files dated %s (SOURCE_DATE_EPOCH %d)" % (game["name"], game.version(),
                                                              time.strftime("%Y-%m-%d", time.gmtime(epoch)), epoch))
    # 1. the downloads
    files = {}
    fixed = "files" if a.arch == "x86_64" else "files-" + a.arch  # names without a processor in them
    for d in lock["downloads"]:
        if d["kind"] == "file":
            files[d["id"]] = fetch_pinned(d["url"], os.path.join(cache, fixed, d["id"]), d["sha256"], d["size"])
        elif d["kind"] == "tar":
            files[d["id"]] = fetch_pinned(d["url"], os.path.join(cache, fixed, d["id"] + ".tar.gz"), d["sha256"], d["size"])
        else:
            files[d["id"]] = fetch_pinned(d["url"], os.path.join(cache, "debs", d["url"].rsplit("/", 1)[1]), d["sha256"], d["size"])
    cm, ni = tool_pins(a.arch)
    by_role = {}
    for d in lock["downloads"]:
        for r in d["roles"]:
            by_role.setdefault(r, []).append((d["id"], files[d["id"]]))

    tools = os.path.join(appdir, "usr", "lib", "sa-tools")
    os.makedirs(tools)
    # 2. the parts
    say("llvm %d" % LLVM)
    build_llvm(by_role["llvm"], os.path.join(tools, "llvm"), triplet)
    build_tool_libs(by_role["toollib"], os.path.join(tools, "llvm", "lib"))
    say("sysroot")
    sysroot = os.path.join(tools, "sysroot")
    build_sysroot(by_role["sysroot"], sysroot)
    build_headers(by_role["headers"], sysroot)
    for name, path in by_role["wayland-protocols"]:
        extract_deb(path, sysroot, lambda n, m: n.startswith("usr/share/wayland-protocols/") or n.startswith("usr/share/pkgconfig/"))
    say("small tools")
    build_small_tools(by_role["tool"], tools, triplet)
    say("python")
    build_python(files["python"], os.path.join(tools, "python"))
    say("cmake %s, ninja" % cm[0].rsplit("/", 2)[1])
    build_tarball_tool(cm[0], cm[1], os.path.join(cache, "files"), os.path.join(tools, "cmake"), CMAKE_DROP)
    build_tarball_tool(ni[0], ni[1], os.path.join(cache, "files"), tools, re.compile(r"^$"), strip=0)
    set_runpaths(tools)
    # 3. our own files
    share = os.path.join(appdir, "usr", "share", folder)
    say("source")
    sys.path.insert(0, HERE)
    import build as sa_build  # noqa: E402
    source = os.path.join(share, "source")
    copy_source(sa_build, a.ref, source, a.deps, a.source_dir)
    with open(APPRUN, encoding="utf-8") as src, open(os.path.join(appdir, "AppRun"), "w", encoding="utf-8", newline="\n") as f:
        f.write(game_lines(src.read(), game))
    os.chmod(os.path.join(appdir, "AppRun"), 0o755)
    if not a.no_launcher:
        launcher = a.launcher or compile_image_launcher(appdir, os.path.join(work, "launcher-home"), game)
        lib = os.path.join(appdir, "usr", "lib", folder)
        os.makedirs(lib)
        shutil.copy2(launcher, os.path.join(lib, game["launcher"]))
        os.symlink("../../share/%s/source" % folder, os.path.join(lib, "source"))
    if "appimage" in game["recomplauncher"]:
        with open(os.path.join(appdir, "recomplauncher.json"), "w", encoding="utf-8") as f:
            json.dump(appimage_manifest(a.arch, game), f, indent=2)
            f.write("\n")
    with open(os.path.join(appdir, folder + ".desktop"), "w", encoding="utf-8") as f:
        f.write("[Desktop Entry]\nType=Application\nName=%s\nComment=%s\nExec=AppRun\nIcon=%s\nCategories=Game;\nTerminal=false\n" %
                (game["product"], game["comment"], folder))
    shutil.copy2(os.path.join(ROOT, *game["icon"].split("/")), os.path.join(appdir, folder + ".png"))
    os.symlink(folder + ".png", os.path.join(appdir, ".DirIcon"))
    for name in ("LICENSE", "THIRD_PARTY_NOTICES.md"):
        shutil.copy2(os.path.join(ROOT, name), os.path.join(appdir, name))
    write_notices(share, lock, cm, ni, ARCHES[a.arch]["lock"])
    # 4. the guard, then the image
    bad = image_guard(appdir)
    if bad:
        die("the never-ship guard stopped the package; these look like game data:\n  " + "\n  ".join(bad[:30]))
    say("guard: nothing in %s looks like game data" % appdir)
    for d, dirs, names in os.walk(appdir):
        for n in names + dirs:
            p = os.path.join(d, n)
            os.utime(p, (epoch, epoch), follow_symlinks=False)
    for title, size in sizes(appdir):
        say("%-40s %8.1f MB" % (title, size / 1e6))
    say("AppDir total %.1f MB" % (bytes_below(appdir) / 1e6))
    image = os.path.join(out, image_name(a.arch, game))
    squash = os.path.join(work, "payload.squashfs")
    # SOURCE_DATE_EPOCH sets every date (mksquashfs refuses it together with -mkfs-time / -all-time)
    subprocess.run(["mksquashfs", appdir, squash, "-comp", "zstd", "-Xcompression-level", "19", "-b", "1M", "-all-root",
                    "-no-xattrs", "-noappend", "-reproducible", "-quiet", "-no-progress"], check=True,
                   env=dict(os.environ, SOURCE_DATE_EPOCH=str(epoch)))
    with open(image, "wb") as dst:
        with open(files["runtime"], "rb") as r:
            shutil.copyfileobj(r, dst)
        with open(squash, "rb") as s:
            shutil.copyfileobj(s, dst)
    os.chmod(image, 0o755)
    digest = filehash.file_hash(image)
    with open(image + ".sha256", "w", encoding="utf-8") as f:
        f.write("%s  %s\n" % (digest, os.path.basename(image)))
    say("%s: %.1f MB (squashfs payload %.1f MB), sha256 %s" % (image, os.path.getsize(image) / 1e6,
                                                               os.path.getsize(squash) / 1e6, digest))
    if not a.keep:
        os.remove(squash)
        if not a.keep_appdir:
            shutil.rmtree(work, ignore_errors=True)


SOURCE_LEFT_OUT = ("internal/", ".claude/", "docs/media/", "docs/trailer/", "tools/trailer/", "android/")


def inside_source(source_dir, paths):
    """The first of `paths` that lies in `source_dir` (or is it): copy_source() would pack it into the image. None: all outside."""
    top = os.path.join(os.path.realpath(source_dir), "")
    for path in paths:
        if path and os.path.join(os.path.realpath(path), "").startswith(top):
            return path
    return None


def copy_source(sa_build, ref, dest, deps, source_dir=None):
    """The committed source (the same selection as build.py --bundle-source) and the fetched library sources. source_dir: a
    folder made by `git archive REF | tar -x` (a machine without the repository's git), else `git archive REF` here."""
    count = 0
    members = []  # (name, mode, bytes)
    if source_dir:
        for d, dirs, names in os.walk(source_dir):
            dirs[:] = [x for x in dirs if x != ".git"]
            for n in names:
                p = os.path.join(d, n)
                if os.path.isfile(p) and not os.path.islink(p):
                    with open(p, "rb") as f:
                        members.append((os.path.relpath(p, source_dir).replace(os.sep, "/"), 0o755 if os.access(p, os.X_OK) else 0o644, f.read()))
    else:
        tar = subprocess.run(["git", "-C", ROOT, "archive", "--format=tar", ref], check=True, capture_output=True).stdout
        with tarfile.open(fileobj=io.BytesIO(tar)) as t:
            for m in t:
                if m.isfile():
                    members.append((m.name, 0o755 if m.mode & 0o111 else 0o644, t.extractfile(m).read()))
    for name, mode, data in members:
        low = name.lower()
        if sa_build.not_needed(name) or low.startswith(SOURCE_LEFT_OUT) or name == "docs/HELPERS.md":
            continue
        if low.endswith(sa_build.NEVER_IN_BUNDLE) or os.path.basename(name).upper().startswith(("SLUS_", "SLES_", "SCUS_")):
            die("refusing to package %s (game data)" % name)
        out = os.path.join(dest, name)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "wb") as f:
            f.write(data)
        os.chmod(out, mode)
        count += 1
    say("source: %d files" % count)
    if deps:  # the libraries' sources; their test fixtures (ELFIO's *.elf samples) stay out: the guard's file rules apply
        shutil.copytree(deps, os.path.join(dest, "deps"), symlinks=True,
                        ignore=lambda d, names: [n for n in names if n.lower().endswith(NEVER_EXT)])
        say("deps: %s" % deps)
    else:
        say("no --deps: the first build downloads the libraries (git needed)")


def write_notices(share, lock, cm, ni, lock_name):
    lines = ["Parts of this AppImage and where they come from (SHA-256 pinned in tools/appimage/%s):" % lock_name, ""]
    for d in lock["downloads"]:
        lines.append("%-28s %-12s %s" % (d["id"], ",".join(d["roles"]), d["url"]))
    lines += ["cmake                        tools          " + cm[0], "ninja                        tools          " + ni[0], ""]
    lines.append("Licences: THIRD_PARTY_NOTICES.md. The Ubuntu packages' copyright files are in usr/share/doc of their sources "
                 "(snapshot.ubuntu.com), the LLVM project's Apache-2.0 with LLVM exception.")
    with open(os.path.join(share, "TOOLCHAIN_SOURCES.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def machine():
    """This computer's processor, as ARCHES names it."""
    return "aarch64" if platform.machine().lower() in ("aarch64", "arm64") else "x86_64"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("lock", "build"):
        p = sub.add_parser(name)
        p.add_argument("--arch", choices=sorted(ARCHES), default=machine(), help="the processor the image is for")
        p.add_argument("--cache", default=os.path.join(ROOT, "build", "appimage-cache"))
        if name == "build":
            p.add_argument("--game", help="only checked: the tree holds one game")
            p.add_argument("--out", default=os.path.join(ROOT, "build", "appimage"))
            p.add_argument("--deps", help="tools/deps.py fetch DIR --platform appimage (else the first build downloads them)")
            p.add_argument("--launcher", help="a launcher built with this toolchain (else it is built now, with the image's own tools)")
            p.add_argument("--no-launcher", action="store_true", help="an image without a launcher: its first start compiles one, with no window meanwhile")
            p.add_argument("--ref", default="HEAD")
            p.add_argument("--source-dir", help="the source as `git archive REF | tar -x -C DIR` made it (a machine without the repository)")
            p.add_argument("--keep", action="store_true", help="keep the squashfs payload")
            p.add_argument("--keep-appdir", action="store_true", help="keep out/work/AppDir (to look at, or to --appimage-extract style tests)")
    for name in ("guard", "sizes"):
        sub.add_parser(name).add_argument("dir")
    a = ap.parse_args(argv)
    if a.cmd == "lock":
        lock_command(os.path.abspath(a.cache), a.arch)
    elif a.cmd == "build":
        make_appimage(a)
    elif a.cmd == "guard":
        bad = image_guard(a.dir)
        print("\n".join(bad) or "guard: clean")
        sys.exit(1 if bad else 0)
    else:
        for title, size in sizes(a.dir):
            print("%-40s %8.1f MB" % (title, size / 1e6))


if __name__ == "__main__":
    main()
