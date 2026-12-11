#!/usr/bin/env python3
"""Where the Android build's tools are, and installing the ones that are missing - locally.

The phone build needs a JDK 17+ (Gradle), the Android SDK command-line tools (sdkmanager, which then installs the NDK, CMake
and platform-tools) and glslang (tools/shader_tools.py builds it). A computer that has them is used as it is. One that
doesn't gets them here, in `<android>/env` (the data home's android/ folder, build/android in a clone set up before it):

    jdk/         Eclipse Temurin 17, from api.adoptium.net (the download's SHA-256 comes from that API and is checked)
    sdk/         the Android SDK: cmdline-tools/<version> (the one android_pins.py pins, not Google's "latest") from
                 dl.google.com (its SHA-1 comes from Google's own repository manifest and is checked), then sdkmanager's
                 packages

Nothing is installed system-wide and nothing needs administrator rights; deleting the env/ folder removes it all. Using a
tool installed here is automatic: apply_env() sets JAVA_HOME / ANDROID_HOME for this process (and its children, Gradle among
them) when they are not set and the local copy exists.

    python3 tools/android_env.py status            what is found and where
    python3 tools/android_env.py install-jdk       download Temurin 17 into env/jdk
    python3 tools/android_env.py install-sdk-tools download the command-line tools into the SDK (env/sdk when none is found)
"""
import glob
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import xml.etree.ElementTree as ET
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_pins as pins  # noqa: E402
import progress  # noqa: E402  the launcher's @sa progress lines (event / stage / die)
import sa_paths  # noqa: E402

ENV = os.path.join(sa_paths.PATHS["android"], "env")
JDK_DIR = os.path.join(ENV, "jdk")
SDK_DIR = os.path.join(ENV, "sdk")
SDK_MANIFEST = "https://dl.google.com/android/repository/repository2-3.xml"
SDK_BASE = "https://dl.google.com/android/repository/"
USER_AGENT = "gta-sa-recompiled-launcher"


event = progress.event


class InstallError(Exception):
    pass


def exe(name):
    return name + (".exe" if os.name == "nt" else "")


def _host():
    """(adoptium os, adoptium arch, Google host-os) of this computer."""
    machine = platform.machine().lower()
    arch = "aarch64" if machine in ("arm64", "aarch64") else "x64"
    if sys.platform == "win32":
        return "windows", arch, "windows"
    if sys.platform == "darwin":
        return "mac", arch, "macosx"
    return "linux", arch, "linux"


# ---- finding what is there ------------------------------------------------------------------------------------------------

def local_java_home():
    for java in sorted(glob.glob(os.path.join(JDK_DIR, "*", "bin", exe("java"))) +
                       glob.glob(os.path.join(JDK_DIR, "*", "Contents", "Home", "bin", exe("java")))):
        return os.path.dirname(os.path.dirname(java))
    return None


def find_sdk():
    """The Android SDK folder: ANDROID_HOME / ANDROID_SDK_ROOT, Android Studio's usual places, then the one installed here."""
    for env in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        if os.environ.get(env) and os.path.isdir(os.environ[env]):
            return os.environ[env]
    for guess in ("~/Library/Android/sdk", "~/Android/Sdk", os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "Sdk")):
        p = os.path.expanduser(guess)
        if guess and os.path.isdir(p):
            return p
    return SDK_DIR if os.path.isdir(os.path.join(SDK_DIR, "cmdline-tools")) or os.path.isdir(os.path.join(SDK_DIR, "ndk")) else None


def tools_revision(manager):
    """The version (Pkg.Revision) of the command-line tools an sdkmanager belongs to (<tools>/source.properties), or None."""
    path = os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(manager))), "source.properties")
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            m = re.search(r"^Pkg\.Revision\s*=\s*(\d+)", f.read(), re.M)
    except OSError:
        return None
    return int(m.group(1)) if m else None


def usable_sdkmanager(manager):
    """False for the command-line tools 23.0 and newer, whose sdkmanager no longer reads or accepts licences
    (android_pins.CMDLINE_TOOLS_MAX_MAJOR). Tools that do not say their version are used."""
    rev = tools_revision(manager)
    return rev is None or rev <= pins.CMDLINE_TOOLS_MAX_MAJOR


def sdkmanager(sdk=None):
    """sdkmanager of the pinned command-line tools in the SDK, else of other usable ones there or on PATH, else None (then
    install_sdk_tools puts the pinned version next to what is there)."""
    sdk = sdk or find_sdk()
    name = "sdkmanager" + (".bat" if os.name == "nt" else "")
    found = []
    if sdk:
        pinned = os.path.join(sdk, "cmdline-tools", pins.CMDLINE_TOOLS_VERSION, "bin", name)
        if os.path.isfile(pinned):
            return pinned
        found = sorted(glob.glob(os.path.join(sdk, "cmdline-tools", "*", "bin", name)))
    on_path = shutil.which("sdkmanager")
    for p in found + ([on_path] if on_path else []):
        if usable_sdkmanager(p):
            return p
    return None


