#!/usr/bin/env python3
"""Fixture for tests/tools/test_helper_tools.py (never run)."""
import hashlib

CHUNK = 0x10000


def sha256_file(path):
    """Hex SHA-256 of a file, read in chunks."""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            b = f.read(CHUNK)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


class Reader:
    # the whole file as text
    def slurp(self, path):
        with open(path, encoding="utf-8") as f:
            return f.read()
