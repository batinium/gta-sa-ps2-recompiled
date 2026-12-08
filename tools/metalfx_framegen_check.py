#!/usr/bin/env python3
"""MetalFX frame interpolation, headless (tests/metalfx_framegen/check.cpp): builds the Metal RHI backend with this Mac's
compiler and runs the interpolator on a made-up pair of pictures on a real Metal device with NO window (rhi offscreen): the
generated picture is between the two real ones, the UI texture is composited over it, 120 frames in a row run. No game.

    python3 tools/metalfx_framegen_check.py

Exits 0 when every check passed, 77 when this Mac has no MetalFX frame interpolation (macOS before 26), else 1."""
import argparse
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = [
    "tests/metalfx_framegen/check.cpp",
    "src/rhi/rhi.cpp",
    "src/rhi/present_log.cpp",
    "src/rhi/metal/rhi_metal.mm",
]
FLAGS = headless.FLAGS + ("-fobjc-arc", "-DSA_HAVE_METAL=1", "-Wno-unused-function")
LIBS = ["-framework", "Metal", "-framework", "QuartzCore", "-framework", "Foundation", "-framework", "CoreGraphics", "-weak_framework", "MetalFX"]

if __name__ == "__main__":
    argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    if sys.platform != "darwin":
        sys.exit("metalfx_framegen_check: macOS only")
    exe = headless.build_test("metalfx_framegen", SOURCES, deps=["src/rhi/*.h", "src/rhi/metal/*.mm"], flags=FLAGS, libs=LIBS,
                              label="metalfx-framegen")
    sys.exit(subprocess.call([exe]))
