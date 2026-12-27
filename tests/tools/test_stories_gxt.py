"""games/stories/tools/gxt_edit.py: the text files of both cities written back, longer texts, accented letters. No game file is read."""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "games", "stories", "tools"))
import gxt_edit  # noqa: E402


def two_tables(second):
    """A file of two tables; `second` names the second one (SAL1 is how a Liberty City file is known)."""
    def row(key, text):
        return [key.ljust(8, b"\0"), text.encode("utf-16-le")]
    g = gxt_edit.Gxt.__new__(gxt_edit.Gxt)
    g.tables = [[b"MAIN".ljust(8, b"\0"), [row(b"A", "one"), row(b"B", "four")], [1, 0]],
                [second.ljust(8, b"\0"), [row(b"A", "x")], [0]]]
    return gxt_edit.Gxt(g.write())


class Texts(unittest.TestCase):
    CITIES = ((b"SAL1", 0xA9), (b"CHCOL1", 0xE9))  # the code of e acute in the city's font

    def test_same_file_back(self):
        for second, _ in self.CITIES:
            g = two_tables(second)
            raw = g.write()
            self.assertEqual(gxt_edit.Gxt(raw).write(), raw)
            self.assertEqual(gxt_edit.build(g, gxt_edit.export(g)), 0)
            self.assertEqual(g.write(), raw)

    def test_longer_text_with_an_accent(self):
        for second, code in self.CITIES:
            g = two_tables(second)
            listing = gxt_edit.export(g)
            self.assertEqual(gxt_edit.build(g, "[MAIN]\nB=\u00e9 longer than it was{01}"), 1)
            again = gxt_edit.Gxt(g.write())
            self.assertEqual(again.find("B")[1][:2], struct.pack("<H", code))
            self.assertEqual(gxt_edit.export(again), listing.replace("B=four", "B=\u00e9 longer than it was{01}"))
            self.assertEqual(again.find("A", "MAIN")[1], "one".encode("utf-16-le"))

    def test_what_is_refused(self):
        for bad in ("[MAIN]\nB=\u0416", "[MAIN]\nC=x", "A=x", "no equals sign"):
            with self.assertRaises(SystemExit):
                gxt_edit.build(two_tables(b"SAL1"), bad)


if __name__ == "__main__":
    unittest.main()
