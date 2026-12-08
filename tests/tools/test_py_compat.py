#!/usr/bin/env python3
"""tools/tomlread.py (the build's TOML reader), tools/py_compat_check.py (the oldest-Python gate) and the imports of the
tools a player's build runs, under the interpreter that runs this.

    /usr/bin/python3 -m unittest discover -s tests/tools -p test_py_compat.py
"""
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, "tools")
sys.path.insert(0, TOOLS)

import py_compat_check  # noqa: E402
import tomlread  # noqa: E402

try:
    import tomllib  # py-ok: only to compare with, where there is one
except ImportError:
    tomllib = None

# the shapes of the analyzer's output, of game/sa/overrides.toml and of the configs make_config.py writes
SAMPLE = r'''# a comment
top = 1
[general]
input = "a\\b \"c\"" # another
literal = 'C:\x'
empty = []
stubs = [
  "ret0@0x00543FA0", # why
  "free@0x0054D838",
]
single_file_output = false
patch_cop0 = true
n = 0x1F
m = -1_000
f = 2.5
[mmio]
"0x88e488" = "0x1000e020"
[patches]
instructions = [
  { address = "0x1", value = "0x0" },
]
[[jump_tables.table]]
address = "0x10"
entries = [ { index = 0, target = "0x20" } ]
[[jump_tables.table]]
address = "0x30"
entries = []
'''
WANT = {
    "top": 1,
    "general": {"input": 'a\\b "c"', "literal": "C:\\x", "empty": [], "stubs": ["ret0@0x00543FA0", "free@0x0054D838"],
                "single_file_output": False, "patch_cop0": True, "n": 31, "m": -1000, "f": 2.5},
    "mmio": {"0x88e488": "0x1000e020"},
    "patches": {"instructions": [{"address": "0x1", "value": "0x0"}]},
    "jump_tables": {"table": [{"address": "0x10", "entries": [{"index": 0, "target": "0x20"}]},
                              {"address": "0x30", "entries": []}]},
}

# what start.sh, the launcher and a game / phone build import
BUILD_TOOLS = ("android", "bugreport", "build", "deploy", "deps", "device_pack", "doctor", "find_functions", "ios",
               "make_config", "make_icon", "mods", "mod_profiles", "package_mac", "prepare", "recompile",
               "relocate_tables", "report", "rip_disc", "run", "sa_disc", "sa_overlays", "sync_generated",
               "toolchain", "vu1_recomp")


class TomlRead(unittest.TestCase):
    def test_sample(self):
        self.assertEqual(tomlread.loads(SAMPLE), WANT)
        self.assertEqual(tomlread.loads(SAMPLE.replace("\n", "\r\n")), WANT)

    def test_refuses(self):
        for bad in ('a = """x"""', "a = 1979-05-27", "a = [1", "a = 1\na = 2", "a = 1 2", "[t", 'a = "x'):
            with self.assertRaises(ValueError, msg=bad):
                tomlread.loads(bad)

    @unittest.skipUnless(tomllib, "no tomllib before Python 3.11")
    def test_as_tomllib(self):
        texts = [SAMPLE]
        for name in ("overrides.toml", "sa.toml"):
            with open(os.path.join(ROOT, "game", "sa", name), encoding="utf-8") as f:
                texts.append(f.read())
        for text in texts:
            self.assertEqual(tomlread.loads(text), tomllib.loads(text))


class OldPython(unittest.TestCase):
    def test_gate_sees_new_features(self):
        src = ("import tomllib\nfrom datetime import UTC\nimport hashlib\nhashlib.file_digest\n"
               "def f(a: int | None): return 'x'.removeprefix(a)\nzip([], strict=True)\n"
               "import graphlib  # py-ok: said so\n")
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "new.py")
            with open(path, "w", encoding="utf-8") as f:
                f.write(src)
            lines = {n for n, _ in py_compat_check.check(path, set())}
        self.assertEqual(lines, {1, 2, 4, 5, 6})

    def test_build_tools_import(self):
        # -I as tools/toolchain.py starts them
        code = "import sys; sys.path.insert(0, sys.argv[1]); [__import__(n) for n in sys.argv[2:]]"
        r = subprocess.run([sys.executable, "-I", "-B", "-c", code, TOOLS] + list(BUILD_TOOLS), cwd=ROOT,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
        self.assertEqual(r.returncode, 0, r.stdout)


if __name__ == "__main__":
    unittest.main()
