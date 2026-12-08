"""tools/shaderc.py: the shader list read from the CMake files (the compile itself is the "shaders" gate)."""
import os
import sys
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(REPO, "tools"))
import shaderc  # noqa: E402


class ShaderListTest(unittest.TestCase):
    def parse(self, text):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "CMakeLists.txt")
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            return shaderc.render_shaders(path)

    def test_foreach_range_and_comments(self):
        shaders = self.parse("function(sa_shader source entry profile name header)\nendfunction()\n"
                             "sa_shader(a.hlsl vs_main vs_5_0 kA a_vs.h)\n"
                             "# sa_shader(commented.hlsl ps_main ps_5_0 kC c.h)\n"
                             "foreach(mode RANGE 0 2)\n"
                             "    sa_shader(b.hlsl ps_main ps_5_0 kB${mode} b${mode}.h MODE=${mode} X=1)\n"
                             "endforeach()\n"
                             "sa_shader(c.hlsl ps_x ps_5_0 kC c.h)\n")
        self.assertEqual([s.header for s in shaders], ["a_vs.h", "b0.h", "b1.h", "b2.h", "c.h"])
        self.assertEqual(shaders[2].defines, ["MODE=1", "X=1"])
        self.assertEqual(shaders[0].stage, "vert")
        self.assertEqual(shaders[1].stage, "frag")
        self.assertEqual(shaders[1].spirv_name, "kB0_spv")
        self.assertEqual(shaders[1].msl_name, "kB0_msl")

    def test_unexpanded_variable_is_an_error(self):
        with self.assertRaises(ValueError):
            self.parse("sa_shader(a.hlsl ps_main ps_5_0 k${x} a.h)\n")

    def test_repository_list(self):
        shaders = shaderc.all_shaders()
        headers = [(s.group, s.header) for s in shaders]
        self.assertEqual(len(headers), len(set(headers)), "two shaders write the same header")
        for s in shaders:
            self.assertTrue(os.path.isfile(s.source), s.source)
        self.assertIn(("render", "present_ps.h"), headers)
        ui = [s for s in shaders if s.group == "launcher"]
        self.assertEqual([s.header_for("msl") for s in ui], ["ui_vs.msl.h", "ui_ps.msl.h"])
        self.assertEqual([s.spirv_env for s in ui], ["vulkan1.1", "vulkan1.1"])


if __name__ == "__main__":
    unittest.main()
