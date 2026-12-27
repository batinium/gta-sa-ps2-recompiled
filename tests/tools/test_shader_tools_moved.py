"""tools/shader_tools.py: the shader compilers are set up again after the folder was moved, or after a set-up that was stopped half way."""
import contextlib
import io
import os
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = os.path.normpath(os.path.join(__file__, "..", "..", "..", "tools"))
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)
import shader_tools  # noqa: E402
import toolchain as tc  # noqa: E402


class MovedFolderTest(unittest.TestCase):
    def ensure(self, home, refuse):
        """ensure() on a tree whose cache names `home` as its source; `refuse(cache_there)`: does this configure fail?
        Returns whether the old cache was there at each configure."""
        seen = []
        with tempfile.TemporaryDirectory() as out:
            build = os.path.join(out, "build")
            os.makedirs(os.path.join(build, "bin"))
            cache = os.path.join(build, "CMakeCache.txt")
            with open(cache, "w", encoding="utf-8") as f:
                f.write("CMAKE_HOME_DIRECTORY:INTERNAL=%s\n" % home)
            programs = {n: os.path.join(build, "bin", n) for n in ("glslang", "spirv_cross")}
            for p in programs.values():
                open(p, "w").close()

            def run(cmd, log, name, env=None):
                if "--build" in cmd:
                    return 0
                seen.append(os.path.isfile(cache))
                return 1 if refuse(seen[-1]) else 0

            with mock.patch.multiple(shader_tools, OUT=out, STAMP=os.path.join(out, "stamp.json"), _programs=lambda out=None: programs,
                                     current=lambda: None), \
                    mock.patch.multiple(tc, run_with_progress=run, build_tools=lambda env: {"ninja": "ninja"}, stage=mock.DEFAULT,
                                        macos_compiler_defines=lambda: [], compiler_defines=lambda env: [], bundled_tools=lambda: None,
                                        deps_defines=lambda **k: [], tail=lambda *a: ""), \
                    contextlib.redirect_stdout(io.StringIO()):
                shader_tools.ensure({})
        return seen

    def test_moved_folder_starts_without_the_old_cache(self):
        self.assertEqual(self.ensure("/somewhere/else/tools/shader_tools", lambda there: there), [False])

    def test_bad_cache_is_tried_once_more_without_it(self):
        self.assertEqual(self.ensure(shader_tools.SOURCE, lambda there: there), [True, False])

    def test_good_cache_stays(self):
        self.assertEqual(self.ensure(shader_tools.SOURCE, lambda there: False), [True])


if __name__ == "__main__":
    unittest.main()
