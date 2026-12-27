#!/usr/bin/env python3
"""Unit tests for ThinLTO crash recognition, object-to-source parsing, diagnostics, and bounded single retry."""
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

REPO = str(Path(__file__).resolve().parents[2])
sys.path.insert(0, os.path.join(REPO, "tools"))
import build as build_mod  # noqa: E402
import toolchain as tc  # noqa: E402


REAL_CRASH_LOG = """[655/656] Linking CXX executable D:\\work\\GTASARecompiled\\sa.exe
FAILED: [code=1] D:/work/GTASARecompiled/sa.exe 
clang-23: error: linker command failed due to signal (use -v to see invocation)
Stack dump:
0.\tRunning pass 'Function Pass Manager' on module 'third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/D_/work/GTASARecompiled/generated-sa/vu1/vu1_compiled_part11.cpp.obj'.
1.\tRunning pass 'CodeGen Prepare' on function '@_ZN6vu1gen14vu1c_p172_c0_tER14VU1InterpreteryRy'
Exception Code: 0xC0000005
 #0 0x00007ffac4889765 llvm::salvageDebugInfo(llvm::Instruction&)
"""

BUG_REPORT_CRASH_LOG = """[1358/1359] Linking CXX executable build/sa.exe
FAILED: [code=3221225477] build/sa.exe
PLEASE submit a bug report to https://github.com/llvm/llvm-project/issues/ and include the crash backtrace.
0.\tRunning pass 'Function Pass Manager' on module 'third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/Unity/unity_12_cxx.cxx.obj'.
"""


class LtoCrashRecognizerTests(unittest.TestCase):
    def test_detects_real_windows_thinlto_crash(self):
        objs = tc.detect_lto_link_crash(REAL_CRASH_LOG, "THIN")
        self.assertEqual(
            objs,
            ["third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/D_/work/GTASARecompiled/generated-sa/vu1/vu1_compiled_part11.cpp.obj"],
        )

    def test_detects_decimal_3221225477_and_bug_report_banner(self):
        objs = tc.detect_lto_link_crash(BUG_REPORT_CRASH_LOG, "FULL")
        self.assertEqual(
            objs,
            ["third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/Unity/unity_12_cxx.cxx.obj"],
        )

    def test_ignores_non_lto_or_oom_or_plain_link_errors(self):
        self.assertIsNone(tc.detect_lto_link_crash(REAL_CRASH_LOG, "OFF"))
        self.assertIsNone(tc.detect_lto_link_crash(REAL_CRASH_LOG, ""))
        self.assertIsNone(tc.detect_lto_link_crash(REAL_CRASH_LOG + "\nLLVM ERROR: out of memory\n", "THIN"))
        plain_link_err = "[655/656] Linking CXX executable sa.exe\nld.lld: error: undefined symbol: foo\n"
        self.assertIsNone(tc.detect_lto_link_crash(plain_link_err, "THIN"))
        compile_crash = "[10/656] Building CXX object foo.cpp.obj\nStack dump:\nException Code: 0xC0000005\n"
        self.assertIsNone(tc.detect_lto_link_crash(compile_crash, "THIN"))

    def test_archive_member_fallback_parsing(self):
        log = (
            "[10/10] Linking CXX executable sa.exe\n"
            "clang-23: error: linker command failed due to signal\n"
            "Stack dump:\n"
            "0. Running pass 'Function Pass Manager' on module 'libps2_runtime.a(ps2_vu1_core.cpp.obj at 4096)'.\n"
        )
        objs = tc.detect_lto_link_crash(log, "THIN")
        self.assertEqual(objs, ["libps2_runtime.a(ps2_vu1_core.cpp.obj at 4096)"])


class BuildNinjaResolutionTests(unittest.TestCase):
    def test_resolves_windows_and_unity_paths_from_build_ninja(self):
        with tempfile.TemporaryDirectory() as d:
            ninja = Path(d) / "build.ninja"
            ninja.write_text(
                "build third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/D_/work/GTASARecompiled/generated-sa/vu1/vu1_compiled_part11.cpp.obj: "
                "CXX_COMPILER__ps2EntryRunner_unscanned_Release D$:/work/GTASARecompiled/generated-sa/vu1/vu1_compiled_part11.cpp || cmake_object_order_depends_target_ps2EntryRunner\n"
                "build third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2_runtime.dir/src/lib/vu/ps2_vu1_core.cpp.obj: "
                "CXX_COMPILER__ps2_runtime_unscanned_Release E$:/My$ Dir/src/lib/vu/ps2_vu1_core.cpp\n"
                "build third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/Unity/unity_12_cxx.cxx.obj: "
                "CXX_COMPILER__ps2EntryRunner_unscanned_Release E$:/build/release/third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/Unity/unity_12_cxx.cxx\n",
                encoding="utf-8",
            )
            mapping = tc.parse_build_ninja_sources(d)
            self.assertEqual(
                tc.resolve_obj_to_source(
                    d,
                    "third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/D_/work/GTASARecompiled/generated-sa/vu1/vu1_compiled_part11.cpp.obj",
                    mapping,
                ),
                (
                    "source",
                    "third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/D_/work/GTASARecompiled/generated-sa/vu1/vu1_compiled_part11.cpp.obj",
                    "D:/work/GTASARecompiled/generated-sa/vu1/vu1_compiled_part11.cpp",
                ),
            )
            self.assertEqual(
                tc.resolve_obj_to_source(d, "libps2_runtime.a(ps2_vu1_core.cpp.obj at 4096)", mapping),
                (
                    "source",
                    "third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2_runtime.dir/src/lib/vu/ps2_vu1_core.cpp.obj",
                    "E:/My Dir/src/lib/vu/ps2_vu1_core.cpp",
                ),
            )
            self.assertEqual(
                tc.resolve_obj_to_source(
                    d,
                    "third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/Unity/unity_12_cxx.cxx.obj",
                    mapping,
                )[0],
                "unity",
            )


