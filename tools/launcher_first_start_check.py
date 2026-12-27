#!/usr/bin/env python3
"""Headless check of the launcher's packaged Python search. No Python installation is invoked."""
import os
import subprocess
import tempfile

import headless


def main():
    scratch = os.path.join(headless.ROOT, "build", "scratch")
    os.makedirs(scratch, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="first-start-", dir=scratch) as fixture:
        exe = headless.build_test("launcher_first_start", ["tests/launcher_first_start/python_search.cpp"],
                                  out_dir=fixture, includes=("launcher",), incremental=False)
        return subprocess.call([exe, fixture])


if __name__ == "__main__":
    raise SystemExit(main())
