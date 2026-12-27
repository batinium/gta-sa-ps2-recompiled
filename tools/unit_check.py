"""Builds tests/NAME/check.cpp with the system C++ compiler (CXX, else clang++) against the renderer's headers and runs it: no game, no disc.
Used by the small tools that have one such check (tools/interp_pair_check.py, ...)."""
import os
import subprocess
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def run_unit_check(name, args=()):
    gs = os.path.join(ROOT, "third_party", "PS2Recomp", "ps2xRuntime", "src", "lib", "gs")
    with tempfile.TemporaryDirectory(prefix=name + "_") as tmp:
        out = os.path.join(tmp, "check")
        built = subprocess.run([os.environ.get("CXX", "clang++"), "-O2", "-std=c++20", "-I", gs,
                                os.path.join(ROOT, "tests", name, "check.cpp"), "-o", out])
        return built.returncode or subprocess.run([out, *args]).returncode
