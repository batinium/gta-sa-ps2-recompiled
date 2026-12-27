#!/usr/bin/env python3
"""Tries the AppImage in bare containers of its processor, x86-64 or ARM64 (Docker, --rm, no privileges, no compiler or Python inside).

    python3 tools/appimage_check.py IMAGE.AppImage [--distro arch|debian] [--steps tools,deps,...] [--work DIR]
    python3 tools/appimage_check.py IMAGE.AppImage --rootfs DIR ...     without Docker: DIR, an unpacked system, is / (bubblewrap)

IMAGE is unpacked inside the container with `--appimage-extract` (no FUSE needed) and tools/appimage/container_checks.sh
runs the STEPS on it (see its header). --work: a scratch folder mounted as /work (the data home lives there); default a
temporary one, removed afterwards. Which game it is the image says itself. Only that folder and the image (read-only) are mounted,
and with --iso the disc (read-only): the `loads` step then checks it with the launcher, `game` builds from it, `run` starts the
game. DIR of --rootfs is changed (packages are installed): give a copy, e.g. of `docker export` of ubuntu:24.04. Stops at the first failing step. docs/LINUX.md "AppImage" says what was proven this way.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile

import package_appimage

HERE = os.path.dirname(os.path.abspath(__file__))
IMAGES = {"arch": "archlinux:latest", "debian": "debian:12", "ubuntu": "ubuntu:24.04"}  # SteamOS' stand-in, a plain Debian 12, Ubuntu 24.04
# shots is asked for by name: Debian 12's software Vulkan (lavapipe, LLVM 15) crashes now and then on ARM64 while drawing a page
# (inside libvulkan_lvp; Ubuntu 24.04's draws them): --distro ubuntu --steps tools,launcher,loads,shots
DEFAULT_STEPS = "tools,deps,polluted,launcher,loads,update,build,shaders,sdl,move"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image")
    ap.add_argument("--distro", choices=sorted(IMAGES), help="default: arch, for an ARM64 image debian (Arch has no ARM64 image)")
    ap.add_argument("--steps", default=DEFAULT_STEPS)
    ap.add_argument("--work")
    ap.add_argument("--iso", help="a disc image (.iso or .chd), mounted read-only (the `game` step builds from it)")
    ap.add_argument("--saves", help="a folder with the private test saves, mounted read-only at /saves (the `run` step)")
    ap.add_argument("--cpus", default="", help="docker --cpus for the container")
    ap.add_argument("--rootfs", help="a folder with an unpacked Linux system, used instead of Docker (needs bwrap)")
    a = ap.parse_args()
    if not shutil.which("bwrap" if a.rootfs else "docker"):
        sys.exit("appimage_check: %s is needed" % ("bwrap (bubblewrap)" if a.rootfs else "Docker"))
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="sa-appimage-check-")
    os.makedirs(os.path.join(work, "x", "squashfs-root"), exist_ok=True)  # mounted read-only at /app and /app2; filled below
    image = os.path.abspath(a.image)
    with open(image, "rb") as f:
        arch = {0x3E: "x86_64", 0xB7: "aarch64"}[f.read(20)[18]]  # the ELF header's machine
    distro = a.distro or ("debian" if arch == "aarch64" else "arch")
    steps = a.steps.replace(",", " ")
    # Docker Desktop's x86-64 emulation (Rosetta) refuses the AppImage magic ("AI\2") in bytes 8-10 of the ELF header, which a
    # Linux kernel ignores; a copy with those bytes zeroed is only used here to unpack (the contents are the same)
    script = ("set -e; mkdir -p /work/x && cd /work/x && if [ ! -e /work/x/squashfs-root/AppRun ]; then cp /img/app.AppImage /work/unpack.bin && "
              "chmod +x /work/unpack.bin && printf '\\000\\000\\000' | dd of=/work/unpack.bin bs=1 seek=8 conv=notrunc 2>/dev/null && "
              "/work/unpack.bin --appimage-extract >/dev/null && rm /work/unpack.bin; fi; "
              "sh /checks/container_checks.sh /app %s" % steps)
    root = os.path.join(work, "x", "squashfs-root")
    mounts = [(image, "/img/app.AppImage", "ro"), (os.path.join(HERE, "appimage"), "/checks", "ro"),
              (os.path.join(HERE, "..", "tests", "update"), "/tests-update", "ro"), (work, "/work", ""), (root, "/app", "ro"), (root, "/app2", "ro")]
    env = {k: os.environ[k] for k in ("CMAKE_BUILD_PARALLEL_LEVEL",) if k in os.environ}  # fewer compilers at once: Docker's machine is small
    if a.iso:
        env["DISC"] = "/iso/sa" + os.path.splitext(a.iso)[1].lower()
        mounts.append((os.path.abspath(a.iso), env["DISC"], "ro"))
    if a.saves:
        mounts.append((os.path.abspath(a.saves), "/saves", "ro"))
    if a.rootfs:
        # the system in there has one user (root): apt must not become another one, and packages cannot give files away
        with open(os.path.join(a.rootfs, "etc", "apt", "apt.conf.d", "99-one-user"), "w") as f:
            f.write('APT::Sandbox::User "root";\nDPkg::Path "/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";\n')
        for name in ("chown", "chgrp"):
            stub = os.path.join(a.rootfs, "usr", "local", "bin", name)
            with open(stub, "w") as f:
                f.write("#!/bin/sh\nexit 0\n")
            os.chmod(stub, 0o755)
        cmd = ["bwrap", "--bind", os.path.abspath(a.rootfs), "/", "--dev", "/dev", "--proc", "/proc", "--tmpfs", "/tmp", "--ro-bind", "/etc/resolv.conf",
               "/etc/resolv.conf", "--unshare-user", "--unshare-pid", "--unshare-ipc", "--uid", "0", "--gid", "0", "--die-with-parent", "--clearenv"]
        for name, value in dict(env, PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", HOME="/root").items():
            cmd += ["--setenv", name, value]
        for here, there, how in mounts:
            cmd += ["--ro-bind" if how else "--bind", here, there]
        cmd += ["sh", "-c", script]
    else:
        cmd = ["docker", "run", "--rm", "--platform", "linux/" + package_appimage.ARCHES[arch]["deb"]]
        if a.cpus:
            cmd += ["--cpus", a.cpus]
        for name, value in env.items():
            cmd += ["-e", name + "=" + value]
        for here, there, how in mounts:
            cmd += ["-v", here + ":" + there + (":" + how if how else "")]
        cmd += [IMAGES[distro], "sh", "-c", script]
    print("+ " + " ".join(cmd), flush=True)
    code = subprocess.call(cmd)
    if not a.work:
        shutil.rmtree(work, ignore_errors=True)
    sys.exit(code)


if __name__ == "__main__":
    main()
