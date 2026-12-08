"""The hash of a file, read in 1 MB blocks (standard library only, no side effects on import): the Python home for
`sha256 of a file` (tools/codeindex.py HOMES). The C++ side has src/util/sha256.h.

    filehash.file_hash(path)            hex SHA-256
    filehash.file_hash(path, "sha1")    any hashlib name
"""
import hashlib


def file_hash(path, algo="sha256"):
    """Hex digest of the file at path (hashlib algorithm name), read in 1 MB blocks."""
    h = hashlib.new(algo)
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()
