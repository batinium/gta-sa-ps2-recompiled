#!/usr/bin/env python3
"""The optional Vulkan renderer on Windows (docs/LAUNCHER.md "Graphics"): what the build list says, what the offline bundle
needs, and what stays out of a Direct3D 11 player's build. No network, nothing is built.

    python3 -m unittest discover -s tests/tools -v
"""
import json
import os
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.append(os.path.join(ROOT, "tools"))
import deps, doctor  # noqa: E401,E402
import toolchain as tc  # noqa: E402

VULKAN = {"VulkanHeaders", "volk", "VulkanMemoryAllocator", "glslang", "spirv_cross"}


def names(platform, vulkan=False):
    return {d["name"] for d in deps.declared(platform, vulkan)[0]}


class BuildReason(unittest.TestCase):
    def ini(self, tmp, text):
        path = os.path.join(tmp, "sa.ini")
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        return path

    def test_chosen_and_not_built_in_is_a_reason_on_windows_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            ini = self.ini(tmp, "defaults.version=5\ndisplay.renderer=1\n")
            self.assertTrue(doctor.vulkan_missing({"rhi_vulkan": False}, ini, windows=True))
            self.assertFalse(doctor.vulkan_missing({"rhi_vulkan": False}, ini, windows=False))

    def test_no_reason_when_built_in_unknown_or_not_chosen(self):
        with tempfile.TemporaryDirectory() as tmp:
            chosen = self.ini(tmp, "display.renderer=1\n")
            self.assertFalse(doctor.vulkan_missing({"rhi_vulkan": True}, chosen, windows=True))
            self.assertFalse(doctor.vulkan_missing({"source": {}}, chosen, windows=True))  # an older build_info.json
            self.assertFalse(doctor.vulkan_missing(None, chosen, windows=True))
            for text in ("display.renderer=0\n", "defaults.version=5\n", ""):
                self.assertFalse(doctor.vulkan_missing({"rhi_vulkan": False}, self.ini(tmp, text), windows=True), text)

    def test_the_reason_is_a_rebuild_not_a_recompile(self):
        # check_build adds it as a reason of its own; the recompile test (recompile.why_recompile) never sees sa.ini
        self.assertIn("Vulkan", doctor.VULKAN_BUILD_REASON)


class Libraries(unittest.TestCase):
    def test_a_windows_build_without_vulkan_fetches_none_of_them(self):
        self.assertFalse(VULKAN & names("windows"))

    def test_the_vulkan_option_adds_exactly_the_five(self):
        self.assertEqual(names("windows", True) - names("windows"), VULKAN)

    def test_other_platforms_ignore_the_option(self):
        for p in ("linux", "macos"):
            self.assertEqual(names(p, True), names(p))

    def test_every_one_has_a_windows_only_optional_manual_entry(self):
        with open(os.path.join(ROOT, "launcher", "data", "offline_manifest.json"), encoding="utf-8") as f:
            entries = {e["id"]: e for e in json.load(f)["entries"]}
        ours = [e for i, e in entries.items() if i.startswith("vulkan-windows-")]
        self.assertEqual(len(ours), 5)
        for e in ours:
            self.assertEqual(e["platforms"], ["windows"], e["id"])
            self.assertFalse(e["required"], e["id"])
            self.assertTrue(e["targetDir"].startswith("{root}/deps/"), e["id"])


class OfflineBundle(unittest.TestCase):
    def test_a_bundle_without_the_vulkan_libraries_still_lets_a_vulkan_build_download_them(self):
        with tempfile.TemporaryDirectory() as tmp:
            needed = [d["name"] for d in deps.declared()[0]]
            for n in needed[1:]:
                os.makedirs(os.path.join(tmp, n), exist_ok=True)
            with open(os.path.join(tmp, "manifest.json"), "w") as f:
                f.write("{}")
            self.assertIn("-DFETCHCONTENT_FULLY_DISCONNECTED=OFF", tc.deps_defines(tmp))  # updated since: the source needs one library more
            os.makedirs(os.path.join(tmp, needed[0]))
            plain = tc.deps_defines(tmp)
            self.assertIn("-DFETCHCONTENT_FULLY_DISCONNECTED=ON", plain)  # a Direct3D 11 build: nothing is downloaded, as before
            self.assertNotIn("-DFETCHCONTENT_FULLY_DISCONNECTED=ON", tc.deps_defines(tmp, vulkan=True))
            for n in VULKAN:
                os.makedirs(os.path.join(tmp, n), exist_ok=True)
            self.assertIn("-DFETCHCONTENT_FULLY_DISCONNECTED=ON", tc.deps_defines(tmp, vulkan=True))  # complete with --vulkan
            self.assertTrue(any("FETCHCONTENT_SOURCE_DIR_GLSLANG" in d for d in tc.deps_defines(tmp, vulkan=True)))


if __name__ == "__main__":
    unittest.main()
