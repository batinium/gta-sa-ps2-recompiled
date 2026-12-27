#!/usr/bin/env python3
"""Prepare an offline JSON record for two exact, reviewed redistributable source archives.

Run with --help for the arguments. The inputs stay untouched. Its only output is
disctailor-<base SHA-256>.json, which does not sign, upload or authorize an update.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tarfile
import tempfile

from bundled import safe_name
from filehash import file_hash
from package_source import game_data


# Bully and Stories export their own version file and a copy at VERSION,
# which the desktop source updater independently checks on activation.
PROJECT_VERSION = {"sa": "VERSION", "bully": "games/bully/VERSION.txt",
                   "stories": "games/stories/VERSION", "disctailor": "VERSION"}
PROJECTS = tuple(PROJECT_VERSION)
MAX_ARCHIVE = 1 << 30  # matches the desktop update download limit
MAX_SOURCE = 2 << 30
MAX_MEMBERS = 250000
HEADER_BYTES = 32774  # enough for the packaging check's CD001 and ELF probes
HEX = re.compile(r"[0-9a-fA-F]{64}")
REPO = re.compile(r"[A-Za-z0-9-]+/[A-Za-z0-9_.-]+")
ASSET_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,219}")
VERSION = re.compile(r"v?(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?")
REQUIRED = ("VERSION", "CMakeLists.txt", "tools/build.py", "launcher/CMakeLists.txt", "start.sh")
PRIVATE_PART = re.compile(r"(?i)(?:\.git|\.env|__pycache__|mc[01](?:_.*)?|"
                          r"(?:SLUS|SLES|SCUS|SCES|SLPM|SLPS)[_.-].*|(?:sa|vcs|bully|launcher)\.ini)")
BINARY_SUFFIX = re.compile(r"(?i)\.(?:bin|exe|dll|so|dylib|lib|a|o|obj|aab|appimage|dmg|"
                           r"iospack|storiespack|keystore|jks|p8|p12|pem|mobileprovision|log)$")
PACKED_MAGIC = (b"PK\x03\x04", b"PK\x05\x06", b"\x1f\x8b", b"\xfd7zXZ\x00",
                b"7z\xbc\xaf\x27\x1c", b"Rar!", b"\x28\xb5\x2f\xfd")
PROGRAM_MAGIC = (b"\x7fELF", b"MComprHD", b"MZ", b"\xfe\xed\xfa\xce", b"\xfe\xed\xfa\xcf",
                 b"\xce\xfa\xed\xfe", b"\xcf\xfa\xed\xfe", b"\x00asm")
TEMPLATE = "docs/icon-pack-template.zip"  # the SA export's original redistributable icon template
PRIVATE_ROOTS = {"internal", ".claude", "build", "deps", "bundled", "python", "disc", "gamefiles", "mods",
                 "logs", "crashes", "captures", "reports", "screenshots", "recordings", "out"}
# These private paths describe the combined source tree and never enter a game export.
# The complete per-file export allowlist remains private and is checked by the exporter.
PRIVATE_EXPORT_PATHS = {"docs/agent_rules_helpers.md",
                        "tools/check_internal_docs.py", "tools/launcher_qol_check.py"}
PRIVATE_EXPORT_DIRS = ("docs/trailer/", "tools/trailer/", "tests/launcher_qol/", "tests/desktop_packaging/")
VIDEO_SUFFIXES = (".mp4", ".mov", ".mkv", ".webm")
GENERATED_SUPPORT_FILES = {"tools/generated_command.txt", "tools/generated_command_check.py"}


def source_export_private(path, project):
    """Reject known private export paths, generated directories and foreign title metadata."""
    path = path.lower()
    parts = path.split("/")
    root = parts[0]
    if (root in PRIVATE_ROOTS or root.startswith("build_") or any(PRIVATE_PART.fullmatch(p) for p in parts)
            or (path not in GENERATED_SUPPORT_FILES and any(p.startswith("generated") for p in parts))
            or path in PRIVATE_EXPORT_PATHS or any((path + "/").startswith(d) for d in PRIVATE_EXPORT_DIRS)):
        return True
    # Accept only the selected export. An unknown title must stay private
    # without naming unreleased projects in this redistributable helper.
    if root == "games" and len(parts) > 1 and parts[1] != project:
        return True
    if path.startswith("tools/games/") and path != "tools/games/" + project + ".json":
        return True
    # Some existing exports carry old gameplay clips. This source-only helper
    # must not create another redistributable artifact containing them.
    return path == "docs/media" or path.startswith("docs/media/") or path.endswith(VIDEO_SUFFIXES)


def source_release_version(text):
    """Canonical semantic tag text and ordering key, limited to the updater's tag alphabet."""
    if len(text) > 100:
        raise ValueError("release version is too long")
    match = VERSION.fullmatch(text)
    if not match:
        raise ValueError("expected a major.minor.patch release version, optionally with a prerelease")
    major, minor, patch, suffix = match.groups()
    fields = suffix.split(".") if suffix else []
    if any(p.isdigit() and len(p) > 1 and p.startswith("0") for p in fields):
        raise ValueError("a numeric prerelease field cannot have a leading zero")
    order = tuple((0, int(p)) if p.isdigit() else (1, p) for p in fields)
    return (text[1:] if text.startswith("v") else text), (int(major), int(minor), int(patch), not suffix, order)


