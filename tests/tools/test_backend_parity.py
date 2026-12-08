#!/usr/bin/env python3
"""Unit tests for tools/backend_parity.py without a game: the picture metrics, the motion mask, the verdicts, the run
tags, the backend environment and the cross-machine --compare path on made-up pictures in a temp folder.

    python3 -m unittest discover -s tests/tools -v       (or: python3 tests/tools/test_backend_parity.py)
"""
import io, json, os, shutil, sys, tempfile, unittest  # noqa: E401
from contextlib import redirect_stdout

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "tools"))

try:
    import numpy as np
    from PIL import Image
    HAVE = True
except ImportError:
    HAVE = False

if HAVE:
    import backend_parity as bp  # noqa: E402


@unittest.skipUnless(HAVE, "numpy / Pillow not installed")
class BackendParity(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp(prefix="bp_test_")

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def test_self_check(self):
        with redirect_stdout(io.StringIO()):
            self.assertEqual(bp.self_check(), 0)

    def test_colour_shift_is_a_diff(self):
        a = np.full((64, 64, 3), 100, np.uint8)
        b = a.copy()
        b[..., 0] += 20  # a uniform red shift: every pixel over pixel_delta 16
        m, only, _ = bp.pair_metrics(a, b, 16)
        self.assertEqual(m["over_pct"], 100.0)
        self.assertEqual(m["mean_rgb"], [-20.0, 0.0, 0.0])
        th = {"pixel_delta": 16, "mean_abs": 1.0, "over_pct": 0.5, "ssim_min": 0.985, "noise_margin": 1.5}
        self.assertEqual(bp.judge(m, th, None)[0], "DIFF")
        # the same difference measured as noise (the same backend run again): NOISE, not DIFF
        self.assertEqual(bp.judge(m, th, m)[0], "NOISE")

    def test_motion_mask_grows(self):
        a = np.zeros((32, 32, 3), np.uint8)
        b = a.copy()
        b[10, 10] = 255
        m = bp.motion_mask([a, b], 16)
        self.assertTrue(m[10, 10] and m[8, 10] and m[10, 12])
        self.assertFalse(m[0, 0])
        self.assertIsNone(bp.motion_mask([a], 16))

    @unittest.skipIf(os.name == "nt", "MoltenVK (macOS) case: it makes a symlink, which Windows needs rights for")
    def test_backend_env(self):
        self.assertEqual(bp.backend_env("metal", self.d)[1], {"SA_RHI": "metal"})
        lib = os.path.join(self.d, "libMoltenVK.dylib")
        open(lib, "w").close()
        name, env, _ = bp.backend_env("vulkan@moltenvk:" + lib, self.d)
        self.assertEqual((name, env["SA_RHI"]), ("vulkan", "vulkan"))
        self.assertTrue(os.path.islink(os.path.join(env["DYLD_LIBRARY_PATH"], "libMoltenVK.dylib")))
        icd = os.path.join(self.d, "x_icd.json")
        open(icd, "w").close()
        env = bp.backend_env("vulkan@icd:" + icd, self.d)[1]
        self.assertEqual(env["VK_DRIVER_FILES"], icd)
        with self.assertRaises(SystemExit):
            bp.backend_env("opengl", self.d)

    def test_compare_two_folders(self):
        rng = np.random.default_rng(3)
        pic = rng.integers(0, 255, (48, 64, 3), dtype=np.uint8)
        for folder, tag, shift in (("mac", "metal", 0), ("pc", "d3d11", 40)):
            os.makedirs(os.path.join(self.d, folder, "day_street"))
            for n in (0, 1):
                im = pic.copy()
                im[:10, :10] = np.clip(im[:10, :10].astype(int) + shift, 0, 255)
                Image.fromarray(im).save(os.path.join(self.d, folder, "day_street", "%s_%d.png" % (tag, n)))
        out = os.path.join(self.d, "cross")
        argv = sys.argv
        sys.argv = ["backend_parity.py", "--compare", os.path.join(self.d, "mac") + "=metal",
                    os.path.join(self.d, "pc") + "=d3d11", "--out", out]
        try:
            with redirect_stdout(io.StringIO()):
                code = bp.main()
        finally:
            sys.argv = argv
        with open(os.path.join(out, "report.json")) as f:
            rep = json.load(f)
        run = rep["scenes"]["day_street"]["runs"]["b-d3d11"]
        self.assertEqual(run["box"], [0, 0, 10, 10])
        self.assertEqual(code, 1 if run["verdict"] == "DIFF" else 0)


if __name__ == "__main__":
    unittest.main()
