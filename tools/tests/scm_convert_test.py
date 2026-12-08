#!/usr/bin/env python3
"""tools/scm_convert.py on a main.scm built here (no game data).

    python3 tools/tests/scm_convert_test.py        (exit code 1 on failure)
"""
import os
import struct
import sys
import unittest

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, TOOLS)
import scm_convert as sc  # noqa: E402


def jump(t):
    return b"\x02\x00\x01" + struct.pack("<i", t)


def build(models, missions, main_code=b"\x4e\x00", glob=64, mission_pad=16):
    """a small SCM with the real layout: var space, model table, mission table, streamed table, main code, missions"""
    models = list(models)
    seg1 = 8 + glob
    seg2 = seg1 + 12 + 24 * len(models)
    seg3 = seg2 + 24 + 4 * len(missions)
    seg4 = seg3 + 16
    code = seg4 + 16
    mission_at = code + len(main_code)
    offs, blob = [], b""
    for m in missions:
        offs.append(mission_at + len(blob))
        blob += m + b"\0" * mission_pad
    d = jump(seg1) + b"s" + b"\0" * glob
    d += jump(seg2) + b"\0" + struct.pack("<I", len(models)) + b"".join(n.encode().ljust(24, b"\0") for n in models)
    d += jump(seg3) + b"\x01" + struct.pack("<IIII", code + len(main_code), max([len(m) for m in missions] + [0]), len(missions), 964)
    d += b"".join(struct.pack("<I", o) for o in offs)
    d += jump(seg4) + b"\x02" + struct.pack("<II", 0, 0)
    d += jump(code) + b"\x04" + struct.pack("<II", glob, 1)
    assert len(d) == code, (len(d), code)
    return d + main_code + blob


class Convert(unittest.TestCase):
    def test_layout_and_names(self):
        d = build(["sanny builder 3.2.2", "info"], [b"\x4e\x00", b"\x4e\x00"])
        h = sc.parse_header(d)
        self.assertEqual(h["model_count"], 2)
        self.assertEqual(h["mission_count"], 2)
        self.assertEqual(sc.model_names(d, h), ["sanny builder 3.2.2", "info"])
        self.assertEqual(len(h["mission_offsets"]), 2)

    def test_blank_signature_only(self):
        d = build(["Sanny Builder 3.2.2", "info"], [b"\x4e\x00"])
        h, rep = sc.analyse(d)
        out = sc.convert(d, h)
        self.assertEqual(sc.model_names(out, h), ["", "info"])
        diff = [i for i in range(len(d)) if d[i] != out[i]]
        self.assertTrue(all(h["model_names_at"] <= i < h["model_names_at"] + 24 for i in diff))
        self.assertTrue(any("signature" in n for n in rep["notes"]))

    def test_limits(self):
        d = build(["a"] * 396, [b"\x4e\x00"])
        _h, rep = sc.analyse(d)
        self.assertTrue(any("395" in i for i in rep["issues"]))
        d = build(["a"], [b"\x4e\x00"] * 201)
        _h, rep = sc.analyse(d)
        self.assertTrue(any("200" in i for i in rep["issues"]))

    def test_unknown_model_name(self):
        d = build(["info", "mymodel"], [b"\x4e\x00"])
        _h, rep = sc.analyse(d, None, {"info"})
        self.assertTrue(any("mymodel" in i for i in rep["issues"]))
        _h, rep = sc.analyse(d, None, {"info", "mymodel"})
        self.assertFalse(any("mymodel" in i for i in rep["issues"]))

    def test_not_scm(self):
        with self.assertRaises(sc.Bad):
            sc.parse_header(b"\0" * 100)

    def test_disc_file_is_unchanged(self):
        """with a disc MAIN.SCM given in SA_TEST_MAIN_SCM: no issues, conversion is the identity"""
        p = os.environ.get("SA_TEST_MAIN_SCM")
        if not p:
            self.skipTest("SA_TEST_MAIN_SCM not set")
        d = open(p, "rb").read()
        h, rep = sc.analyse(d)
        self.assertEqual(rep["issues"], [])
        self.assertEqual(sc.convert(d, h), d)


if __name__ == "__main__":
    unittest.main()
