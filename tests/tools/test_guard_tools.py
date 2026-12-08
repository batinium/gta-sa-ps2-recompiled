#!/usr/bin/env python3
"""Unit tests for the stage 7 guards: baseline reasons and dup-ok markers (tools/check_duplicates.py),
tools/new_function_check.py, tools/install_hooks.py and tools/hooks/pre-merge-gates.sh. Scratch trees / git repositories
in a temp folder only (never this checkout's .git).

    python3 -m unittest discover -s tests/tools -v       (or: python3 tests/tools/test_guard_tools.py)
"""
import io, json, os, shutil, subprocess, sys, tempfile, unittest  # noqa: E401
from contextlib import redirect_stdout

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_helper_tools as tht  # noqa: E402  (its Tree: the fixtures in a temp folder; it puts tools/ on sys.path)
import codeindex as ci  # noqa: E402
import check_duplicates as cd  # noqa: E402
import new_function_check as nfc  # noqa: E402
import install_hooks as ih  # noqa: E402

REPO = tht.REPO
GIT_ENV = {k: v for k, v in os.environ.items() if k not in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_COMMON_DIR")}
GIT_ENV.update(GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@t", GIT_COMMITTER_NAME="t", GIT_COMMITTER_EMAIL="t@t",
               GIT_CONFIG_NOSYSTEM="1", HOME=tempfile.gettempdir())


def git(root, *args):
    r = subprocess.run(["git", "-C", root] + list(args), capture_output=True, text=True, env=GIT_ENV)
    if r.returncode != 0:
        raise AssertionError("git %s: %s" % (" ".join(args), r.stderr))
    return r.stdout


class Tree(tht.Tree):
    """test_helper_tools' fixture tree, optionally a git repository on branch main; check() = the whole gate."""

    def __init__(self, use_git=False):
        self.use_git = use_git

    def __enter__(self):
        super().__enter__()
        if self.use_git:
            git(self.root, "init", "-q", "-b", "main")
            git(self.root, "add", "-A")
            git(self.root, "commit", "-q", "-m", "base")
        return self

    def check(self):
        return cd.check(self.root, cache=False)[0]


COPY_A = """namespace gtasa::gamma {
    namespace {
        // Trims spaces and tabs at both ends.
        std::string trim(const std::string &s)
        {
            size_t a = s.find_first_not_of(" \\t\\r\\n"), b = s.find_last_not_of(" \\t\\r\\n");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        }
    }
}
"""


class ReasonsTest(unittest.TestCase):
    def test_entry_without_reason_fails_and_reason_passes(self):
        with Tree() as t:
            t.write("src/game/sa_gamma.cpp", COPY_A)
            base = t.make_baseline()
            self.assertIn("trim", base["same_name"])
            rules = [p["rule"] for p in t.check()]
            self.assertIn("dup-reason", rules, "a baselined entry without a reason fails")
            reasons = cd.carry_reasons({}, base)
            for sec in cd.REASON_SECTIONS:
                for k in reasons[sec]:
                    reasons[sec][k] = "a fixture entry of the test"
            for c in reasons["clones"]:
                c["reason"] = "a fixture clone of the test"
            reasons["same_name"]["trim"] = "ok"  # too short: not a sentence
            cd.write_json(os.path.join(t.root, "tools", "duplicates_reasons.json"), reasons)
            self.assertIn("dup-reason", [p["rule"] for p in t.check()])
            reasons["same_name"]["trim"] = "to migrate: copies of trim onto src/util/str.h"
            cd.write_json(os.path.join(t.root, "tools", "duplicates_reasons.json"), reasons)
            left = [p["message"] for p in t.check() if p["rule"] == "dup-reason"]
            self.assertEqual(len(left), 1, left)
            self.assertIn("env helper src/game/sa_beta.cpp::envOff", left[0], "an env helper may never be baselined")
            rc = cd.reason_counts(base, reasons)
            self.assertEqual((rc["to_migrate"], rc["missing"]), (1, 0))

    def test_carry_keeps_drops_and_marks_growth_only(self):
        old = {"clones": [], "same_name": {"a": ["x.cpp", "y.cpp"], "gone": ["x.cpp", "z.cpp"]}, "same_body": {},
               "env_inline": {}, "addresses": {}}
        old_r = {"clones": [], "same_name": {"a": "file-local statics that differ", "gone": "a reason for it"}}
        new = {"clones": [], "same_name": {"a": ["x.cpp", "y.cpp"], "b": ["x.cpp", "w.cpp"]}, "same_body": {},
               "env_inline": {}, "addresses": {}}
        r = cd.carry_reasons(old_r, new, old, "reviewed growth reason here")
        self.assertEqual(r["same_name"], {"a": "file-local statics that differ", "b": "reviewed growth reason here"})
        r2 = cd.carry_reasons({}, new, new, "reviewed growth reason here")
        self.assertEqual(r2["same_name"], {"a": "", "b": ""}, "the growth reason never fills an old entry")

    def test_update_refuses_growth_and_needs_a_reason(self):
        with Tree() as t:
            t.make_baseline()
            cd.write_json(os.path.join(t.root, "tools", "duplicates_reasons.json"), cd.carry_reasons({}, cd.load_baseline(
                os.path.join(t.root, "tools", "duplicates_baseline.json"))))
            t.write("src/game/sa_gamma.cpp", COPY_A)
            run = lambda *a: subprocess.run([sys.executable, os.path.join(REPO, "tools", "check_duplicates.py"), "--root", t.root,  # noqa: E731
                                             "--no-cache", "--update"] + list(a), capture_output=True, text=True)
            r = run()
            self.assertEqual(r.returncode, 1)
            self.assertIn("refusing to grow", r.stdout)
            r = run("--allow-growth")
            self.assertEqual(r.returncode, 1)
            self.assertIn("needs --reason", r.stdout)
            r = run("--allow-growth", "--reason", "to migrate: the gamma trim onto src/util/str.h")
            self.assertEqual(r.returncode, 0, r.stdout)
            reasons = json.load(open(os.path.join(t.root, "tools", "duplicates_reasons.json")))
            self.assertEqual(reasons["same_name"]["trim"], "to migrate: the gamma trim onto src/util/str.h")


class MarkerTest(unittest.TestCase):
    def test_marker_needs_reason_and_a_finding(self):
        with Tree() as t:
            t.write("src/game/sa_gamma.cpp", COPY_A.replace("        // Trims", "        // dup-ok: test\n        // Trims"))
            t.write("src/game/sa_delta.cpp", "namespace d {\n// dup-ok: an old copy that was removed long ago\nint one() { return 1; }\n}\n")
            t.write("tools/marker_tool.py", 'TEXT = "// dup-ok: x"  # a string, not a marker\n')
            ms = cd.marker_report(t.index(), t.root, cd.current_state(t.index(), t.root))
            got = {(r, active) for r, n, reason, active in ms}
            self.assertEqual(got, {("src/game/sa_gamma.cpp", True), ("src/game/sa_delta.cpp", False)})
            rules = sorted(p["rule"] for p in cd.marker_problems(ms))
            self.assertEqual(rules, ["dup-ok-reason", "dup-ok-stale"])
            t.write("src/game/sa_gamma.cpp", COPY_A.replace("        // Trims",
                                                             "        // dup-ok: the gamma test needs its own trim here\n        // Trims"))
            ms = cd.marker_report(t.index(), t.root, cd.current_state(t.index(), t.root))
            self.assertEqual([p["path"].split(":")[0] for p in cd.marker_problems(ms)], ["src/game/sa_delta.cpp"])

    def test_same_name_counts_per_language(self):
        with Tree() as t:
            body = "\n".join("    x%d = x%d + %d" % (i, i, i) for i in range(12))
            t.write("tools/one_tool.py", "def trim(x0):\n%s\n    return x0\n" % body.replace("x%d" % 0, "x0"))
            st = cd.same_name_state(t.index())
            self.assertNotIn("trim", st, "a C++ trim and one Python trim are not copies")
            t.write("tools/two_tool.py", "def trim(x0):\n    y = [x0] * 30\n    return sum(y) + len(y) + max(y) + min(y) + 1 + 2 + 3\n")
            st = cd.same_name_state(t.index())
            self.assertEqual(sorted(st.get("trim", {})), ["tools/one_tool.py", "tools/two_tool.py"])


class NewFunctionTest(unittest.TestCase):
    def test_lists_new_items_and_fails_on_copies(self):
        with Tree(use_git=True) as t:
            git(t.root, "checkout", "-q", "-b", "feature")
            t.write("src/game/sa_addr.h", "namespace gtasa::addr {\n    constexpr uint32_t kClockMs = 0x0066B0F0u; // CTimer, doc\n}\n")
            git(t.root, "add", "-A")
            git(t.root, "commit", "-q", "-m", "addr home")
            base = git(t.root, "rev-parse", "HEAD").strip()
            t.write("src/game/sa_gamma.cpp", COPY_A.replace("    }\n}\n", """        int brandNewThing(int v) { return v * 7 + 3; }
        // copied
        bool inRam(unsigned a, unsigned n) { return a + n > a; }
        constexpr uint32_t kClock = 0x0066B0F0u;
    }
    uint32_t readClock() { return 0x0066B0F0u; }
}
"""))
            r = nfc.run(t.root, base, index=ci.load(t.root, cache=False))
            by = {i["name"]: i for i in r["items"]}
            self.assertIn("gtasa::gamma::brandNewThing", by)
            self.assertEqual(by["gtasa::gamma::brandNewThing"]["fails"], [])
            self.assertTrue(any("same name" in x for x in by["gtasa::gamma::trim"]["fails"]), by["gtasa::gamma::trim"])
            self.assertTrue(any("same body" in x for x in by["gtasa::gamma::trim"]["fails"]))
            self.assertTrue(any("src/game/sa_alpha.cpp" in x for x in by["gtasa::gamma::inRam"]["fails"]))
            self.assertTrue(any("kClockMs" in x for x in by["kClock"]["fails"]), by["kClock"])
            lit = [i for i in r["items"] if i["kind"] == "address"]
            self.assertTrue(lit and any("kClockMs" in x for i in lit for x in i["fails"]), lit)
            self.assertGreaterEqual(r["fails"], 3)
            # a marked copy is reported but does not fail
            t.write("src/game/sa_gamma.cpp", COPY_A.replace("        // Trims", "        // dup-ok: the gamma test keeps its own trim\n        // Trims"))
            r = nfc.run(t.root, base, index=ci.load(t.root, cache=False))
            self.assertEqual(r["fails"], 0, r)

    def test_committed_mode_ignores_the_working_tree(self):
        with Tree(use_git=True) as t:
            git(t.root, "checkout", "-q", "-b", "feature")
            t.write("src/game/sa_gamma.cpp", COPY_A)
            r = nfc.run(t.root, None, committed=True, index=ci.load(t.root, cache=False))
            self.assertEqual(r["items"], [], "nothing committed yet")
            r = nfc.run(t.root, None, index=ci.load(t.root, cache=False))
            self.assertTrue(any(i["name"] == "gtasa::gamma::trim" for i in r["items"]), "the working tree counts by default")


class InstallHooksTest(unittest.TestCase):
    def repo(self):
        root = tempfile.mkdtemp(prefix="guardhooks_")
        git(root, "init", "-q", "-b", "main")
        with open(os.path.join(root, "a.txt"), "w") as f:
            f.write("a\n")
        git(root, "add", "-A")
        git(root, "commit", "-q", "-m", "a")
        self.addCleanup(shutil.rmtree, root, True)
        return os.path.realpath(root)

    def quiet(self, *argv):
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = ih.main(list(argv))
        return rc, buf.getvalue()

    def test_install_keeps_existing_hook_and_uninstall_restores(self):
        root = self.repo()
        hooks = os.path.join(root, ".git", "hooks")
        with open(os.path.join(hooks, "pre-commit"), "w") as f:
            f.write("#!/bin/sh\necho mine\n")
        os.chmod(os.path.join(hooks, "pre-commit"), 0o755)
        rc, out = self.quiet(root)
        self.assertEqual(rc, 0, out)
        self.assertTrue(ih.is_ours(os.path.join(hooks, "pre-commit")))
        self.assertTrue(ih.is_ours(os.path.join(hooks, "pre-merge-commit")))
        self.assertTrue(os.path.exists(os.path.join(hooks, "pre-commit" + ih.BACKUP)))
        rc, out = self.quiet(root, "--uninstall")
        self.assertEqual(rc, 0)
        with open(os.path.join(hooks, "pre-commit")) as f:
            self.assertIn("echo mine", f.read())
        self.assertFalse(os.path.exists(os.path.join(hooks, "pre-merge-commit")))

    def test_linked_worktree_is_refused_then_local(self):
        root = self.repo()
        hooks = os.path.join(root, ".git", "hooks")
        with open(os.path.join(hooks, "pre-push"), "w") as f:
            f.write("#!/bin/sh\nexit 0\n")
        os.chmod(os.path.join(hooks, "pre-push"), 0o755)
        wt = os.path.join(root + "_wt")
        git(root, "worktree", "add", "-q", wt, "-b", "side")
        self.addCleanup(shutil.rmtree, wt, True)
        rc, out = self.quiet(wt)
        self.assertEqual(rc, 2)
        self.assertIn("linked worktree", out)
        self.assertFalse(os.path.exists(os.path.join(hooks, "pre-commit")), "nothing written to the shared folder")
        rc, out = self.quiet(wt, "--worktree-local")
        self.assertEqual(rc, 2)
        self.assertIn("extensions.worktreeConfig", out)
        git(root, "config", "extensions.worktreeConfig", "true")
        rc, out = self.quiet(wt, "--worktree-local")
        self.assertEqual(rc, 0, out)
        L = ih.layout(wt)
        self.assertTrue(L["hooks"].endswith(ih.LOCAL_DIR), L)
        self.assertTrue(ih.is_ours(os.path.join(L["hooks"], "pre-commit")))
        self.assertTrue(os.path.exists(os.path.join(L["hooks"], "pre-push")), "the push rules keep running")
        self.assertFalse(os.path.exists(os.path.join(hooks, "pre-commit")), "the main checkout is untouched")
        self.assertEqual(ih.layout(root)["hooks"], hooks)
        rc, out = self.quiet(wt, "--uninstall")
        self.assertEqual(rc, 0)
        self.assertEqual(ih.layout(wt)["worktree_hooks_path"], "")


class GateScriptTest(unittest.TestCase):
    def test_list(self):
        r = subprocess.run(["sh", os.path.join(REPO, "tools", "hooks", "pre-merge-gates.sh"), "--list"], capture_output=True,
                           text=True, cwd=REPO)
        self.assertEqual(r.returncode, 0, r.stderr)
        for g in ("duplicates", "platform_rules", "docs", "offline_setup", "i18n", "unittest", "env_switches", "new_functions",
                  "shaders"):
            self.assertIn(g, r.stdout)


if __name__ == "__main__":
    unittest.main()
