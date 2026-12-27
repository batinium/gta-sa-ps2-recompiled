#!/usr/bin/env python3
"""The guards that stop a bad state from passing (each test shows the guard REALLY blocks, and that a good state passes):
tools/run_gates.py (+ the hook wrappers of tools/install_hooks.py), tools/freshness.py, tools/release_check.py,
tools/claims_check.py. Scratch repositories in a temp folder only.

    python3 -m unittest discover -s tests/tools -p 'test_guardrails.py' -v
"""
import json, os, shutil, subprocess, sys, tempfile, time, unittest  # noqa: E401
import io
from contextlib import redirect_stdout
from unittest import mock

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(REPO, "tools")
sys.path.insert(0, TOOLS)
import claims_check as cc  # noqa: E402
import freshness as fr  # noqa: E402
import install_hooks as ih  # noqa: E402
import release_check as rc  # noqa: E402
import run_gates as rg  # noqa: E402

GIT_ENV = {k: v for k, v in os.environ.items() if k not in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_COMMON_DIR")}
GIT_ENV.update(GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@t", GIT_COMMITTER_NAME="t", GIT_COMMITTER_EMAIL="t@t", GIT_CONFIG_NOSYSTEM="1",
               HOME=tempfile.gettempdir(), SA_FRESH_STRICT="")


def slurp(path):
    with open(path) as f:
        return f.read()


def git(root, *args, check=True):
    r = subprocess.run(["git", "-C", root] + list(args), capture_output=True, text=True, env=GIT_ENV)
    if check and r.returncode != 0:
        raise AssertionError("git %s: %s" % (" ".join(args), r.stderr))
    return r


def put(root, rel, text, mode=None):
    p = os.path.join(root, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w") as f:
        f.write(text)
    if mode:
        os.chmod(p, mode)
    return p


def scratch_repo(test, files=None):
    root = os.path.realpath(tempfile.mkdtemp(prefix="guardrails_"))
    test.addCleanup(shutil.rmtree, root, True)
    git(root, "init", "-q", "-b", "main")
    put(root, ".gitignore", "build/\n")
    for rel, text in (files or {"a.txt": "a\n"}).items():
        put(root, rel, text)
    git(root, "add", "-A")
    git(root, "commit", "-q", "-m", "first")
    return root


def py(code):
    """A command for the system's shell that runs `code` on this Python: `true`, `sleep` and `a; exit 1` exist only in a Unix shell."""
    return '"%s" -c "%s"' % (sys.executable, code)


TRUE = py("pass")


def gate(name, cmd, sets=("commit", "merge"), timeout=20, files=()):
    return (name, cmd, tuple(sets), timeout, list(files))


def run_gates_quiet(root, which, gates, **kw):
    out = []
    rcode, results = rg.run_all(root, which, gates=gates, out=out.append, jobs=4, **kw)
    return rcode, results, "\n".join(out)


class GateRunnerTest(unittest.TestCase):
    def setUp(self):
        self.root = scratch_repo(self)

    def test_passing_gates_pass(self):
        rcode, res, _ = run_gates_quiet(self.root, "merge", [gate("a", TRUE), gate("b", "echo fine")])
        self.assertEqual(rcode, 0)
        self.assertEqual([r["status"] for r in res], ["ok", "ok"])

    def test_a_failing_gate_blocks(self):
        rcode, _res, out = run_gates_quiet(self.root, "commit", [gate("good", TRUE), gate("bad", py("print('nine problems'); raise SystemExit(1)"))])
        self.assertEqual(rcode, 1)
        self.assertIn("FAIL  bad", out)
        self.assertIn("nine problems", out)

    def test_a_gate_that_hangs_is_a_failure(self):
        start = time.time()
        rcode, res, out = run_gates_quiet(self.root, "commit", [gate("slow", py("import time; time.sleep(30)"), timeout=1)])
        self.assertEqual(rcode, 1)
        self.assertLess(time.time() - start, 15)
        self.assertEqual(res[0]["status"], "FAIL")
        self.assertIn("TIMEOUT", res[0]["reason"])

    def test_a_skipped_gate_is_not_a_pass_in_merge_but_not_in_commit_set(self):
        g = [gate("needs_build", TRUE, files=["build/never_built"])]
        rcode, res, out = run_gates_quiet(self.root, "merge", g)
        self.assertEqual(rcode, 1, out)
        self.assertEqual(res[0]["status"], "SKIP")
        self.assertIn("NOT PASSED", out)
        self.assertIn("could not run", out)
        # the commit set does not contain a merge-only gate at all
        rcode, res, _ = run_gates_quiet(self.root, "commit", [gate("m", TRUE, sets=("merge",), files=["nope"])])
        self.assertEqual((rcode, res), (0, []))

    def test_allowed_skip_and_explicit_exception(self):
        g = [gate("needs_build", TRUE, files=["build/never_built"])]
        rcode, _r, out = run_gates_quiet(self.root, "merge", g, allow="needs_build")
        self.assertEqual(rcode, 0, out)
        old = dict(rg.ALLOWED_SKIPS)
        rg.ALLOWED_SKIPS["needs_build"] = "a reason"
        try:
            self.assertEqual(run_gates_quiet(self.root, "merge", g)[0], 0)
        finally:
            rg.ALLOWED_SKIPS.clear()
            rg.ALLOWED_SKIPS.update(old)

    def test_exit_77_is_a_skip_with_a_reason(self):
        rcode, res, out = run_gates_quiet(self.root, "merge", [gate("x", py("print('no compiler here'); raise SystemExit(77)"))])
        self.assertEqual(rcode, 1)
        self.assertEqual(res[0]["status"], "SKIP")
        self.assertIn("no compiler here", out)

    def test_a_hook_on_an_older_branch_is_not_blocked_by_a_tool_it_lacks(self):
        g = [gate("newer", TRUE, files=["tools/new_tool.py"])]
        rcode, _r, out = run_gates_quiet(self.root, "merge", g, hook="pre-merge-commit")
        self.assertEqual(rcode, 0, out)
        self.assertIn("older branch", out)
        # the same missing tool in a hand / release run (no hook) is not passed
        self.assertEqual(run_gates_quiet(self.root, "merge", g)[0], 1)
        # but a missing BUILD is not excused by a hook
        g = [gate("needs", TRUE, files=["build/sa_not_there"])]
        self.assertEqual(run_gates_quiet(self.root, "merge", g, hook="pre-merge-commit")[0], 1)

    def test_the_tables_keep_the_commit_set_and_add_the_merge_gates(self):
        names = [g[0] for g in rg.select(rg.GATES, "commit")]
        self.assertEqual(names, ["duplicates", "shared_code", "parked", "platform_rules", "docs", "internal_docs", "offline_setup", "features", "i18n",
                                 "old_python", "env_switches", "guest_reads", "shaders", "privacy_hosts", "pack_abi", "tool_key_texts",
                                 "package_paths"])
        merge = [g[0] for g in rg.select(rg.GATES, "merge")]
        for n in names + ["unittest", "new_functions", "f2_layout", "pack_status", "device_pack", "mods_gamefolder", "mods_parity", "modkeys", "claims"]:
            self.assertIn(n, merge)
        self.assertEqual(len(set(merge)), len(merge))
        for g in rg.GATES:  # every gate names the files it needs, and they exist in this tree (or are the build)
            for f in g[4]:
                self.assertTrue(f in ("game", "launcher") or os.path.exists(os.path.join(REPO, f)), "%s needs %s" % (g[0], f))


class UnchangedTest(unittest.TestCase):
    """A gate that passed is left out only while every file it reads is the same."""

    def setUp(self):
        self.root = scratch_repo(self)
        put(self.root, "tools/x_check.py", "import helper\nP = os.path.join(ROOT, 'src', 'a.cpp')\n")
        put(self.root, "tools/helper.py", "")
        put(self.root, "src/a.cpp", '#include "b.h"\n')
        put(self.root, "src/b.h", "int b;\n")
        put(self.root, "src/other.h", "int c;\n")
        self.ran = os.path.join(self.root, ".git", "ran")
        self.gates = [gate("x", 'echo run >> "%s"' % self.ran)]
        old = dict(rg.INPUTS)
        self.addCleanup(lambda: (rg.INPUTS.clear(), rg.INPUTS.update(old)))
        rg.INPUTS["x"] = ["tools/x_check.py"]

    def runs(self, **kw):
        before = len(slurp(self.ran).splitlines()) if os.path.exists(self.ran) else 0
        rcode, _res, out = run_gates_quiet(self.root, "merge", self.gates, **kw)
        self.assertEqual(rcode, 0, out)
        return len(slurp(self.ran).splitlines()) - before

    def test_runs_again_only_when_an_input_changed(self):
        self.assertEqual(self.runs(reuse=True), 1)
        self.assertEqual(self.runs(reuse=True), 0)
        put(self.root, "src/other.h", "int d;\n")  # not an input
        self.assertEqual(self.runs(reuse=True), 0)
        for rel in ("src/b.h", "src/a.cpp", "tools/helper.py", "tools/x_check.py"):
            put(self.root, rel, slurp(os.path.join(self.root, rel)) + "\n")
            self.assertEqual(self.runs(reuse=True), 1, rel)
            self.assertEqual(self.runs(reuse=True), 0, rel)
        self.assertEqual(self.runs(), 1)  # release_check: every gate, always

    def test_a_failure_is_never_remembered(self):
        g = [gate("x", "exit 1")]
        for _ in range(2):
            self.assertEqual(run_gates_quiet(self.root, "merge", g, reuse=True)[0], 1)

    def test_every_listed_gate_exists_and_names_files_that_exist(self):
        import gate_inputs
        tree = gate_inputs.Tree(REPO)
        names = {g[0] for g in rg.split_unit_tests(rg.GATES, REPO)}
        for name, specs in rg.INPUTS.items():
            if name != "x":
                self.assertIn(name, names)
                for s in specs:
                    self.assertTrue(tree.named(s.lstrip("=")), "%s: %s" % (name, s))


class HookTest(unittest.TestCase):
    def merge_side(self, env):
        git(self.root, "merge", "--abort", check=False)  # a blocked merge stays half done
        return subprocess.run(["git", "-C", self.root, "merge", "--no-ff", "-m", "m", "side"], capture_output=True, text=True, env=env)

    """The installed wrappers, in a scratch repository, with a scratch copy of the gate script and a table of our own."""

    def setUp(self):
        self.root = scratch_repo(self, {"a.txt": "a\n"})
        for rel in ("tools/hooks/pre-merge-gates.sh", "tools/run_gates.py"):
            put(self.root, rel, slurp(os.path.join(REPO, rel)), 0o755)
        git(self.root, "add", "-A")
        git(self.root, "commit", "-q", "-m", "gates")
        with redirect_stdout(io.StringIO()):
            self.assertEqual(ih.main([self.root]), 0)
        self.table = os.path.join(tempfile.mkdtemp(prefix="guardtable_"), "t.json")
        self.addCleanup(shutil.rmtree, os.path.dirname(self.table), True)

    def commit(self, gates, *extra):
        with open(self.table, "w") as f:
            json.dump(gates, f)
        put(self.root, "b.txt", str(time.time()))
        git(self.root, "add", "-A")
        env = dict(GIT_ENV, SA_GATES_TABLE=self.table, PYTHON=sys.executable)
        return subprocess.run(["git", "-C", self.root, "commit", "-q", "-m", "x"] + list(extra), capture_output=True, text=True, env=env)

    def test_commit_with_a_failing_gate_is_blocked_and_a_good_one_passes(self):
        r = self.commit([gate("bad", py("print('broken'); raise SystemExit(1)"))])
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("FAIL  bad", r.stdout + r.stderr)
        self.assertEqual(self.commit([gate("good", TRUE)]).returncode, 0)

    def test_no_verify_is_the_one_way_around(self):
        self.assertEqual(self.commit([gate("bad", "exit 1")], "--no-verify").returncode, 0)

    def test_merge_hook_blocks_a_merge_when_a_merge_gate_fails(self):
        git(self.root, "checkout", "-q", "-b", "side")
        put(self.root, "s.txt", "s\n")
        git(self.root, "add", "-A")
        git(self.root, "commit", "-q", "-m", "side", "--no-verify")
        git(self.root, "checkout", "-q", "main")
        put(self.root, "m.txt", "m\n")
        git(self.root, "add", "-A")
        git(self.root, "commit", "-q", "-m", "main", "--no-verify")
        with open(self.table, "w") as f:  # fails only in the merge set, as a gate of the merge set would
            json.dump([gate("merge_only", "exit 1", sets=("merge",))], f)
        env = dict(GIT_ENV, SA_GATES_TABLE=self.table, PYTHON=sys.executable)
        r = self.merge_side(env)
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("FAIL  merge_only", r.stdout + r.stderr)
        # a gate that cannot run counts as not passed at the merge
        with open(self.table, "w") as f:
            json.dump([gate("needs_game", TRUE, sets=("merge",), files=["build/sa_not_built"])], f)
        r = self.merge_side(env)
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("NOT PASSED", r.stdout + r.stderr)
        with open(self.table, "w") as f:
            json.dump([gate("ok", TRUE, sets=("merge",))], f)
        r = self.merge_side(env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_an_older_branch_without_the_gate_files_is_never_blocked(self):
        git(self.root, "checkout", "-q", "--orphan", "old")
        git(self.root, "rm", "-rq", "--cached", ".")
        for rel in ("tools/hooks/pre-merge-gates.sh", "tools/run_gates.py", "b.txt"):
            if os.path.exists(os.path.join(self.root, rel)):
                os.remove(os.path.join(self.root, rel))
        put(self.root, "old.txt", "old\n")
        git(self.root, "add", "-A")
        r = subprocess.run(["git", "-C", self.root, "commit", "-q", "-m", "old"], capture_output=True, text=True, env=GIT_ENV)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("NOT run", r.stdout + r.stderr)
        # a branch with the OLD script (no runner) runs what it has
        put(self.root, "tools/hooks/pre-merge-gates.sh", "#!/bin/sh\necho old script ran\nexit 1\n", 0o755)
        put(self.root, "c.txt", "c\n")
        git(self.root, "add", "-A")
        r = subprocess.run(["git", "-C", self.root, "commit", "-q", "-m", "c"], capture_output=True, text=True, env=GIT_ENV)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("old script ran", r.stdout + r.stderr)


class InstallStatusTest(unittest.TestCase):
    def installer(self, *argv):
        text = io.StringIO()
        with redirect_stdout(text):
            return ih.main(list(argv)), text.getvalue()

    def test_status_reports_missing_installed_old_and_leaves_pre_push_alone(self):
        root = scratch_repo(self)
        hooks = os.path.join(root, ".git", "hooks")
        push = put(root, ".git/hooks/pre-push", "#!/bin/sh\nexit 0\n", 0o755)
        before = slurp(push)
        wt = root + "_wt"
        git(root, "worktree", "add", "-q", wt, "-b", "side")
        self.addCleanup(shutil.rmtree, wt, True)
        code, out = self.installer(wt, "--status")
        self.assertEqual(code, 1)
        self.assertIn("MISSING", out)
        self.assertIn("2 worktree(s), 1 hooks folder(s)", out)
        self.assertEqual(self.installer(root)[0], 0)
        code, out = self.installer(wt, "--status")
        self.assertEqual(code, 0, out)
        # an older wrapper (the one before the commit / merge sets) is "old"
        old = ih.WRAPPER.format(mark=ih.MARK, version="v1", name="pre-commit", backup=ih.BACKUP).replace("v1", "")
        put(root, ".git/hooks/pre-commit", old, 0o755)
        code, out = self.installer(root, "--status")
        self.assertEqual(code, 1)
        self.assertIn("OLD", out)
        self.assertEqual(self.installer(root, "--hooks", "pre-push")[0], 2)
        self.assertEqual(self.installer(root, "--uninstall", "--hooks", "pre-push")[0], 2)
        self.assertEqual(slurp(push), before, "the pre-push hook is never touched")
        self.assertTrue(os.access(push, os.X_OK))
        self.assertEqual(sorted(os.listdir(hooks)).count("pre-push"), 1)


def make_tree(root, version="0.2.0"):
    """The source files a game build is made from, in a scratch repository root (committed)."""
    put(root, "VERSION", version + "\n")
    put(root, "NEWS", "%s: The new thing works.\n" % version)
    put(root, "CMakeLists.txt", "project(x)\n")
    put(root, "src/game/a.cpp", "int a;\n")
    put(root, "launcher/l.cpp", "int l;\n")
    put(root, "src/util/u.h", "int u;\n")
    put(root, "tools/games/sa.json", json.dumps({"id": "sa", "tools": "tools"}))
    git(root, "add", "-A")
    git(root, "commit", "-q", "-m", "tree")


def stamp_game(root, exe=None):
    import toolchain as tc
    exe = exe or os.path.join(root, "build", "sa")
    put(root, os.path.relpath(exe, root), "binary")
    with open(os.path.join(os.path.dirname(exe), "build_info.json"), "w") as f:
        json.dump({"inputs_hash": tc.game_inputs_hash(root, cache=False), "commit": fr.head_commit(root)}, f)
    return exe


class FreshnessTest(unittest.TestCase):
    def test_game_current_stale_unknown_and_missing(self):
        root = scratch_repo(self)
        make_tree(root)
        exe = stamp_game(root)
        self.assertEqual(fr.check("game", exe, root)["status"], "current")
        put(root, "src/game/a.cpp", "int a; int changed;\n")  # a source edit: the binary is older than the tree
        r = fr.check("game", exe, root)
        self.assertEqual(r["status"], "stale")
        self.assertIn("build it again", r["detail"])
        put(root, "docs/x.md", "text\n")  # docs are not game inputs
        git(root, "checkout", "-q", "--", "src/game/a.cpp")
        self.assertEqual(fr.check("game", exe, root)["status"], "current")
        os.remove(os.path.join(root, "build", "build_info.json"))
        self.assertEqual(fr.check("game", exe, root)["status"], "unknown")
        os.remove(exe)
        self.assertEqual(fr.check("game", exe, root)["status"], "missing")

    def test_guard_prints_one_loud_line_and_strict_refuses(self):
        root = scratch_repo(self)
        make_tree(root)
        exe = stamp_game(root)
        put(root, "src/game/a.cpp", "int changed;\n")
        lines = []
        r = fr.guard("game", exe, strict=False, root=root, out=lines.append)
        self.assertEqual(r["status"], "stale")
        self.assertEqual(len(lines), 1)
        self.assertIn("STALE BINARY", lines[0])
        with self.assertRaises(SystemExit) as cm:
            fr.guard("game", exe, strict=True, root=root, out=lines.append)
        self.assertEqual(cm.exception.code, 1)
        # a current binary is silent; an unstamped one only stops in strict
        git(root, "checkout", "-q", "--", "src/game/a.cpp")
        lines.clear()
        fr.guard("game", exe, strict=True, root=root, out=lines.append)
        self.assertEqual(lines, [])
        os.remove(os.path.join(root, "build", "build_info.json"))
        fr.guard("game", exe, strict=False, root=root, out=lines.append)
        self.assertEqual(lines, [])
        with self.assertRaises(SystemExit):
            fr.guard("game", exe, strict=True, root=root, out=lines.append)

    def test_launcher_and_apk_stamps(self):
        root = scratch_repo(self)
        make_tree(root)
        exe = put(root, "build/launcher/GTASALauncher", "bin")
        info = os.path.join(root, "build", "launcher", "launcher_info.json")
        fr.record_stamp(info, "launcher", root, fr.LAUNCHER_INPUTS)
        self.assertEqual(fr.check("launcher", exe, root, info)["status"], "current")
        put(root, "launcher/l.cpp", "int l2;\n")
        self.assertEqual(fr.check("launcher", exe, root, info)["status"], "stale")
        apk = put(root, "build/out/app.apk", "apk")
        self.assertEqual(fr.check("apk", apk, root)["status"], "unknown")
        fr.record_stamp(apk + ".build_info.json", "apk", root, inputs_hash=fr.apk_hash(root))
        self.assertEqual(fr.check("apk", apk, root)["status"], "current")
        put(root, "src/game/a.cpp", "int moved;\n")
        self.assertEqual(fr.check("apk", apk, root)["status"], "stale")

    def test_apk_hash_ignores_gradle_outputs_but_tracks_app_and_launcher(self):
        root = scratch_repo(self)
        make_tree(root)
        put(root, "android/app/src/main/AndroidManifest.xml", "<manifest/>\n")
        apk = put(root, "build/out/app.apk", "apk")
        fr.record_stamp(apk + ".build_info.json", "apk", root, inputs_hash=fr.apk_hash(root))
        for path in ("android/.gradle/cache", "android/build/output", "android/app/build/output",
                     "android/app/.cxx/cache", "android/local.properties"):
            put(root, path, "generated")
        self.assertEqual(fr.check("apk", apk, root)["status"], "current")
        for path in ("android/app/src/main/AndroidManifest.xml", "launcher/l.cpp", "tools/games/sa.json"):
            with open(os.path.join(root, path)) as f:
                original = f.read()
            put(root, path, json.dumps({"id": "sa", "tools": "tools", "changed": True}) if path.endswith("sa.json") else "changed input")
            self.assertEqual(fr.check("apk", apk, root)["status"], "stale", path)
            put(root, path, original)

    def test_apk_stamp_selects_its_game_inputs(self):
        import games
        root = scratch_repo(self)
        make_tree(root)
        put(root, "tools/games/bully.json", json.dumps({"id": "bully", "tools": "games/bully/tools"}))
        put(root, "games/bully/game.cpp", "int bully;\n")
        put(root, "game/sa/config.toml", "sa input\n")
        game = games.load("bully", root=root)
        apk = put(root, "build/out/bully.apk", "apk")
        stamp = apk + ".build_info.json"
        fr.record_stamp(stamp, "apk", root, extra={"game": "bully"}, inputs_hash=fr.apk_hash(root, game))
        self.assertEqual(fr.check("apk", apk, root)["status"], "current")
        put(root, "game/sa/config.toml", "changed SA input\n")
        self.assertEqual(fr.check("apk", apk, root)["status"], "current")
        put(root, "games/bully/game.cpp", "int changed_bully;\n")
        self.assertEqual(fr.check("apk", apk, root)["status"], "stale")
        for invalid in ("../sa", "missing", "", None):
            fr.record_stamp(stamp, "apk", root, extra={"game": invalid}, inputs_hash=fr.apk_hash(root))
            self.assertEqual(fr.check("apk", apk, root)["status"], "unknown")

    def test_the_hidden_game_harness_calls_the_guard(self):
        import gamectl
        root = scratch_repo(self)
        make_tree(root)
        exe = stamp_game(root)
        with open(os.path.join(root, "build", "build_info.json"), "w") as f:
            json.dump({"inputs_hash": "0" * 64, "commit": "abc"}, f)  # built from something else than the tree of THIS checkout
        buf = io.StringIO()
        data = tempfile.mkdtemp(prefix="guarddata_")
        self.addCleanup(shutil.rmtree, data, True)
        with redirect_stdout(buf):
            gamectl.HiddenGame(exe, None, data, 47999, start=False, copy_exe=False, copy_data=False, work=data)
        self.assertIn("STALE BINARY", buf.getvalue())
        with self.assertRaises(SystemExit):
            gamectl.HiddenGame(exe, None, data, 47999, start=False, copy_exe=False, copy_data=False, work=data, strict_fresh=True)


    def test_a_control_port_that_cannot_be_opened_ends_the_wait(self):
        import gamectl
        work = tempfile.mkdtemp(prefix="guardport_")
        self.addCleanup(shutil.rmtree, work, True)
        g = object.__new__(gamectl.HiddenGame)  # a game that runs on and says in its log that it has no port
        g.port, g.log_path, g.log = 1, os.path.join(work, "game.log"), open(os.path.join(work, "game.log"), "w")
        self.addCleanup(g.log.close)
        g.log.write("[control] cannot listen on 127.0.0.1:1 (another game running?)\n")
        g.log.flush()
        g.proc = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"])
        self.addCleanup(g.proc.wait)
        self.addCleanup(g.proc.kill)
        buf, start = io.StringIO(), time.time()
        with redirect_stdout(buf), self.assertRaises(SystemExit) as end:
            g.wait(30)
        self.assertEqual(end.exception.code, 2)
        self.assertLess(time.time() - start, 20)
        self.assertIn("could not open control port 1", buf.getvalue())

    def test_a_failed_gate_shows_what_failed_further_up(self):
        import run_gates
        lines = ["ok    %d" % i for i in range(100)]
        self.assertEqual(run_gates.shown_output(lines), "\n".join(lines[-40:]))
        lines[7] = "FAIL  the seventh step"
        shown = run_gates.shown_output(lines)
        self.assertIn("FAIL  the seventh step", shown)
        self.assertNotIn("ok    8\n", shown)
        self.assertEqual(run_gates.shown_output(["FAIL x"] * 200).count("FAIL x"), 70)


class ReleaseCheckTest(unittest.TestCase):
    def setUp(self):
        self.root = scratch_repo(self)
        make_tree(self.root)
        self.exe = stamp_game(self.root)
        put(self.root, ".gitignore", "build/\nout/\n")
        self.race = "examples/mods/multiplayer-race/scripts/race.lua"
        put(self.root, self.race, "-- a race\nlocal line = 'of the races'\n")
        git(self.root, "add", "-A")
        git(self.root, "commit", "-q", "-m", "ignore")
        self.exe = stamp_game(self.root)
        with open(self.exe, "a") as f:  # the races are part of the program
            f.write(slurp(os.path.join(self.root, self.race)))
        self.out = os.path.join(self.root, "build", "release_check.json")
        self.notes = os.path.join(self.root, "out", "notes.md")
        os.makedirs(os.path.dirname(self.notes), exist_ok=True)
        with open(self.notes, "w") as f:
            f.write("New in 0.2.0: The new thing works.\n\n- APK: 0.2.0\n")
        self.gates = [gate("g1", TRUE), gate("g2", TRUE, sets=("merge",))]
        self.live = [("one", TRUE, 20)]

    def args(self, **kw):
        ns = dict(root=self.root, game=self.exe, launcher=None, apk=None, pack=None, notes=self.notes,
                  manual=os.path.join(self.root, "build", "release_manual.json"), out=self.out)
        ns.update(kw)
        return type("A", (), ns)

    def go(self, gates=None, live=None, **kw):
        buf = io.StringIO()
        with redirect_stdout(buf):
            code = rc.run(self.root, self.args(**kw), gates=gates or self.gates, live=live or self.live, generated=lambda r, rep: rep.add("generated_code", rc.PASS, "current"))
        with open(self.out) as f:
            return code, json.load(f), buf.getvalue()

    def status(self, report, name):
        return next(c["status"] for c in report["checks"] if c["name"] == name)

    def test_a_package_without_the_races_is_refused(self):
        self.assertEqual(self.status(self.go()[1], "races_in_game"), "passed")
        with open(self.exe, "w") as f:
            f.write("a game without them")
        code, rep, _ = self.go()
        self.assertEqual((code, self.status(rep, "races_in_game")), (1, rc.FAIL))
        app = os.path.join(self.root, "out", "GTASALauncher.app")
        source = os.path.join(app, "Contents", "Resources", "source")
        os.makedirs(source)
        report = rc.Report()
        with redirect_stdout(io.StringIO()):
            rc.check_races(self.root, report, "launcher", app)
            put(source, self.race, "-- a race\n")
            rc.check_races(self.root, report, "launcher", app)
        self.assertEqual([c["status"] for c in report.checks], [rc.FAIL, rc.PASS])

    def test_the_source_in_a_package_holds_the_races_and_no_other_example(self):
        import build
        self.assertFalse(build.not_needed("examples/mods/multiplayer-race/mod.ini"))
        self.assertTrue(build.not_needed("examples/mods/multiplayer-tag/mod.ini"))
        self.assertTrue(build.not_needed("tests/race_mod/race_check.lua"))
        self.assertFalse(build.not_needed("modes/lib/mode.lua"))

    def test_a_package_without_a_mode_is_refused(self):
        put(self.root, "modes/lib/mode.lua", "-- shared by the modes\n")
        put(self.root, "modes/tag/scripts/main.lua", "-- a game of tag\n")
        put(self.root, "modes/template/scripts/main.lua", "-- only to copy\n")
        report = rc.Report()
        with redirect_stdout(io.StringIO()):
            rc.check_races(self.root, report, "game", self.exe)
            with open(self.exe, "a") as f:
                f.write("-- shared by the modes\n-- a game of tag\n")
            rc.check_races(self.root, report, "game", self.exe)
        self.assertEqual([c["status"] for c in report.checks], [rc.FAIL, rc.PASS])

    def test_a_good_state_passes_and_the_report_names_what_only_a_person_can_test(self):
        code, rep, out = self.go()
        self.assertEqual(code, 0, out)
        self.assertEqual(rep["verdict"], "READY (machine checks)")
        self.assertEqual(rep["commit"], fr.head_commit(self.root))
        for k in ("date", "machine", "version"):
            self.assertTrue(rep[k])
        self.assertTrue(all(c["status"] in ("passed", "NOT RUN") for c in rep["checks"]))
        self.assertEqual(self.status(rep, "launcher_fresh"), "NOT RUN")  # not given: shown, not a pass
        self.assertEqual([h["name"] for h in rep["human_only"]],
                         ["windows_vulkan", "windows_directx", "phone", "steam_deck", "achievements_account"])
        self.assertTrue(all(h["status"] == "not tested" for h in rep["human_only"]))
        self.assertEqual(self.status(rep, "live:one"), "passed")

    def test_only_a_person_can_mark_a_manual_test_done(self):
        with open(os.path.join(self.root, "build", "release_manual.json"), "w") as f:
            json.dump({"phone": {"tester": "Ada", "date": "2026-12-01"}, "steam_deck": {"tester": "", "date": "2026-12-01"},
                       "windows_vulkan": {"tester": "Bo", "date": "2999-01-01"}}, f)
        _c, rep, _o = self.go()
        h = {x["name"]: x for x in rep["human_only"]}
        self.assertEqual(h["phone"]["status"], "tested")
        self.assertEqual(h["phone"]["tester"], "Ada")
        self.assertEqual(h["steam_deck"]["status"], "not tested")  # no name
        self.assertEqual(h["windows_vulkan"]["status"], "not tested")  # a date in the future

    def test_refuses_a_dirty_tree(self):
        put(self.root, "stray.txt", "x")
        code, rep, out = self.go()
        self.assertEqual(code, 1)
        self.assertEqual(self.status(rep, "tree_clean"), "failed")
        self.assertEqual(rep["verdict"], "REFUSED")
        self.assertIn("REFUSED", out)

    def test_refuses_a_game_that_is_not_from_this_tree_and_runs_no_live_check_on_it(self):
        put(self.root, "src/game/a.cpp", "int newer;\n")
        git(self.root, "add", "-A")
        git(self.root, "commit", "-q", "-m", "newer source")
        code, rep, _o = self.go()
        self.assertEqual(code, 1)
        self.assertEqual(self.status(rep, "game_fresh"), "failed")
        self.assertEqual(self.status(rep, "live:one"), "NOT RUN")

    def test_refuses_an_unstamped_launcher_apk_and_pack(self):
        launcher = put(self.root, "build/launcher/GTASALauncher", "bin")
        code, rep, _o = self.go(launcher=launcher)
        self.assertEqual(code, 1)
        self.assertEqual(self.status(rep, "launcher_fresh"), "failed")
        apk = put(self.root, "build/out/a.apk", "apk")
        self.assertEqual(self.go(apk=apk)[0], 1)
        import zipfile
        pack = os.path.join(self.root, "build", "x.sapack")
        with zipfile.ZipFile(pack, "w") as z:
            z.writestr("pack.json", json.dumps({"commit": "deadbeef", "version": "0.2.0", "generated_inputs": "zzz"}))
        code, rep, _o = self.go(pack=pack)
        self.assertEqual(code, 1)
        self.assertEqual(self.status(rep, "pack_fresh"), "failed")
        with zipfile.ZipFile(pack, "w") as z:
            z.writestr("pack.json", json.dumps({"commit": fr.head_commit(self.root)}))
        self.assertEqual(self.status(self.go(pack=pack)[1], "pack_fresh"), "passed")

    def test_refuses_stale_generated_code(self):
        buf = io.StringIO()
        with redirect_stdout(buf):
            code = rc.run(self.root, self.args(), gates=self.gates, live=self.live,
                          generated=lambda r, rep: rep.add("generated_code", rc.FAIL, "stale generated code: x"))
        self.assertEqual(code, 1)

    def test_refuses_a_failed_or_skipped_merge_gate(self):
        code, rep, _o = self.go(gates=self.gates + [gate("bad", "exit 3")])
        self.assertEqual(code, 1)
        self.assertEqual(self.status(rep, "gate:bad"), "failed")
        code, rep, _o = self.go(gates=self.gates + [gate("skipped", TRUE, files=["build/missing_thing"])])
        self.assertEqual(code, 1)
        self.assertEqual(self.status(rep, "gate:skipped"), "NOT RUN")
        os.environ["SA_GATES_ALLOW_SKIP"] = "skipped"  # a hand exception does not work for a release
        self.addCleanup(os.environ.pop, "SA_GATES_ALLOW_SKIP", None)
        self.assertEqual(self.go(gates=self.gates + [gate("skipped", TRUE, files=["build/missing_thing"])])[0], 1)

    def test_refuses_a_live_check_that_fails_times_out_or_cannot_start(self):
        code, rep, _o = self.go(live=[("f", "exit 2", 20)])
        self.assertEqual((code, self.status(rep, "live:f")), (1, "failed"))
        start = time.time()
        code, rep, _o = self.go(live=[("t", py("import time; time.sleep(30)"), 1)])
        self.assertEqual((code, self.status(rep, "live:t")), (1, "failed"))
        self.assertLess(time.time() - start, 20)
        self.assertIn("TIMEOUT", next(c["reason"] for c in rep["checks"] if c["name"] == "live:t"))

    def test_live_checks_receive_the_game_disc_and_data(self):
        iso = put(self.root, "disc with spaces.iso", "disc")
        data = os.path.join(self.root, "data with spaces")
        os.makedirs(data)
        rep = rc.Report()
        with mock.patch.object(rc.subprocess, "Popen") as popen, redirect_stdout(io.StringIO()):
            popen.return_value.communicate.return_value = ("ok", "")
            popen.return_value.returncode = 0
            rc.check_live(self.root, rep, None, game=self.exe, iso=iso, data=data)
        self.assertEqual([c["status"] for c in rep.checks], [rc.PASS, rc.PASS])
        for call in popen.call_args_list:
            cmd = call.args[0]
            if os.name == "nt":
                for path in (self.exe, iso, data):
                    self.assertIn(subprocess.list2cmdline([path]), cmd)
            else:
                args = rc.shlex.split(cmd)
                for flag, path in (("--exe", self.exe), ("--iso", iso), ("--data", data)):
                    self.assertEqual(args[args.index(flag) + 1], path)
        rep = rc.Report()
        with mock.patch.object(rc.subprocess, "Popen") as popen, redirect_stdout(io.StringIO()):
            rc.check_live(self.root, rep, None, game=self.exe, iso=iso + ".missing", data=data)
        popen.assert_not_called()
        self.assertEqual([c["status"] for c in rep.checks], [rc.NOT_RUN, rc.NOT_RUN])

    def test_refuses_when_version_news_and_notes_disagree(self):
        with open(self.notes, "w") as f:
            f.write("New in 0.2.0: Something else entirely.\n- APK: 0.2.0\n")
        self.assertEqual(self.go()[0], 1)
        with open(self.notes, "w") as f:
            f.write("New in 0.2.0: The new thing works.\n")  # an APK without its line
        apk = put(self.root, "build/out/a.apk", "apk " + slurp(os.path.join(self.root, self.race)))
        fr.record_stamp(apk + ".build_info.json", "apk", self.root, inputs_hash=fr.apk_hash(self.root))
        code, rep, _o = self.go(apk=apk)
        self.assertEqual((code, self.status(rep, "apk_line")), (1, "failed"))
        with open(self.notes, "w") as f:
            f.write("New in 0.2.0: The new thing works.\nAPK: 0.1.0\n")
        self.assertEqual(self.go(apk=apk)[0], 1)
        with open(self.notes, "w") as f:
            f.write("New in 0.2.0: The new thing works.\nAPK: 0.2.0\n")
        self.assertEqual(self.go(apk=apk)[0], 0)
        put(self.root, "NEWS", "0.1.0: Old line from the last release.\n")
        git(self.root, "add", "-A")
        git(self.root, "commit", "-q", "-m", "news")
        self.assertEqual(self.go()[0], 1)

    def test_no_notes_is_not_a_pass(self):
        code, rep, _o = self.go(notes=None)
        self.assertEqual(code, 1)
        self.assertEqual(self.status(rep, "version_lines"), "NOT RUN")

    def test_it_never_pushes_tags_or_uploads(self):
        src = slurp(os.path.join(TOOLS, "release_check.py"))
        code_only = "\n".join(ln for ln in src.splitlines() if not ln.lstrip().startswith(("#", '"', "*", "-")))
        for word in ("git push", "git tag", "curl", "gh release", "upload("):
            self.assertNotIn(word, code_only)


CLAIMS_INDEX = """# Index

## Packs

| Part | Here |
|---|---|
| Installer | takes only modloader |
| Proper Fixes | **crashes at boot** |

## Duplicates
"""
CLAIMS_README = """| Platform | Device | Notes |
| --- | --- | --- |
| macOS | MacBook | daily |

"""
CLAIMS_COMPAT = """| Mod | Category | Result | Why | Fix |
|---|---|---|---|---|
| Car A | car | WORKS | seen | - |
| Car B | car | PARTIAL | hmm | - |

"""


class ClaimsTest(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="guardclaims_")
        self.addCleanup(shutil.rmtree, self.root, True)
        put(self.root, "VERSION", "0.2.0\n")
        put(self.root, "docs/MOD_INDEX.md", CLAIMS_INDEX)
        put(self.root, "README.md", CLAIMS_README)
        put(self.root, "docs/MODS_COMPAT.md", CLAIMS_COMPAT)
        self.claims = []
        for src in cc.ENFORCED:
            for cid, first, cs in cc.table_rows(self.root, src):
                self.claims.append({"id": cid, "text_sha": cc.row_hash(cs), "status": "in part", "proof": "seen in game",
                                    "evidence": "hidden run", "version": "0.2.0", "commit": "abc", "place": first})
        self.save()

    def save(self):
        put(self.root, "docs/compat_claims.json", json.dumps({"claims": self.claims}))

    def result(self):
        return cc.check(self.root)

    def test_a_complete_file_passes_and_lists_unproven_compat_rows_as_warnings(self):
        problems, warnings, rows = self.result()
        self.assertEqual(problems, [])
        self.assertTrue(any("no proof recorded for 2 row(s)" in w for w in warnings), warnings)
        self.assertEqual(len(rows), 3 + 2)

    def test_a_row_without_a_proof_entry_fails(self):
        self.claims.pop(0)
        self.save()
        problems, _w, _r = self.result()
        self.assertTrue(any("no proof entry" in p and "Installer" in p for p in problems), problems)

    def test_works_needs_to_have_been_seen_or_reported(self):
        self.claims[0].update(status="works", proof="checked by tool")
        self.save()
        self.assertTrue(any("works" in p for p in self.result()[0]))
        self.claims[0].update(proof="reported by a player")
        self.save()
        self.assertEqual(self.result()[0], [])
        self.claims[0].update(proof="seen in game")
        self.save()
        self.assertEqual(self.result()[0], [])

    def test_a_changed_sentence_lapses_the_proof(self):
        put(self.root, "docs/MOD_INDEX.md", CLAIMS_INDEX.replace("**crashes at boot**", "**works**"))
        problems, _w, _r = self.result()
        self.assertTrue(any("changed since it was proven" in p and "Proper Fixes" in p for p in problems), problems)

    def test_bad_kinds_missing_evidence_and_orphans_fail(self):
        self.claims[0].update(proof="a hunch")
        self.claims[1].update(evidence="")
        self.claims.append({"id": "mod_index.packs:Gone", "text_sha": "x", "status": "works", "proof": "seen in game", "evidence": "x",
                            "version": "0.2.0", "commit": "c"})
        self.save()
        text = "\n".join(self.result()[0])
        self.assertIn("a hunch", text)
        self.assertIn("no evidence", text)
        self.assertIn("no longer there", text)

    def test_old_proofs_are_listed_to_check_again_but_do_not_fail(self):
        self.claims[0]["version"] = "0.1.0"
        self.save()
        problems, warnings, _r = self.result()
        self.assertEqual(problems, [])
        self.assertTrue(any("to check again" in w for w in warnings))

    def test_a_missing_table_is_not_a_pass_on_nothing(self):
        put(self.root, "README.md", "no table here\n")
        self.assertTrue(any("no table found" in p for p in self.result()[0]))


if __name__ == "__main__":
    unittest.main()
