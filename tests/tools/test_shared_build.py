"""tools/build.py and tools/prepare.py in a source that is for another game: that game's own script does the work, called as the shared one was (an old launcher
still names it). No disc, no compiler: a small source with a stand-in script (tools/games.py hand_to_own_script)."""
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
STAND_IN = """import json, os, sys, time
print("@sa " + json.dumps({"stage": "x"}), flush=True)
print(json.dumps([os.path.basename(__file__), sys.argv[1:], os.getcwd(), os.environ.get("RECOMP_SHARED_CALL")]), flush=True)
if "--again" in sys.argv:
    import subprocess
    inner = {"same": sys.argv[1:], "deeper": sys.argv[1:] + ["more"], "launcher": ["--launcher"]}[sys.argv[2]]
    sys.exit(subprocess.call([sys.executable, "-I", os.path.join(%r, "tools", "build.py")] + inner))
if "--wait" in sys.argv:
    try:
        print("waiting", flush=True)
        time.sleep(60)
    except KeyboardInterrupt:
        sys.exit(9)
sys.exit(7)
"""


class SharedBuild(unittest.TestCase):
    def setUp(self):
        self.root = os.path.realpath(tempfile.mkdtemp(prefix="shared build "))
        self.addCleanup(shutil.rmtree, self.root, True)
        shutil.copytree(os.path.join(ROOT, "tools"), os.path.join(self.root, "tools"), ignore=shutil.ignore_patterns("__pycache__", "games", "node_modules"))
        os.makedirs(os.path.join(self.root, "tools", "games"))
        os.makedirs(os.path.join(self.root, "own", "tools"))
        for name in ("tools/build.py", "face.py"):
            with open(os.path.join(self.root, "own", *name.split("/")), "w") as f:
                f.write(STAND_IN % self.root)
        self.describe("other", "own/tools")

    def describe(self, game, tools):
        with open(os.path.join(self.root, "tools", "games", game + ".json"), "w") as f:
            json.dump({"id": game, "tools": tools, "launcher_command": ["own/face.py", "launcher"]}, f)

    def start(self, *args, script="build.py", **more):
        env = {k: v for k, v in os.environ.items() if not k.startswith(("SA_", "RECOMP"))}
        return subprocess.Popen([sys.executable, "-I", os.path.join(self.root, "tools", script)] + list(args), env=dict(env, SA_NO_SLOT="1"),
                                cwd=os.path.dirname(self.root), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, **more)

    def call(self, *args, script="build.py"):
        p = self.start(*args, script=script)
        out, err = p.communicate(timeout=60)
        return p.returncode, out, err

    def test_arguments_output_and_exit_code(self):
        asked = ["--game", "city", "--recompile-if-needed", "a disc \u00e9.iso", "--progress", "json"]
        code, out, _ = self.call(*asked)
        event, seen = out.splitlines()
        self.assertEqual((code, event), (7, '@sa {"stage": "x"}'))
        self.assertEqual(json.loads(seen), ["build.py", asked, os.path.dirname(self.root), "1"])

    def test_its_own_name_is_left_out(self):
        self.assertEqual(json.loads(self.call("--quick", "--game", "other", "-v")[1].splitlines()[1])[1], ["--quick", "-v"])

    def test_launcher(self):
        self.assertEqual(json.loads(self.call("--launcher")[1].splitlines()[1]), ["face.py", ["launcher"], self.root, "1"])

    def test_loops_are_stopped(self):
        """The same call inside itself at once, ever new ones when they are a fourth deep: two lines of output for each call that ran."""
        for kind, lines in (("same", 2), ("deeper", 6)):
            with self.subTest(kind):
                code, out, err = self.call("--again", kind)
                self.assertEqual((code, len(out.splitlines())), (1, lines))
                self.assertIn("without end", err)

    def test_a_build_may_ask_for_the_launcher(self):
        code, out, err = self.call("--again", "launcher")
        self.assertEqual((code, err), (7, ""))
        self.assertEqual(json.loads(out.splitlines()[3]), ["face.py", ["launcher"], self.root, "1"])

    def test_prepare(self):
        """An older RecompLauncher setting names tools/prepare.py; a game without one of its own (Bully) goes on in the shared script."""
        asked, own = ["--lcs-iso=", "--vcs-iso=a disc.iso"], os.path.join(self.root, "own", "tools", "prepare.py")
        shutil.copy(os.path.join(self.root, "own", "tools", "build.py"), own)
        code, out, _ = self.call(*asked, script="prepare.py")
        self.assertEqual((code, json.loads(out.splitlines()[1])[:2]), (7, ["prepare.py", asked]))
        os.remove(own)
        code, out, err = self.call(*asked, script="prepare.py")
        self.assertEqual((code, out), (2, ""))
        self.assertIn("--install-deps", err)  # the shared one's own usage

    @unittest.skipIf(os.name == "nt", "a console's Ctrl-C cannot be sent to one program there")
    def test_interrupt(self):
        # a shell's background job (sh -c "gates &") starts with SIGINT ignored, and every program below it too: the build would not hear it
        self.addCleanup(signal.signal, signal.SIGINT, signal.signal(signal.SIGINT, signal.default_int_handler))
        p = self.start("--wait")
        self.assertEqual([p.stdout.readline() for _ in range(3)][2], "waiting\n")
        p.send_signal(signal.SIGINT)
        out, err = p.communicate(timeout=20)
        self.assertEqual((p.returncode, err), (9, ""))

    def test_san_andreas_stays(self):
        """With San Andreas' description there too (this repository), and alone (its public source), the shared script answers itself."""
        for others in (True, False):
            self.describe("sa", "tools")
            if not others:
                os.remove(os.path.join(self.root, "tools", "games", "other.json"))
            code, out, err = self.call("--opt", "nonsense")
            self.assertEqual(code, 2, err)
            self.assertIn("--no-profile", err)  # its own usage


if __name__ == "__main__":
    unittest.main()