def source_input_stat(path):
    details = path.lstat()
    if not stat.S_ISREG(details.st_mode) or not 0 < details.st_size <= MAX_ARCHIVE:
        raise ValueError("expected a nonempty regular file of at most 1 GiB: " + path.name)
    return details.st_dev, details.st_ino, details.st_size, details.st_mtime_ns, details.st_ctime_ns


def source_input_record(path, expected=None):
    check = source_input_stat(path)
    digest = file_hash(path)
    if source_input_stat(path) != check or (expected is not None and digest != expected.lower()):
        raise ValueError("input changed or does not match its expected SHA-256: " + path.name)
    return {"name": path.name, "bytes": check[2], "sha256": digest}, check


def inspect_delta_source(path, project, repository, version):
    """Inspect tar members without extracting or executing any of them."""
    descriptor = "tools/games/" + project + ".json"
    versions = tuple(dict.fromkeys(("VERSION", PROJECT_VERSION[project])))
    identity_files = set(versions) | {descriptor}
    required = set(REQUIRED) | identity_files
    prefix, members, identity, expanded = None, set(), {}, 0
    with tarfile.open(path, "r|gz") as archive:
        for member in archive:
            name = member.name
            if not safe_name(name) or any(ord(c) < 32 or ord(c) == 127 for c in name):
                raise ValueError("unsafe archive path")
            top, _, relative = name.partition("/")
            if prefix is None:
                prefix = top
            if (top != prefix or name.casefold() in members or len(members) >= MAX_MEMBERS
                    or (not relative and not member.isdir())):
                raise ValueError("expected one source directory with unique paths")
            members.add(name.casefold())
            if not relative:
                continue
            if source_export_private(relative, project) or BINARY_SUFFIX.search(relative):
                raise ValueError("archive includes private data, game content or a binary: " + relative)
            if member.isdir():
                continue
            if not member.isfile() or member.issparse() or member.mode & 0o7000:
                raise ValueError("source archive entries must be plain files or directories: " + relative)
            expanded += member.size
            if expanded > MAX_SOURCE:
                raise ValueError("source archive expands past the safety limit")
            limit = 128 * 1024 if relative == descriptor else 4096
            if relative in identity_files and member.size > limit:
                raise ValueError("source identity file is too large: " + relative)
            with archive.extractfile(member) as source:
                sample = source.read(128 * 1024 if relative == descriptor else HEADER_BYTES)
                if sample.startswith(PACKED_MAGIC):
                    # Permit just the exact support archive distributed with the source tool.
                    reference = Path(__file__).resolve().parents[1] / TEMPLATE
                    if (relative != TEMPLATE or not reference.is_file() or member.size != reference.stat().st_size
                            or hashlib.sha256(sample + source.read()).hexdigest() != file_hash(reference)):
                        raise ValueError("source archive contains an unknown nested archive: " + relative)
            if game_data(relative, sample) or sample.startswith(PROGRAM_MAGIC):
                raise ValueError("archive includes game content or an executable: " + relative)
            if relative in required:
                identity[relative] = sample if relative in identity_files else b""
    missing = sorted(required - identity.keys())
    if missing:
        raise ValueError("archive lacks required source files: " + ", ".join(missing))
    for name in versions:
        declared = identity[name].decode("utf-8").splitlines()
        if not declared or source_release_version(declared[0].strip())[0] != version:
            raise ValueError("archive " + name + " does not match the requested version")
    data = json.loads(identity[descriptor])
    if not isinstance(data, dict) or data.get("id") != project or data.get("repository") != repository:
        raise ValueError("archive project ID or repository does not match")


