"""Local disc provenance and integrity for generated code.

The converter stamp decides source compatibility. This sidecar records the
disc and conversion options separately from the native compiler's build cache.
"""
from contextlib import contextmanager
import errno
import json
import os
import re
import shutil
import stat
import tempfile
import uuid

import filehash
import file_swap
from sync_generated import main as sync_generated_files

NAME = "local_codepack.json"
STAMP_NAME = "recompile_stamp.json"
PENDING = "local_codepack.pending"  # interrupted by an older version
OWNER = ".codepack-transaction-v1"
PREVIOUS = ".local_codepack_previous"
SNAPSHOT = ".local_codepack_snapshot"
RETIRED = ".local_codepack_retired"  # fixed retirement path in the earlier format
DISPOSABLE = ".local_codepack_disposable-"
OWNER_CONTENT = b"local-codepack-v1"
MANAGED = ("ee", "vu1", "overlays", "relocate_tables.json", NAME, STAMP_NAME)
FORMAT = 1
PARTS = MANAGED[:-2]
SA_OPTIONS = ("SA_RENDERLISTS_WIDE", "SA_LOADEDVEH_WIDE", "SA_CARGRP_WIDE", "SA_CARMODS_WIDE",
              "SA_RELOCATE_TABLES", "SA_RELOCATE_IDS", "SA_ID_EXTRA", "SA_TXD_EXTRA", "SA_COL_EXTRA",
              "SA_IPL_EXTRA", "SA_OVERLAY_PINNED_STUBS")
COMMON_OPTIONS = ("HCTP_VU1_RANGES", "PS2X_RECOMP_NO_RESTRICT", "PS2X_RECOMP_FULL_PC")
DIGEST = re.compile(r"[0-9a-f]{64}")


def conversion_options(title):
    """Explicit output-affecting overrides, scoped to the title that uses them."""
    names = COMMON_OPTIONS + (SA_OPTIONS if title == "sa" else ())
    return {name: os.environ[name] for name in names if name in os.environ}


# The publication-only migration changed the scripts included in converter
# fingerprints. Permit exactly these transitions for pre-sidecar builds.
# Any subsequent input change retires the exception automatically.
LEGACY_CONVERTERS = {
    "fc4c8d99603ca7352185a85b0249721cc804fe2f": "4f9501d27cb81260c794979afdd9988efa2b7fc1",
    "81a2ffee30913a26b877914b7d027e0b5bb4e88f5e1f33f78b17348c8beb0fb6":
        "a3f10612f780bd79aaaf64fa628d3512e767de2c17aa907e1e5af03959effcac",
    "61a9f255971f941190b7c90b9658b68c06461967": "d8464c26333a4b59288fec480a4ce2ea54e58983",
    "aa7523bc3ced46ead7b7dd770679d90932b5a117": "fade409c60f7bca2470c9c64e624eeaa3d7f89ae",
}


def converter_matches(root, stamp, current, disc):
    old = stamp.get("inputs")
    return isinstance(old, str) and (old == current or (
        not disc and LEGACY_CONVERTERS.get(old) == current and not os.path.lexists(os.path.join(root, NAME))))


def stamp_revision(stamp):
    try:
        return int(stamp.get("revision", 0))
    except (TypeError, ValueError, OverflowError):
        return -1


def stat_identity(path, follow=True):
    st = os.stat(filehash.path_or_fd(path)) if follow else os.stat(path, follow_symlinks=False)
    if not stat.S_ISREG(st.st_mode):
        raise OSError("not a regular file: " + os.fspath(path))
    return [st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns]


def digest_record(path, previous=None, follow=True):
    key = stat_identity(path, follow)
    old = previous if isinstance(previous, dict) else {}
    digest = old.get("sha256")
    if not (old.get("stat") == key and isinstance(digest, str) and DIGEST.fullmatch(digest)):
        digest = filehash.file_hash(path)
        if stat_identity(path, follow) != key:
            raise OSError("file changed while hashing: " + os.fspath(path))
    return {"stat": key, "sha256": digest}


