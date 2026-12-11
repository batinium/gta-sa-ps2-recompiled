#!/usr/bin/env python3
"""tools/phone.py: the pack interface id read from the APK itself (BuildConfig.SA_PACK_ABI in classes.dex), not from the
tree's cxx-runtime/sa_pack_abi.txt (which made a matching APK + pack read "interface DIFFERENT"). Fake APKs and packs
made in a temporary folder; no SDK, no phone.

    python3 tools/tests/phone_abi_test.py        (exit code 1 on failure)
"""
import json
import os
import sys
import tempfile
import unittest
import zipfile

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, TOOLS)
import phone  # noqa: E402


def dex_string(s):
    return bytes([len(s)]) + s.encode() + b"\x00"


def make_apk(path, abi, extra=()):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        blob = b"\x00dex\n035\x00" + dex_string("SA_BUILD_TAG") + dex_string("SA_PACK_ABI") + dex_string(abi)
        for e in extra:
            blob += dex_string(e)
        z.writestr("classes.dex", blob)


def make_fake_pack(path, abi):
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("pack.json", json.dumps({"abi": abi, "source": "x"}))


class ApkAbi(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.old_out = phone.OUT
        phone.OUT = self.tmp.name
        os.makedirs(os.path.join(self.tmp.name, "out"))
        self.apk = os.path.join(self.tmp.name, "out", phone.APK_RELEASE)
        self.pack = os.path.join(self.tmp.name, "out", phone.PACK_NAME)

    def tearDown(self):
        phone.OUT = self.old_out
        self.tmp.cleanup()

    def test_embedded(self):
        make_apk(self.apk, "c91e44be5dd8e24e")
        self.assertEqual(phone.apk_embedded_abi(self.apk), "c91e44be5dd8e24e")

    def test_hint_wins_among_several(self):
        make_apk(self.apk, "c91e44be5dd8e24e", extra=["0123456789abcdef"])
        self.assertEqual(phone.apk_embedded_abi(self.apk), "")
        self.assertEqual(phone.apk_embedded_abi(self.apk, "0123456789abcdef"), "0123456789abcdef")

    def test_not_an_apk(self):
        with open(self.apk, "wb") as f:
            f.write(b"nope")
        self.assertEqual(phone.apk_embedded_abi(self.apk), "")

    def test_matching_pair_ignores_a_stale_abi_file(self):
        make_apk(self.apk, "c91e44be5dd8e24e")
        make_fake_pack(self.pack, "c91e44be5dd8e24e")
        os.makedirs(os.path.join(self.tmp.name, "cxx-runtime"))
        with open(os.path.join(self.tmp.name, "cxx-runtime", "sa_pack_abi.txt"), "w") as f:
            f.write("eba4b326e7f2c64c\n")  # another build's tree
        apk, pack = phone.apk_info(), phone.pack_info()
        self.assertEqual(apk["abi"], pack["abi"])

    def test_different_pair(self):
        make_apk(self.apk, "c91e44be5dd8e24e")
        make_fake_pack(self.pack, "eba4b326e7f2c64c")
        self.assertNotEqual(phone.apk_info()["abi"], phone.pack_info()["abi"])
        self.assertEqual(phone.apk_info()["abi"], "c91e44be5dd8e24e")

    def test_given_apk(self):
        make_apk(self.apk, "c91e44be5dd8e24e")
        make_fake_pack(self.pack, "c91e44be5dd8e24e")
        self.assertEqual(phone.apk_info(self.apk)["abi"], "c91e44be5dd8e24e")


if __name__ == "__main__":
    unittest.main()