def verify_delta_reconstruction(zstd, base, patch, full):
    """Bound output to approved full length and compare the reconstructed archive bytes."""
    digest = hashlib.sha256()
    left = full["bytes"]
    cmd = [zstd, "-d", "-q", "-c", "-M1024", "--patch-from=" + str(base), "--", str(patch)]
    with subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as child:
        while left:
            block = child.stdout.read(min(left, 1 << 20))
            if not block:
                break
            digest.update(block)
            left -= len(block)
        excess = child.stdout.read(1)
        if excess:
            child.kill()
        if child.wait() or excess or left or digest.hexdigest() != full["sha256"]:
            raise ValueError("the patch does not reconstruct the exact full source archive")


def source_delta_metadata(project, repository, base_version, version, base, patch, full, base_sha256, full_sha256):
    """Check exact source inputs and return the compatible release record."""
    if project not in PROJECTS or not REPO.fullmatch(repository) or ".." in repository or repository.split("/")[1] in (".", "-"):
        raise ValueError("invalid project ID or repository slug")
    if not HEX.fullmatch(base_sha256) or not HEX.fullmatch(full_sha256):
        raise ValueError("base and full SHA-256 must be independently supplied as 64 hexadecimal characters")
    base_version, base_order = source_release_version(base_version)
    version, target_order = source_release_version(version)
    if target_order <= base_order:
        raise ValueError("the target version must be newer than the base version")

    base, patch, full = (Path(p).absolute() for p in (base, patch, full))
    if not all(p.name.endswith(".tar.gz") and ASSET_NAME.fullmatch(p.name) and ".." not in p.name for p in (base, full)):
        raise ValueError("base and full must be .tar.gz source archives with safe names")
    base_data, base_stat = source_input_record(base, base_sha256)
    full_data, full_stat = source_input_record(full, full_sha256)
    patch_data, patch_stat = source_input_record(patch)
    expected_name = "source-%s-%s-%d.tar.gz.zst" % (base_data["sha256"], full_data["sha256"], full_data["bytes"])
    if patch_data["name"] != expected_name:
        raise ValueError("expected a patch named " + expected_name)
    if patch_data["bytes"] >= full_data["bytes"]:
        raise ValueError("the patch must be smaller than the full archive")

    inspect_delta_source(base, project, repository, base_version)
    inspect_delta_source(full, project, repository, version)
    zstd = shutil.which("zstd")
    if not zstd:
        raise ValueError("zstd is required to verify reconstruction")
    verify_delta_reconstruction(zstd, base, patch, full_data)
    if any(source_input_stat(p) != expected for p, expected in ((base, base_stat), (patch, patch_stat), (full, full_stat))):
        raise ValueError("a source delta input changed during verification")

    return {"schema": 1, "project": project, "repository": repository, "version": version,
            "base": {"version": base_version, "bytes": base_data["bytes"], "sha256": base_data["sha256"]},
            "full": full_data, "delta": {"algorithm": "zstd-patch-from", **patch_data}}


def write_source_delta_record(out, metadata):
    """Atomically add the companion file without overwriting an existing object."""
    out = Path(out)
    destination = out / ("disctailor-" + metadata["base"]["sha256"] + ".json")
    fd, temporary = tempfile.mkstemp(prefix=".source-delta-", dir=out)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            json.dump(metadata, stream, indent=2)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
        os.link(temporary, destination)
    finally:
        os.unlink(temporary)
    return destination


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", required=True, choices=PROJECTS)
    for name in ("repository", "base-version", "version", "base", "patch", "full", "base-sha256", "full-sha256", "out"):
        parser.add_argument("--" + name, required=True)
    args = vars(parser.parse_args())
    out = args.pop("out")
    try:
        print(write_source_delta_record(out, source_delta_metadata(**args)))
    except (OSError, ValueError, tarfile.TarError) as error:
        parser.exit(1, "source delta: %s\n" % error)


if __name__ == "__main__":
    main()
