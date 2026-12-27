"""hookcut.py: a loop on an interrupt and a call through a pointer are not silent, and a reason is read from the source."""
import os
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
import hookcut  # noqa: E402


def callees(graph, indirect=()):
    f = hookcut.Callees.__new__(hookcut.Callees)
    f.game, f.graph = "sa", {"callees": {"%X" % a: [[c, 0, "jal"] for c in to] for a, to in graph.items()}}
    everything = set(graph) | {c for to in graph.values() for c in to} | {0x355848, 0x34DC80}
    f.seen = {a: {"calls": 1, "indirect": a in indirect, "jumps": 0, "loops": 0, "system": set()} for a in everything}
    return f


class HookCut(unittest.TestCase):
    def test_flush_is_a_wait(self):
        ways = {"34DC80 < 2000 < 1000": {0x1000: [0x2000], 0x2000: [0x34DC80]},
                "34DC80 < 355848 < 342EA0 < 1000": {0x1000: [0x342EA0], 0x355848: [0x34DC80]}}  # the raster end: through the device's table
        for way, graph in ways.items():
            self.assertEqual(list(callees(graph).reach(0x1000)[3].values()), [way])

    def test_pointer_is_not_known(self):
        self.assertIn("not known: 1 with calls through a pointer", callees({0x1000: [0x2000]}, indirect=(0x2000,)).text(0x1000))

    def test_reason(self):
        with tempfile.TemporaryDirectory() as d, mock.patch.object(hookcut.ci, "ROOT", d):
            with open(os.path.join(d, "a.cpp"), "w", encoding="utf-8") as f:
                f.write('int x; // hookcut: not this one\nint y;\n// hookcut: draws nothing\n// more\nWholeSite g_a{"a"};\nWholeSite g_b{"b"}; // hookcut: callee 0x1000\nWholeSite g_c{"c"};\n')
            self.assertEqual([hookcut.site_reason(None, "a.cpp", s) for s in ("g_a", "g_b", "g_c")], ["draws nothing", "callee 0x1000", ""])


if __name__ == "__main__":
    unittest.main()
