"""tools/toolchain.py drop_foreign_cache: a build folder whose source folder was renamed sets itself up again."""
import io
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
import toolchain  # noqa: E402


class MovedBuild(unittest.TestCase):
    def tree(self, top, home, sub_dir=None):
        build = os.path.join(top, "build")
        sub = os.path.join(build, "_deps", "dep-subbuild")
        os.makedirs(os.path.join(build, "CMakeFiles"))
        os.makedirs(os.path.join(sub, "CMakeFiles"))
        os.makedirs(os.path.join(build, "_deps", "dep-src"))
        with open(os.path.join(build, "CMakeCache.txt"), "w", encoding="utf-8") as f:
            f.write("CMAKE_HOME_DIRECTORY:INTERNAL=%s\n" % home)
        with open(os.path.join(sub, "CMakeCache.txt"), "w", encoding="utf-8") as f:
            f.write("CMAKE_CACHEFILE_DIR:INTERNAL=%s\n" % (sub_dir or sub))
        return build, os.path.join(sub, "CMakeCache.txt")

    def check(self, moved_home, moved_sub):
        with tempfile.TemporaryDirectory() as top:
            source = os.path.join(top, "new")
            build, sub = self.tree(top, os.path.join(top, "old") if moved_home else source,
                                   os.path.join(top, "old", "dep-subbuild") if moved_sub else None)
            done = toolchain.drop_foreign_cache(build, source)
            self.assertEqual(done, moved_home or moved_sub)
            self.assertEqual(os.path.isfile(os.path.join(build, "CMakeCache.txt")), not done)
            self.assertEqual(os.path.isfile(sub), not moved_sub)
            self.assertTrue(os.path.isdir(os.path.join(build, "_deps", "dep-src")))  # the download stays

    def test_settings_go_along(self):
        with tempfile.TemporaryDirectory() as top:
            build, _ = self.tree(top, "/was/here")
            with open(os.path.join(build, "CMakeCache.txt"), "a", encoding="utf-8") as f:
                f.write("SA_GENERATED_DIR:PATH=/was/here/generated-sa/ee\nSA_OTHER:PATH=/was/hereafter\nPS2X_LTO:STRING=THIN\n"
                        "PS2X_CPU:STRING=ARM64\nSA_X-STRINGS:INTERNAL=a\n")
            self.assertEqual(toolchain.own_settings(build, "/now"),
                             {"SA_GENERATED_DIR": "/now/generated-sa/ee", "SA_OTHER": "/was/hereafter", "PS2X_LTO": "THIN"})

    def test_nothing_moved(self):
        self.check(False, False)

    def test_source_and_download_moved(self):
        self.check(True, True)

    def test_only_a_download_is_left_over(self):  # a first try stopped half-way
        self.check(False, True)

    def test_other_source_same_build_folder(self):
        self.check(True, False)

    @unittest.skipIf(os.name == "nt", "msys paths are not compared")
    def test_library_built_in_the_tree(self):
        for moved in (False, True):
            with tempfile.TemporaryDirectory() as top:
                source = os.path.join(top, "new")
                build, _ = self.tree(top, source)
                src = os.path.join(build, "ThirdParty", "lib-prefix", "src")
                for name in ("lib", "lib-build", "lib-stamp"):
                    os.makedirs(os.path.join(src, name))
                for step in ("download", "configure", "build", "install", "done"):
                    open(os.path.join(src, "lib-stamp", "lib-" + step), "w").close()
                with open(os.path.join(src, "lib-build", "Makefile"), "w", encoding="utf-8") as f:
                    f.write("include %s/Makefile\n" % (os.path.join(top, "old", "lib") if moved else os.path.join(src, "lib")))
                self.assertEqual(toolchain.drop_foreign_cache(build, source), moved)
                self.assertEqual(os.listdir(os.path.join(src, "lib-build")), [] if moved else ["Makefile"])
                left = sorted(os.listdir(os.path.join(src, "lib-stamp")))
                self.assertEqual(left, ["lib-download"] if moved else sorted("lib-" + s for s in ("download", "configure", "build", "install", "done")))


