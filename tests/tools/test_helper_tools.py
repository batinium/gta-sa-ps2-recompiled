#!/usr/bin/env python3
"""Unit tests for the helper index (tools/codeindex.py, tools/find_helper.py) and the clone gate
(tools/check_duplicates.py), on the small fixture tree in tests/tools/fixtures/ (copied to a temp folder, no cache).

    python3 -m unittest discover -s tests/tools -v       (or: python3 tests/tools/test_helper_tools.py)
"""
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools"))
import codeindex as ci  # noqa: E402
import find_helper as fh  # noqa: E402
import check_duplicates as cd  # noqa: E402

FIX = os.path.join(HERE, "fixtures")


class Tree:
    """A temp copy of the fixtures, outside git."""

    def __enter__(self):
        self.root = tempfile.mkdtemp(prefix="helpertools_")
        shutil.rmtree(self.root)
        shutil.copytree(FIX, self.root)
        os.makedirs(os.path.join(self.root, "tools"), exist_ok=True)
        return self

    def __exit__(self, *a):
        shutil.rmtree(self.root, ignore_errors=True)

    def write(self, rel, text):
        p = os.path.join(self.root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)

    def read(self, rel):
        with open(os.path.join(self.root, rel)) as f:
            return f.read()

    def index(self):
        return ci.load(self.root, cache=False)

    def gate(self):
        idx = self.index()
        state = cd.current_state(idx, self.root)
        base = cd.load_baseline(os.path.join(self.root, "tools", "duplicates_baseline.json"))
        return cd.compare(state, base, idx, self.root, changed=set())

    def make_baseline(self):
        idx = self.index()
        b = cd.make_baseline(cd.current_state(idx, self.root), "test")
        with open(os.path.join(self.root, "tools", "duplicates_baseline.json"), "w") as f:
            json.dump(b, f)
        return b


class IndexerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.t = Tree().__enter__()
        cls.idx = cls.t.index()

    @classmethod
    def tearDownClass(cls):
        cls.t.__exit__()

    def fn(self, rel, name):
        return [f for f in self.idx[rel]["funcs"] if f["name"] == name]

    def test_files(self):
        self.assertEqual(sorted(self.idx), ["src/game/sa_alpha.cpp", "src/game/sa_alpha.h", "src/game/sa_beta.cpp",
                                            "tools/fixture_tool.py"])

    def test_functions_and_lines(self):
        a = "src/game/sa_alpha.cpp"
        names = [f["name"] for f in self.idx[a]["funcs"]]
        self.assertEqual(names, ["inRam", "rd32", "fmt", "trim", "Alpha", "summary"])
        rd = self.fn(a, "rd32")[0]
        self.assertEqual((rd["line"], rd["end"]), (22, 28))
        self.assertTrue(rd["anon"], "anonymous namespace = file-local")
        self.assertEqual(rd["qual"], "gtasa::alpha::rd32")
        self.assertIn("Reads a guest word", rd["doc"])
        self.assertEqual(self.fn(a, "inRam")[0]["doc"], "Is [a, a+n) inside guest RAM?")
        s = self.fn(a, "summary")[0]
        self.assertEqual(s["qual"], "gtasa::alpha::Alpha::summary")
        self.assertEqual(s["kind"], "method")
        self.assertGreater(s["ntok"], 100)
        # the constructor with a brace member initializer still ends where its body ends
        ctor = self.fn(a, "Alpha")[0]
        self.assertEqual((ctor["line"], ctor["end"]), (48, 51))

    def test_header_decls_and_template(self):
        h = self.idx["src/game/sa_alpha.h"]
        decls = {d["name"]: d for d in h["decls"]}
        self.assertIn("install", decls)
        self.assertIn("SA_ALPHA=0 off", decls["install"]["doc"])
        self.assertIn("summary", decls)
        self.assertEqual([f["name"] for f in h["funcs"]], ["clampTo"])
        self.assertTrue(h["funcs"][0]["template"])

    def test_constants(self):
        c = {x["name"]: x for x in self.idx["src/game/sa_alpha.cpp"]["consts"] if not x["local"]}
        self.assertEqual(c["kGp"]["value"], 0x0066B0F0)
        self.assertEqual(c["kClockHours"]["value"], 0x0066B0F0 + 0x6BC, "kGp + off is resolved in the file")
        self.assertIn("CClock::ms_nGameClockHours", c["kClockHours"]["comment"])
        d = {x["name"]: x for x in self.idx["src/game/sa_alpha.h"]["consts"]}
        self.assertEqual(d["SA_ALPHA_BASE"]["value"], 0x007A8780)

    def test_python(self):
        p = self.idx["tools/fixture_tool.py"]
        f = {x["qual"]: x for x in p["funcs"]}
        self.assertEqual(set(f), {"sha256_file", "Reader.slurp"})
        self.assertEqual(f["sha256_file"]["doc"], "Hex SHA-256 of a file, read in chunks.")
        self.assertEqual(f["Reader.slurp"]["doc"], "the whole file as text")
        self.assertEqual([c["name"] for c in p["consts"]], ["CHUNK"])

    def test_split_and_synonyms(self):
        self.assertEqual(ci.split_name("readFile"), ["read", "file"])
        self.assertEqual(ci.split_name("rd32"), ["rd", "32"])
        self.assertEqual(ci.split_name("SA_VISLIST_BASE"), ["sa", "vislist", "base"])
        self.assertIn("trim", ci.synonyms("strip"))
        self.assertIn("slurp", ci.synonyms("readfile"))
        self.assertIn("rd32", ci.synonyms("read32"))

    def test_search(self):
        def top(*words):
            return [g["name"] for g in fh.search(self.idx, list(words))][:3]
        self.assertEqual(top("strip", "whitespace")[0], "trim")
        self.assertEqual(top("snprintf")[0], "fmt")
        self.assertEqual(top("read32")[0], "rd32")
        self.assertEqual(top("hash", "file")[0], "sha256_file")
        self.assertIn("slurp", top("load", "file"))
        self.assertEqual(top("kClockHours")[0], "kClockHours")

    def test_cache_refresh(self):
        with Tree() as t:
            cache = os.path.join(t.root, "build", "cache", "x.pickle")
            a = ci.load(t.root, cache=cache)
            self.assertTrue(os.path.exists(cache))
            t.write("src/game/sa_beta.cpp", t.read("src/game/sa_beta.cpp") + "\nnamespace { int extraOne() { return 1; } }\n")
            b = ci.load(t.root, cache=cache)
            self.assertNotIn("extraOne", [f["name"] for f in a["src/game/sa_beta.cpp"]["funcs"]])
            self.assertIn("extraOne", [f["name"] for f in b["src/game/sa_beta.cpp"]["funcs"]])


COPY = """// a new feature that copied code
#include <cstring>
#include <string>
namespace gtasa::gamma
{
    namespace
    {
        uint8_t *g_mem = nullptr;
        constexpr uint32_t kSize = 0x10000000u;
        bool inRam(uint32_t a, uint32_t n) { return a >= 0x00100000u && a < kSize && n <= kSize - a; }
    }
%s
}
"""