def codepack_inventory(root, previous=None):
    """Hash converted outputs, reusing digests for unchanged local files."""
    previous = previous or {}
    out = {}

    def add(path):
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        out[rel] = digest_record(path, previous.get(rel), follow=False)

    def walk_error(error):
        raise error

    for part in PARTS:
        path = os.path.join(root, part)
        if os.path.islink(path):
            raise OSError("symbolic link in converted outputs: " + path)
        if part == "relocate_tables.json" and os.path.lexists(path):
            add(path)
        elif os.path.isdir(path):
            for folder, dirs, names in os.walk(path, onerror=walk_error):
                if any(os.path.islink(os.path.join(folder, name)) for name in dirs):
                    raise OSError("symbolic link in converted outputs: " + folder)
                for name in names:
                    add(os.path.join(folder, name))
        elif os.path.lexists(path):
            raise OSError("expected a converted output directory: " + path)
    return out


def read_codepack(root):
    path = os.path.join(root, NAME)
    try:
        if os.path.islink(path):
            return None
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        return data if isinstance(data, dict) else None
    except (OSError, ValueError):
        return None


def conversion_disc(root, path, title):
    """Capture the disc before extraction. A content digest survives renames and copies."""
    data = read_codepack(root) or {}
    stamp_path = os.path.join(root, STAMP_NAME)
    try:
        with open(stamp_path, encoding="utf-8") as f:
            stamp = json.load(f)
    except (OSError, ValueError):
        stamp = {}
    stamped_title = stamp.get("game") if isinstance(stamp, dict) else None
    if not data.get("title") and not stamped_title and isinstance(stamp, dict) and stamp.get("inputs"):
        # Before explicit title keys, Stories only omitted VCS. SA has a
        # file inventory and revision. Never reuse that folder for a sibling.
        stamped_title = "sa" if "files" in stamp or "revision" in stamp else "vcs"
    for owner in (data.get("title"), stamped_title):
        if isinstance(owner, str) and owner and owner != title:
            raise OSError("the generated code folder belongs to " + owner + ": " + os.fspath(root))
    return digest_record(path, data.get("disc"))


def codepack_workspace(path, create=False):
    """Never treat an unrelated directory as an interrupted publication."""
    if create:
        if os.path.lexists(path):
            raise FileExistsError("codepack transaction directory already exists: " + path)
        stage = tempfile.mkdtemp(prefix=DISPOSABLE, dir=os.path.dirname(path))
        try:
            with open(os.path.join(stage, OWNER), "xb") as f:
                f.write(OWNER_CONTENT)
            os.replace(stage, path)
        finally:
            if os.path.isdir(stage):
                shutil.rmtree(stage)
        return
    marker = os.path.join(path, OWNER)
    if os.path.islink(path) or os.path.islink(marker) or not os.path.isfile(marker):
        raise OSError("unrecognized codepack transaction directory: " + path)
    with open(marker, "rb") as f:
        if f.read(32) != OWNER_CONTENT:
            raise OSError("invalid codepack transaction marker: " + path)


def purge_disposable_codepack(path):
    """Keep the ownership marker until all payload has been removed."""
    try:
        codepack_workspace(path)
        with os.scandir(path) as entries:
            for entry in entries:
                if entry.name == OWNER:
                    continue
                if entry.is_dir(follow_symlinks=False):
                    shutil.rmtree(entry.path)
                else:
                    os.unlink(entry.path)
        os.unlink(os.path.join(path, OWNER))
        os.rmdir(path)
    except OSError:
        pass  # Unowned paths stay untouched. Owned payload can be retried later.


def discard_codepack_scratch(root, name):
    path = os.path.join(root, name)
    if os.path.lexists(path):
        codepack_workspace(path)
        trash = os.path.join(root, DISPOSABLE + uuid.uuid4().hex)
        os.replace(path, trash)
        purge_disposable_codepack(trash)


@contextmanager
def codepack_lock(root, scratch=None):
    """Serialize publishers for this output and for the converter's existing scratch directory."""
    folders = [root] if scratch is None else [root, scratch]
    for folder in folders:
        os.makedirs(folder, exist_ok=True)
    try:
        with file_swap.Lock(folders):
            recover_codepack(root)
            yield
    except file_swap.Busy as error:
        raise OSError("another conversion is using this codepack or its build directory: " + str(error)) from error