class SettingsStay(unittest.TestCase):
    """configure() drops a tree's CMake cache for three reasons. The caller passes only what the cache lacked before, so every setting of
    the project has to come along: without SA_GAME a Stories tree becomes San Andreas, without VCS_GAME Liberty City becomes Vice City."""
    OLD = "C:/tools/llvm-mingw-old"
    KEPT = {"SA_GAME": "stories", "VCS_GAME": "lcs", "SA_RHI_VULKAN": "ON", "SA_STREAMLINE": "ON", "PS2X_LTO": "THIN"}

    def configure(self, reason, defines=None, environ=None, more=""):
        """The -D settings CMake is started with, in their order, for a tree that is dropped because of `reason`."""
        with tempfile.TemporaryDirectory() as top:
            home = "/was/here" if reason == "moved" else toolchain.ROOT.replace(os.sep, "/")
            compiler = self.OLD if reason == "compiler" else "C:/tools/llvm-mingw"
            with open(os.path.join(top, "CMakeCache.txt"), "w", encoding="utf-8") as f:
                f.write("CMAKE_HOME_DIRECTORY:INTERNAL=%s\nCMAKE_CXX_COMPILER:FILEPATH=%s/bin/clang++.exe\nPS2X_CPU:STRING=AVX2\n" % (home, compiler))
                f.write("".join("%s:STRING=%s\n" % kv for kv in self.KEPT.items()))
                f.write("SA_GENERATED_DIR:PATH=%s/generated-lcs/ee\nSA_ZLIB:FILEPATH=%s\nSA_SCANNER:FILEPATH=%s/bin/x.exe\n"
                        "SA_GLSLANG:FILEPATH=/was/here/build/build-tools/shader-tools/glslang\n" %
                        (home, "C:/msys64/lib/z.lib" if reason == "paths" else "", self.OLD if reason == "compiler" else ""))
                f.write(more)
            run = mock.Mock(return_value=0)
            fakes = dict(IS_WINDOWS=reason != "moved", IS_MACOS=False, BUILD=top, windows_toolchain=lambda: "llvm-mingw", check_cpu=lambda: "AVX2",
                         _which=lambda name, env: "C:/tools/llvm-mingw/bin/%s.exe" % name, build_tools=lambda env: {"cmake": "cmake", "ninja": "ninja"},
                         foreign_prefixes=lambda *a: ["C:/msys64"], stale_tools=lambda d: False, python_changed=lambda d: False,
                         compiler_defines=lambda env: [], ccache_defines=lambda: [], deps_defines=lambda **k: ["-DWITH_VULKAN=%s" % k["vulkan"]],
                         python_defines=lambda: [], bundled_tools=lambda: None, run_with_progress=run, stage=lambda *a: None)
            import bundled
            import shader_tools
            clean = {k: v for k, v in os.environ.items() if not k.startswith(("SA_", "VCS_"))}
            with mock.patch.multiple(toolchain, **fakes), mock.patch.object(bundled, "outdated", lambda *a: False), \
                    mock.patch.object(shader_tools, "cmake_defines", lambda env: []), mock.patch.dict(os.environ, dict(clean, **(environ or {})), clear=True), \
                    redirect_stdout(io.StringIO()):
                toolchain.configure({}, build_dir=top, defines=defines)
            self.assertEqual(run.call_count, 1, reason)
            given = [a[2:].split("=", 1) for a in run.call_args[0][0] if a.startswith("-D")]
            self.assertEqual(len(given), len({k for k, _ in given}), "every setting once")
            return dict(given)

    def test_every_reason(self):
        for reason in ("moved", "compiler", "paths"):
            with self.subTest(reason):
                given = self.configure(reason)
                self.assertEqual({k: given.get(k) for k in self.KEPT}, self.KEPT)
                self.assertEqual(given["SA_GENERATED_DIR"], toolchain.ROOT.replace(os.sep, "/") + "/generated-lcs/ee")
                self.assertEqual(given["WITH_VULKAN"], str(reason != "moved"))  # Vulkan's sources come along on Windows

    def test_nothing_of_the_old_tools(self):
        for reason in ("moved", "compiler", "paths"):
            with self.subTest(reason):
                bad = [kv for kv in self.configure(reason).items() if any(p in kv[1] for p in (self.OLD, "C:/msys64", "/build-tools/"))]
                self.assertEqual(bad, [])

    def test_the_caller_wins(self):
        for reason in ("moved", "compiler", "paths"):
            with self.subTest(reason):
                given = self.configure(reason, defines={"PS2X_LTO": "OFF", "VCS_GAME": "vcs"}, environ={"SA_RHI_VULKAN": "0"})
                self.assertEqual((given["PS2X_LTO"], given["VCS_GAME"], given["SA_RHI_VULKAN"], given["SA_GAME"]), ("OFF", "vcs", "OFF", "stories"))

    def test_what_a_variable_set_goes_with_it(self):
        for reason in ("moved", "compiler", "paths"):
            with self.subTest(reason):
                given = self.configure(reason, more="SA_SANITIZE:STRING=address\nSA_PARDRAW_BUILD:BOOL=OFF\n")
                self.assertEqual((given["SA_SANITIZE"], given["SA_PARDRAW_BUILD"]), ("", "ON"))


if __name__ == "__main__":
    unittest.main()