class BoundedRecoveryTests(unittest.TestCase):
    def test_retries_once_and_preserves_lto(self):
        with tempfile.TemporaryDirectory() as d:
            build_dir = os.path.join(d, "release")
            os.makedirs(build_dir)
            Path(build_dir, "CMakeCache.txt").write_text(
                "PS2X_LTO:STRING=THIN\nPS2X_PGO:STRING=shipped-test.profdata\nPS2X_CPU:STRING=AVX2\n",
                encoding="utf-8",
            )
            Path(build_dir, "build.ninja").write_text(
                "build third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/vu1_part11.cpp.obj: "
                "CXX_COMPILER__ps2EntryRunner_unscanned_Release C$:/src/vu1_part11.cpp\n",
                encoding="utf-8",
            )
            crash_log = (
                "[10/10] Linking CXX executable sa.exe\n"
                "Stack dump:\n"
                "0. Running pass 'Function Pass Manager' on module 'third_party/PS2Recomp/ps2xRuntime/CMakeFiles/ps2EntryRunner.dir/vu1_part11.cpp.obj'.\n"
                "Exception Code: 0xC0000005\n"
            )
            calls = []

            def fake_cmake_build(env, target, log_name, verbose=False, build_dir=build_dir, link=None, again=False, header=None, emit_error=True):
                calls.append(("build", emit_error))
                Path(d, log_name).write_text((header or "") + crash_log, encoding="utf-8")
                return len(calls) > 1

            conf_calls = []

            def fake_configure(env, force=False, build_dir=build_dir, defines=None, afresh=False):
                conf_calls.append((force, defines))

            with mock.patch.object(tc, "BUILD", d), mock.patch.object(tc, "BUILD_DIR", build_dir), \
                    mock.patch.object(tc, "cmake_build", side_effect=fake_cmake_build), \
                    mock.patch.object(tc, "configure", side_effect=fake_configure), \
                    mock.patch.object(tc, "build_diagnostics_line", return_value="[build] host: diag"):
                ok = build_mod.build_with_lto_recovery({}, "ps2EntryRunner", ("pgo", "Linking"), False, "[build] host: diag")
            self.assertTrue(ok)
            self.assertEqual(len(calls), 2)
            self.assertEqual(calls[0][1], False)
            self.assertEqual(calls[1][1], True)
            self.assertEqual(conf_calls, [(True, {"SA_NO_LTO_SOURCES": "C:/src/vu1_part11.cpp"})])
            self.assertTrue(os.path.isfile(os.path.join(d, "build_lto_crash.log")))

    def test_stops_after_one_retry_even_if_second_link_crashes(self):
        with tempfile.TemporaryDirectory() as d:
            build_dir = os.path.join(d, "release")
            os.makedirs(build_dir)
            Path(build_dir, "CMakeCache.txt").write_text("PS2X_LTO:STRING=THIN\n", encoding="utf-8")
            Path(build_dir, "build.ninja").write_text(
                "build a.cpp.obj: CXX_COMPILER__ps2EntryRunner_unscanned_Release C$:/src/a.cpp\n",
                encoding="utf-8",
            )
            crash_log = (
                "[2/2] Linking CXX executable sa.exe\n"
                "0. Running pass 'X' on module 'a.cpp.obj'.\n"
                "PLEASE submit a bug report\n"
            )
            calls = []

            def always_crash(env, target, log_name, verbose=False, build_dir=build_dir, link=None, again=False, header=None, emit_error=True):
                calls.append(1)
                Path(d, log_name).write_text(crash_log, encoding="utf-8")
                return False

            with mock.patch.object(tc, "BUILD", d), mock.patch.object(tc, "BUILD_DIR", build_dir), \
                    mock.patch.object(tc, "cmake_build", side_effect=always_crash), \
                    mock.patch.object(tc, "configure"), \
                    mock.patch.object(tc, "build_diagnostics_line", return_value="[build] host: diag"):
                ok = build_mod.build_with_lto_recovery({}, "ps2EntryRunner", None, False, "[build] host: diag")
            self.assertFalse(ok)
            self.assertEqual(len(calls), 2)


class DiagnosticsLineTests(unittest.TestCase):
    def test_includes_cpu_ram_compiler_and_options(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, "CMakeCache.txt").write_text(
                "PS2X_LTO:STRING=THIN\n"
                "PS2X_PGO:STRING=C:/data/pgo/shipped-5237d660ef.profdata\n"
                "PS2X_CPU:STRING=AVX2\n"
                "SA_NO_LTO_SOURCES:STRING=C:/gen/vu1_compiled_part11.cpp\n",
                encoding="utf-8",
            )
            with mock.patch.object(tc, "cpu_name", return_value="Test CPU Model X"), \
                    mock.patch.object(tc, "total_ram", return_value=32 * (1 << 30)), \
                    mock.patch.object(tc, "compiler_summary", return_value="clang version 23.0.0"):
                line = tc.build_diagnostics_line({}, build_dir=d)
            self.assertIn("Test CPU Model X", line)
            self.assertIn("32.0 GB RAM", line)
            self.assertIn("clang version 23.0.0", line)
            self.assertIn("LTO=THIN", line)
            self.assertIn("PGO=shipped-5237d660ef.profdata", line)
            self.assertIn("CPU=AVX2", line)
            self.assertIn("no-lto=vu1_compiled_part11.cpp", line)


if __name__ == "__main__":
    unittest.main()