def copy_codepack_set(source, target):
    """Keep large prior output files on the same inode, with independent mutable metadata."""
    for part in MANAGED:
        old, new = (os.path.join(folder, part) for folder in (source, target))
        if os.path.islink(old):
            raise OSError("symbolic link in converted outputs: " + old)
        if os.path.isdir(old) and part in PARTS[:3]:
            with os.scandir(old) as files:
                os.mkdir(new)
                for entry in files:
                    if not entry.is_file(follow_symlinks=False):
                        raise OSError("invalid converted output: " + entry.path)
                    dest = os.path.join(new, entry.name)
                    try:
                        os.link(entry.path, dest)
                    except OSError as exc:
                        if exc.errno not in (errno.EPERM, errno.EACCES, errno.ENOTSUP, errno.EXDEV, errno.ENOSYS):
                            raise
                        # FAT and some removable drives do not support hard links.
                        shutil.copy2(entry.path, dest)
        elif os.path.isfile(old) and part not in PARTS[:3]:
            shutil.copy2(old, new)
        elif os.path.lexists(old):
            raise OSError("invalid converted output: " + old)


def recover_codepack(root):
    """Recover the prior set while keeping the snapshot intact until recovery finishes."""
    for name in os.listdir(root):
        if name.startswith(DISPOSABLE):
            purge_disposable_codepack(os.path.join(root, name))
    discard_codepack_scratch(root, RETIRED)
    discard_codepack_scratch(root, SNAPSHOT)
    previous = os.path.join(root, PREVIOUS)
    if not os.path.lexists(previous):
        return
    if os.path.islink(previous) or not os.path.isdir(previous):
        raise OSError("invalid prior codepack: " + previous)
    stage = os.path.join(root, SNAPSHOT)
    codepack_workspace(stage, create=True)
    codepack_workspace(previous)
    copy_codepack_set(previous, stage)
    for part in MANAGED:
        path = os.path.join(root, part)
        if os.path.isdir(path) and not os.path.islink(path):
            shutil.rmtree(path)
        elif os.path.lexists(path):
            os.unlink(path)
        restored = os.path.join(stage, part)
        if os.path.lexists(restored):
            os.replace(restored, path)
    finish_publish(root)
    discard_codepack_scratch(root, SNAPSHOT)


def begin_publish(root, disc, identity):
    """Retain recoverable prior output before modifying any published file."""
    if stat_identity(disc) != identity["stat"]:
        raise OSError("the disc changed during conversion: " + os.fspath(disc))
    os.makedirs(root, exist_ok=True)
    stage = os.path.join(root, SNAPSHOT)
    codepack_workspace(stage, create=True)
    copy_codepack_set(root, stage)
    os.replace(stage, os.path.join(root, PREVIOUS))
    try:
        os.unlink(os.path.join(root, STAMP_NAME))
    except FileNotFoundError:
        pass


def sync_parts(root, fresh, disc, identity):
    """Merge staged directories, preserving timestamps for identical output."""
    begin_publish(root, disc, identity)
    for part, folder in fresh.items():
        dest = os.path.join(root, part)
        if os.path.isdir(folder) or os.path.isdir(dest):
            os.makedirs(folder, exist_ok=True)  # optional parts may no longer be generated
            sync_generated_files(folder, dest)


def codepack_interrupted(root):
    return any(os.path.lexists(os.path.join(root, marker)) for marker in (PREVIOUS, PENDING))


def finish_publish(root):
    """Retire the backup atomically before unlinking its contents."""
    pending = os.path.join(root, PENDING)
    if os.path.lexists(pending):
        os.unlink(pending)
    codepack_workspace(os.path.join(root, PREVIOUS))
    discard_codepack_scratch(root, PREVIOUS)


