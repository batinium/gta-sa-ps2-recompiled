#!/usr/bin/env python3
"""src/util/env.h, desktop headless (tests/env_switch/env_switch_check.cpp): builds the check with this computer's C++
compiler (env.h only: no SDL, no game) and runs it once. Every sa_env rule is compared with the open-coded parser it
replaced, for unset, "" and awkward values ("00", "0x", " 0", "false", "legacy" ...).

    python3 tools/env_switch_check.py

Exits non-zero on a failure.
"""
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402



def main():
    work = tempfile.mkdtemp(prefix="env_switch_")
    try:
        exe = headless.build_test("env_switch_check", ["tests/env_switch/env_switch_check.cpp"], "check", out_dir=work,
                                  flags=headless.FLAGS + ("-Wextra", "-Werror"), incremental=False)
        env = dict(os.environ)
        env.pop("SA_ENVCHECK", None)
        env.pop("SA_ENVCHECK_UNSET_A", None)
        return subprocess.run([exe], env=env).returncode
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
