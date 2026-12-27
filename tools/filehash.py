"""The hash of a file, read in 1 MB blocks (standard library only, no side effects on import): the Python home for
`sha256 of a file` (tools/codeindex.py HOMES). The C++ side has src/util/sha256.h.

    filehash.file_hash(path)            hex SHA-256
    filehash.file_hash(path, "sha1")    any hashlib name
"""
import hashlib
import os
import re


def path_or_fd(path):
    """Android grants the open document, not permission to reopen its name."""
    if os.name == "posix":
        name = os.fspath(path)
        if isinstance(name, str) and name.startswith("/proc/self/fd/"):
            match = re.fullmatch(r"/proc/self/fd/(0|[1-9][0-9]{0,9})", name)
            if match and int(match[1]) <= 0x7fffffff:
                return int(match[1])
    return path


def file_hash(path, algo="sha256"):
    """Hex digest of the file at path (hashlib algorithm name), read in 1 MB blocks."""
    h = hashlib.new(algo)
    source = path_or_fd(path)
    if isinstance(source, int):
        # The phone passes the raw ISO or CHD on stdin. dup() shares its offset
        # with the disc reader, so read from byte zero without moving it.
        offset = 0
        while block := os.pread(source, 1 << 20, offset):
            h.update(block)
            offset += len(block)
    else:
        with open(path, "rb") as f:
            for block in iter(lambda: f.read(1 << 20), b""):
                h.update(block)
    return h.hexdigest()