def save_codepack(root, title, converter, disc):
    """Publish metadata ahead of the converter stamp."""
    old = read_codepack(root) or {}
    previous = old.get("files")
    files = codepack_inventory(root, previous if isinstance(previous, dict) else None)
    if "ee/register_functions.cpp" not in files:
        raise OSError("the converted code has no function registry")
    data = {"format": FORMAT, "title": title, "converter": converter, "disc": disc,
            "options": conversion_options(title), "files": files}
    write_codepack_sidecar(root, data)


def write_codepack_sidecar(root, data):
    fd, tmp = tempfile.mkstemp(prefix=NAME + ".", dir=root)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(data, f, sort_keys=True, separators=(",", ":"))
        os.replace(tmp, os.path.join(root, NAME))
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)


def why_codepack_stale(root, title, converter, disc=None):
    """Check disc provenance and output integrity after verifying the converter stamp."""
    if codepack_interrupted(root):
        return "the previous local conversion was interrupted"
    data = read_codepack(root)
    if data is None:
        if os.path.lexists(os.path.join(root, NAME)):
            return "the local codepack metadata is unreadable"
        if disc:
            return "the old generated code has no verified disc identity"
        if conversion_options(title):
            return "the old conversion did not record its options"
        return None
    if data.get("format") != FORMAT or data.get("title") != title or data.get("converter") != converter:
        return "the local codepack belongs to another title or converter"
    if data.get("options") != conversion_options(title):
        return "the conversion options changed"
    recorded_disc = data.get("disc")
    if disc:
        digest = recorded_disc.get("sha256") if isinstance(recorded_disc, dict) else None
        if not isinstance(digest, str) or not DIGEST.fullmatch(digest):
            return "the old generated code has no verified disc identity"
        try:
            if digest_record(disc, recorded_disc)["sha256"] != digest:
                return "the selected disc does not match the local codepack"
        except OSError:
            return "the selected disc could not be verified"
    old = data.get("files")
    if not isinstance(old, dict) or "ee/register_functions.cpp" not in old:
        return "the local codepack inventory is missing"
    try:
        current = codepack_inventory(root, old)
        if set(current) != set(old) or any(current[p]["sha256"] != old[p].get("sha256") for p in current):
            return "the local codepack output changed"
    except (OSError, AttributeError, TypeError):
        return "the local codepack output cannot be verified"
    # Retiring the rollback hardlinks changes ctime. Refresh memoized stats
    # only after checking every digest, and never race another publisher.
    if old != current:
        try:
            with file_swap.Lock([root]):
                if not codepack_interrupted(root) and read_codepack(root) == data:
                    data["files"] = current
                    write_codepack_sidecar(root, data)
        except (OSError, file_swap.Busy):
            pass  # a read-only tree can still use verified output
    return None


def ensure_generated(tc, converter, title, root, force, conditional, convert):
    """Resolve explicit requests first, and discover a disc only for actual conversion."""
    if codepack_interrupted(root) and os.path.lexists(os.path.join(root, PREVIOUS)):
        try:
            with codepack_lock(root):
                pass  # recovery is performed under the output lock
        except OSError as error:
            tc.fail(str(error), "recompiler_failed")
    if force is None and conditional is None:
        if codepack_interrupted(root):
            tc.fail("the previous local conversion was interrupted; retry with --recompile-if-needed", "recompiler_failed")
        explicit = tc.requested_iso()
        if explicit:
            why = converter.why_recompile(title, root, disc=explicit)
            if why:
                tc.fail(why + ". Use --recompile-if-needed to rebuild for the selected disc", "recompiler_failed")
        return explicit
    if force is not None:
        iso = tc.find_iso(force or None)
        why = "asked for"
    else:
        iso = tc.requested_iso(conditional)
        why = converter.why_recompile(title, root, disc=iso)
        if not why:
            if not iso and not (read_codepack(root) or {}).get("disc"):
                print("[build] using existing generated code with unknown disc provenance")
            print("[build] generated code is current: no recompile")
            return iso
        if not iso:
            iso = tc.find_iso()
    print("[build] recompiling: " + why)
    try:
        convert(iso)
    except OSError as error:
        tc.fail(str(error), "recompiler_failed")
    return iso