class GateTest(unittest.TestCase):
    def summary_copy(self, t):
        src = t.read("src/game/sa_alpha.cpp").split("\n")
        start = next(i for i, l in enumerate(src) if "int Alpha::summary" in l)
        return "\n".join(src[start:start + 22]).replace("Alpha::summary", "Gamma::report")

    def test_clean_tree_passes(self):
        with Tree() as t:
            t.make_baseline()
            problems, notes = t.gate()
            self.assertEqual(problems, [])

    def test_new_copy_fails(self):
        with Tree() as t:
            t.make_baseline()
            t.write("src/game/sa_gamma.cpp", COPY % self.summary_copy(t))
            problems, _ = t.gate()
            rules = sorted({p["rule"] for p in problems})
            self.assertIn("dup-clone", rules)
            self.assertIn("dup-same-name", rules)
            clone = next(p for p in problems if p["rule"] == "dup-clone")
            self.assertTrue(clone["path"].startswith("src/game/sa_gamma.cpp:"))
            self.assertIn("sa_alpha.cpp", clone["message"])
            self.assertIn("summary()", clone["message"], "names the existing helper from the index")
            same = next(p for p in problems if p["rule"] == "dup-same-name")
            self.assertIn("`inRam`", same["message"])
            self.assertIn("src/game/sa_alpha.cpp:", same["message"])
            self.assertIn("sa_guest.h", same["message"], "points at the designated home")

    def test_renamed_body_copy_fails(self):
        with Tree() as t:
            t.make_baseline()
            body = """    std::string strfmtCopy(const char *f, ...)
    {
        char b[512];
        va_list ap;
        va_start(ap, f);
        std::vsnprintf(b, sizeof b, f, ap);
        va_end(ap);
        return b;
    }"""
            t.write("src/game/sa_delta.cpp", "namespace gtasa::delta {\n%s\n}\n" % body)
            problems, _ = t.gate()
            self.assertEqual([p["rule"] for p in problems], ["dup-same-body"])
            self.assertIn("fmt()", problems[0]["message"])

    def test_env_parser_and_addresses(self):
        with Tree() as t:
            t.make_baseline()
            t.write("src/game/sa_eps.cpp", """namespace gtasa::eps {
    bool flagOn(const char *name) { const char *e = std::getenv(name); return !e || *e != '0'; }
    constexpr uint32_t kFnVehTp = 0x00501610u;     // copied from somewhere
    constexpr uint32_t kTable = 0x007A8780u;
    constexpr uint32_t kRam = 32u * 1024u * 1024u;
}
""")
            problems, _ = t.gate()
            rules = [p["rule"] for p in problems]
            self.assertIn("dup-env-helper", rules)
            addr = [p["message"] for p in problems if p["rule"] == "dup-address"]
            self.assertTrue(any("0x00501610" in m and "WRONG" in m for m in addr), addr)
            self.assertTrue(any("ram32" in m for m in addr), addr)
            self.assertTrue(any("0x007A8780" in m for m in addr), addr)

    def test_designated_home_and_marker(self):
        with Tree() as t:
            t.make_baseline()
            # the home of inRam may define it
            t.write("src/game/sa_guest.h", "namespace gtasa::guest { inline bool inRam(unsigned a, unsigned n) { return a + n > a; } }\n")
            # a marked copy is skipped
            t.write("src/game/sa_eta.cpp", COPY.replace("        bool inRam", "        // dup-ok: the eta test keeps its own copy\n        bool inRam") % "")
            problems, _ = t.gate()
            self.assertEqual(problems, [], problems)

    def test_baseline_only_shrinks(self):
        with Tree() as t:
            old = t.make_baseline()
            t.write("src/game/sa_gamma.cpp", COPY % self.summary_copy(t))
            new = cd.make_baseline(cd.current_state(t.index(), t.root), "test")
            g = cd.growth(old, new)
            self.assertTrue(any(x.startswith("clone") for x in g))
            self.assertTrue(any(x.startswith("same-name inRam") for x in g))
            self.assertEqual(cd.growth(new, old), [], "removing code never counts as growth")

    def test_address_table_exempt_from_clone_rule(self):
        with Tree() as t:
            t.make_baseline()
            rows = "\n".join("    constexpr uint32_t kName%d = 0x00%06Xu; // what %d, source doc" % (i, 0x200000 + i * 16, i)
                             for i in range(60))
            table = "namespace gtasa::addr {\n%s\n}\nnamespace gtasa::addr::two {\n%s\n}\n" % (rows, rows)
            t.write("src/game/sa_addr.h", table)
            self.assertNotIn("dup-clone", [p["rule"] for p in t.gate()[0]], "the address table is left out")
            t.write("src/game/sa_table2.h", table)  # the same table anywhere else is still a clone
            self.assertIn("dup-clone", [p["rule"] for p in t.gate()[0]])

    @staticmethod
    def shaped_table(name, values, shapes):
        """a C++ table whose rows follow `shapes` (the same in every table) and hold `values`"""
        rows = []
        for i, k in enumerate(shapes):
            v = values(i)
            rows.append(["    { %d, \"%s\" }," % (v, "n%d" % v),
                         "    { %d, \"%s\", %d }," % (v, "n%d" % v, v + 1),
                         "    { \"%s\", %d, %d, \"%s\" }," % ("a%d" % v, v, v * 3, "b%d" % v)][k])
        return "namespace gtasa::%s {\nconst Row kRows[] = {\n%s\n};\n}\n" % (name, "\n".join(rows))

    def test_different_data_tables_are_not_clones(self):
        import random
        shapes = [random.Random(i).randrange(3) for i in range(60)]  # not periodic: no self-matching inside one table
        with Tree() as t:
            t.make_baseline()
            t.write("src/game/sa_table_a.cpp", self.shaped_table("ta", lambda i: 1000 + i * 7, shapes))
            t.write("src/game/sa_table_b.cpp", self.shaped_table("tb", lambda i: 50000 + i * 13, shapes))
            idx = t.index()
            st = cd.current_state(idx, t.root)
            ex = [c for c in st["classes"] if c.get("shape")]
            self.assertTrue(any("src/game/sa_table_a.cpp" in c["files"] and "src/game/sa_table_b.cpp" in c["files"] for c in ex),
                            "the two tables share the token shape only: left out as a different-data table")
            self.assertNotIn("dup-clone", [p["rule"] for p in t.gate()[0]])
            # the same table pasted into a third file is a copy (it keeps the values)
            t.write("src/game/sa_table_c.cpp", self.shaped_table("tc", lambda i: 1000 + i * 7, shapes))
            problems = t.gate()[0]
            self.assertIn("dup-clone", [p["rule"] for p in problems])
            self.assertTrue(any("sa_table_" in p["path"] for p in problems if p["rule"] == "dup-clone"), problems)

    def test_shape_alike_code_with_branches_stays_a_clone(self):
        def code(ns, pre, off):  # other names and other numbers: only the branches keep it a clone
            body = "\n".join("    if (%s%d > %d) %s%d = %s%d + %d;" % (pre, i, i + off, pre, i + 1, pre, i, i * 2 + off)
                             for i in range(30))
            return "namespace gtasa::%s {\nvoid step()\n{\n%s\n}\n}\n" % (ns, body)
        with Tree() as t:
            t.make_baseline()
            t.write("src/game/sa_br_a.cpp", code("bra", "alpha", 1000))
            t.write("src/game/sa_br_b.cpp", code("brb", "beta", 5000))
            st = cd.current_state(t.index(), t.root)
            big = [c for c in st["classes"] if cd.big_enough(c) and "src/game/sa_br_a.cpp" in c["files"]]
            self.assertTrue(big, "the two step() bodies form a class")
            self.assertTrue(all(not c.get("shape") for c in big), "branches: never a table")
            vals = [cd._shape_values(ci.tokenize(t.read(f), "c"), "c") for f in ("src/game/sa_br_a.cpp", "src/game/sa_br_b.cpp")]
            self.assertLess(cd.shared_fraction(*vals), cd.SHAPE_MAX_SHARED, "the values alone would have exempted it")
            self.assertIn("dup-clone", [p["rule"] for p in t.gate()[0]])

    def test_shared_fraction(self):
        from collections import Counter
        self.assertEqual(cd.shared_fraction(Counter(), Counter()), 1.0)
        self.assertEqual(cd.shared_fraction(Counter("ab"), Counter("ab")), 1.0)
        self.assertEqual(cd.shared_fraction(Counter("ab"), Counter("cd")), 0.0)
        self.assertAlmostEqual(cd.shared_fraction(Counter("aab"), Counter("abc")), 2 / 4)

    def test_more_copies_of_baselined_class_fail(self):
        with Tree() as t:
            t.write("src/game/sa_gamma.cpp", COPY % self.summary_copy(t))
            t.make_baseline()
            self.assertEqual(t.gate()[0], [])
            t.write("src/game/sa_omega.cpp", (COPY % self.summary_copy(t)).replace("gamma", "omega").replace("inRam", "inRange"))
            problems, _ = t.gate()
            self.assertIn("dup-clone", [p["rule"] for p in problems])

    def test_cli_runs(self):
        with Tree() as t:
            buf = io.StringIO()
            with redirect_stdout(buf):
                fh.print_results(fh.search(t.index(), ["trim"]), 3, False)
            self.assertIn("trim", buf.getvalue())
            self.assertIn("src/game/sa_alpha.cpp:41", buf.getvalue())


if __name__ == "__main__":
    unittest.main()