def apply_env():
    """Point this process (and what it starts) at the tools installed here, when the computer's own are not set."""
    home = local_java_home()
    if home and not os.environ.get("JAVA_HOME"):
        os.environ["JAVA_HOME"] = home
        os.environ["PATH"] = os.path.join(home, "bin") + os.pathsep + os.environ.get("PATH", "")
    sdk = find_sdk()
    if sdk and not os.environ.get("ANDROID_HOME") and not os.environ.get("ANDROID_SDK_ROOT"):
        os.environ["ANDROID_HOME"] = sdk


# ---- downloading ----------------------------------------------------------------------------------------------------------

def _open(url):
    return urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": USER_AGENT}), timeout=60)


def download(url, dest, algo, expected, label):
    """url -> dest, verified against `expected` (hex, `algo`); progress events for the launcher. Raises InstallError."""
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    part = dest + ".part"
    digest = hashlib.new(algo)
    try:
        with _open(url) as r, open(part, "wb") as f:
            total = int(r.headers.get("Content-Length") or 0)
            done, last = 0, -1
            while True:
                chunk = r.read(1 << 20)
                if not chunk:
                    break
                f.write(chunk)
                digest.update(chunk)
                done += len(chunk)
                if total and done * 100 // total != last:
                    last = done * 100 // total
                    event(progress=done // (1 << 20), total=total // (1 << 20), eta=None, note="downloading " + label)
                    if last % 10 == 0:
                        print("[android-env] %s: %d%% (%d of %d MB)" % (label, last, done >> 20, total >> 20), flush=True)
    except OSError as e:
        raise InstallError("could not download %s (%s): check the network connection and try again. If an antivirus or proxy blocks it, "
                           "download it in a browser and save it in %s (launcher: Manual setup, docs/OFFLINE_SETUP.md)"
                           % (label, e, os.path.join(ENV, "downloads")))
    if digest.hexdigest().lower() != expected.lower():
        os.remove(part)
        raise InstallError("the downloaded %s does not match its published checksum, so it was not used" % label)
    os.replace(part, dest)


def _unzip(archive, target):
    with zipfile.ZipFile(archive) as z:
        z.extractall(target)
        # zip keeps no permissions: the launchers need the execute bit (Linux / macOS)
        if os.name != "nt":
            for info in z.infolist():
                mode = info.external_attr >> 16
                if mode:
                    try:
                        os.chmod(os.path.join(target, info.filename), mode)
                    except OSError:
                        pass


def by_hand(pattern):
    """[sa] OFFLINE: an archive saved by hand into <android>/env/downloads (the launcher's Manual setup page,
    docs/OFFLINE_SETUP.md): the newest file that matches `pattern`, else None. Its vendor's checksum cannot be fetched
    without the network, so it is used as it is (the person chose that file) and the log says so."""
    found = sorted(glob.glob(os.path.join(ENV, "downloads", pattern)), key=os.path.getmtime)
    return found[-1] if found else None


# ---- the JDK ---------------------------------------------------------------------------------------------------------------

def jdk_package():
    """{url, sha256, name, size} of the newest Temurin 17 JDK archive for this computer, from the Adoptium API."""
    os_name, arch, _ = _host()
    api = ("https://api.adoptium.net/v3/assets/latest/17/hotspot?architecture=%s&image_type=jdk&os=%s&vendor=eclipse"
           % (arch, os_name))
    try:
        with _open(api) as r:
            items = json.load(r)
    except (OSError, ValueError) as e:
        raise InstallError("could not ask api.adoptium.net for the JDK (%s)" % e)
    for item in items:
        pkg = item.get("binary", {}).get("package", {})
        if pkg.get("link") and pkg.get("checksum") and pkg["name"].endswith((".zip", ".tar.gz")):
            return {"url": pkg["link"], "sha256": pkg["checksum"], "name": pkg["name"], "size": pkg.get("size", 0)}
    raise InstallError("api.adoptium.net lists no JDK 17 for this computer (%s %s)" % (os_name, arch))


def install_jdk():
    """Eclipse Temurin 17 into env/jdk (a no-op when one is there). Returns its JAVA_HOME."""
    existing = local_java_home()
    if existing:
        return existing
    os_name, arch, _ = _host()
    mine = by_hand("OpenJDK17U-jdk_%s_%s_hotspot_*" % (arch, os_name))
    if mine and not mine.endswith((".zip", ".tar.gz")):
        mine = None
    event(stage="jdk", title="Unpacking Java 17 (saved by hand)" if mine else "Downloading Java 17 (Eclipse Temurin)")
    pkg = {"name": os.path.basename(mine)} if mine else jdk_package()
    work = tempfile.mkdtemp(prefix="jdk-")
    try:
        archive = os.path.join(work, pkg["name"])
        if mine:
            print("[android-env] using %s, saved by hand (no checksum to compare without the network)" % mine, flush=True)
            shutil.copyfile(mine, archive)
        else:
            download(pkg["url"], archive, "sha256", pkg["sha256"], "Java 17 (Temurin)")
        event(stage="jdk_unpack", title="Unpacking Java 17")
        out = os.path.join(work, "x")
        if archive.endswith(".zip"):
            _unzip(archive, out)
        else:
            import tarfile
            with tarfile.open(archive) as t:
                t.extractall(out)
        roots = [d for d in os.listdir(out) if os.path.isdir(os.path.join(out, d))]
        if len(roots) != 1:
            raise InstallError("the JDK archive has an unexpected layout")
        os.makedirs(JDK_DIR, exist_ok=True)
        shutil.move(os.path.join(out, roots[0]), os.path.join(JDK_DIR, roots[0]))
    finally:
        shutil.rmtree(work, ignore_errors=True)
    home = local_java_home()
    if not home:
        raise InstallError("Java 17 was unpacked but no java was found in it")
    print("[android-env] Java 17: " + home, flush=True)
    return home


# ---- the SDK's command-line tools -------------------------------------------------------------------------------------------

def cmdline_tools_package():
    """{url, sha1, size} of Google's command-line tools archive for this computer, from the repository manifest."""
    _, _, host_os = _host()
    try:
        with _open(SDK_MANIFEST) as r:
            root = ET.fromstring(r.read())
    except (OSError, ET.ParseError) as e:
        raise InstallError("could not read Google's Android repository list (%s)" % e)
    for package in root.iter("remotePackage"):
        if package.get("path") != "cmdline-tools;" + pins.CMDLINE_TOOLS_VERSION:
            continue
        for archive in package.iter("archive"):
            if (archive.findtext("host-os") or "") != host_os:
                continue
            complete = archive.find("complete")
            if complete is None:
                continue
            checksum = complete.find("checksum")
            url = complete.findtext("url")
            if checksum is not None and checksum.get("type", "sha1") == "sha1" and url:
                return {"url": SDK_BASE + url, "sha1": checksum.text.strip(), "size": int(complete.findtext("size") or 0)}
    raise InstallError("Google's Android repository lists no command-line tools %s for this computer (%s)"
                       % (pins.CMDLINE_TOOLS_VERSION, host_os))


def install_sdk_tools(sdk=None):
    """The pinned command-line tools into <sdk>/cmdline-tools/<version> (sdk: the found SDK, else env/sdk), next to any
    others there. Returns the sdk folder."""
    sdk = sdk or find_sdk() or SDK_DIR
    if sdkmanager(sdk):
        return sdk
    mine = by_hand("commandlinetools-%s-%s_latest.zip" % ({"windows": "win", "macosx": "mac", "linux": "linux"}[_host()[2]],
                                                          pins.CMDLINE_TOOLS_BUILD))
    event(stage="sdk_tools", title="Unpacking the Android command-line tools (saved by hand)" if mine else "Downloading the Android command-line tools")
    pkg = None if mine else cmdline_tools_package()
    work = tempfile.mkdtemp(prefix="cmdline-tools-")
    try:
        archive = os.path.join(work, "cmdline-tools.zip")
        if mine:
            print("[android-env] using %s, saved by hand (no checksum to compare without the network)" % mine, flush=True)
            shutil.copyfile(mine, archive)
        else:
            download(pkg["url"], archive, "sha1", pkg["sha1"], "Android command-line tools")
        out = os.path.join(work, "x")
        _unzip(archive, out)
        inner = os.path.join(out, "cmdline-tools")
        if not os.path.isdir(inner):
            raise InstallError("the command-line tools archive has an unexpected layout")
        dest = os.path.join(sdk, "cmdline-tools", pins.CMDLINE_TOOLS_VERSION)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        shutil.rmtree(dest, ignore_errors=True)
        shutil.move(inner, dest)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    if not sdkmanager(sdk):
        raise InstallError("the command-line tools were unpacked but sdkmanager is not in them")
    print("[android-env] Android command-line tools: " + sdk, flush=True)
    return sdk


def status():
    return {"env": ENV, "java_home": os.environ.get("JAVA_HOME") or local_java_home() or "", "local_java": local_java_home() or "",
            "sdk": find_sdk() or "", "sdkmanager": sdkmanager() or ""}


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "status"
    try:
        if cmd == "install-jdk":
            print(install_jdk())
        elif cmd == "install-sdk-tools":
            print(install_sdk_tools())
        else:
            print(json.dumps(status(), indent=2))
    except InstallError as e:
        print("android_env.py: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
