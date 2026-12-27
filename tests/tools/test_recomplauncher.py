#!/usr/bin/env python3
"""recomplauncher.json and tools/recomplauncher.py: the two ticks of the setup screen (Vulkan, NVIDIA DLSS), what they build and
what they write; a PC without Python and Git. Made-up files, no network, no build.   python3 tests/tools/test_recomplauncher.py"""
import contextlib
import io
import json
import os
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.error
import zipfile
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import deps  # noqa: E402
import fetch_url  # noqa: E402
import package_bundle as pb  # noqa: E402
import recomplauncher as rl  # noqa: E402


class Ticks(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = tmp.name
        self.ini = os.path.join(self.home, "sa.ini")

    def write(self, name, text):
        path = os.path.join(self.home, *name.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)

    def text(self):
        if not os.path.isfile(self.ini):
            return []
        with open(self.ini, encoding="utf-8") as f:
            return f.read().splitlines()

    def sdk(self):
        for name in deps.STREAMLINE_GAME_DLLS:
            self.write("deps-nvidia/streamline/bin/x64/" + name, "x")
        self.write("deps-nvidia/streamline/version.txt", deps.STREAMLINE["version"] + " file sha256 x\n")

    def env(self, **ticks):
        env = {}
        ok = rl.graphics_env(self.home, env, rl.Progress(), ticks.get("vulkan", False), ticks.get("dlss", False))
        return ok, env

    def test_manifest(self):
        with open(os.path.join(ROOT, "recomplauncher.json"), encoding="utf-8") as f:
            options = {o["id"]: o for o in json.load(f)["prepare"]["options"]}
        self.assertEqual({i: o["args"] for i, o in options.items()}, {"vulkan": ["--vulkan"], "dlss": ["--dlss"]})
        self.assertFalse(options["vulkan"]["default"])
        self.assertTrue(options["dlss"]["license"]["url"].startswith("https://"))
        self.assertEqual(options["dlss"]["gpu"], "nvidia")
        self.assertTrue(all(o["os"] == ["windows"] for o in options.values()))

    def test_no_tick(self):
        self.assertEqual(self.env(), (True, {}))
        self.assertEqual(self.text(), [])

    def test_vulkan_first_build(self):
        self.write("sa.ini", "iso=C:\\a.iso\n")
        self.assertEqual(self.env(vulkan=True), (True, {"SA_RHI_VULKAN": "1"}))
        text = self.text()
        self.assertIn("display.renderer=1", text)
        self.assertIn("iso=C:\\a.iso", text)
        self.assertTrue(any(line.startswith("defaults.version=") for line in text))

    def test_tick_taken_back_before_the_first_build(self):
        self.env(vulkan=True)
        self.assertEqual(self.env(), (True, {}))
        self.assertIn("display.renderer=0", self.text())

    def test_update_keeps_the_choice_made_in_the_game(self):
        self.write("build_info.json", '{"rhi_vulkan": true, "streamline": false}')
        self.write("sa.ini", "defaults.version=5\ndisplay.renderer=0\n")
        for ticked in (True, False):
            self.assertEqual(self.env(vulkan=ticked), (True, {"SA_RHI_VULKAN": "1"}))
            self.assertEqual(self.text(), ["defaults.version=5", "display.renderer=0"])

    def test_vulkan_added_later(self):
        self.write("build_info.json", '{"rhi_vulkan": false, "streamline": false}')
        self.write("sa.ini", "defaults.version=4\ndisplay.renderer=0\ndisplay.scale=4\n")
        self.env(vulkan=True)
        self.assertEqual(self.text(), ["defaults.version=4", "display.scale=4", "display.renderer=1"])

    def test_dlss(self):
        self.sdk()
        with mock.patch.object(rl, "run_build", side_effect=AssertionError("downloaded again")):
            ok, env = self.env(dlss=True)
        self.assertTrue(ok)
        self.assertEqual(env, {"SA_RHI_VULKAN": "1", "SA_STREAMLINE": "1",
                               "SA_STREAMLINE_DIR": os.path.join(self.home, "deps-nvidia", "streamline")})
        self.assertIn("display.renderer=1", self.text())
        self.assertIn("display.upscaler=10", self.text())

    def test_dlss_download_failed(self):
        with mock.patch.object(rl, "run_build", return_value=1):
            self.assertFalse(self.env(dlss=True)[0])
        self.assertEqual(self.text(), [])

    def test_dlss_files_gone_without_the_tick(self):
        self.write("build_info.json", '{"rhi_vulkan": true, "streamline": true}')
        with mock.patch.object(rl, "run_build", side_effect=AssertionError("downloaded without the tick")):
            self.assertEqual(self.env(), (True, {"SA_RHI_VULKAN": "1", "SA_STREAMLINE": "0"}))

    def test_command_line(self):
        seen = []
        with mock.patch.object(rl, "prepare", side_effect=lambda *a, **_: seen.append(a[3:]) or 0), mock.patch.object(rl, "note_data"):
            for ticks in ([], ["--vulkan"], ["--dlss", "--vulkan"]):
                rl.main(["prepare", "--data=" + self.home] + ticks)
        self.assertEqual(seen, [(False, False), (True, False), (True, True)])
        with self.assertRaises(SystemExit):
            rl.main(["play", "--data=" + self.home, "--vulkan"])


class GameWithoutDataHome(unittest.TestCase):
    """Bully's description: its data folder is RecompLauncher's, its build folder `b` in it; the done file and the game are there."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.data = tmp.name
        game = rl.games.load("bully")
        patch = mock.patch.object(rl, "GAME", game)
        patch.start()
        self.addCleanup(patch.stop)

    def test_places(self):
        home, build, names = rl.data_places(self.data)
        self.assertEqual((home, build), (self.data, os.path.join(self.data, "b")))
        self.assertEqual(names, {"BULLY_BUILD_DIR": build, "BULLY_DATA_DIR": self.data})

    def test_env_for_our_launcher(self):
        out = io.StringIO()
        with mock.patch("sys.stdout", out):
            self.assertEqual(rl.main(["env", "--batch", "--data=" + self.data]), 0)
        self.assertEqual(out.getvalue().splitlines(), ["BULLY_BUILD_DIR=" + os.path.join(self.data, "b"), "BULLY_DATA_DIR=" + self.data])

    def test_play_before_the_build(self):
        with mock.patch("builtins.print"), mock.patch.object(rl, "note_data") as noted:
            self.assertEqual(rl.main(["play", "--data=" + self.data]), rl.EXIT_NOT_BUILT)
        noted.assert_called_once_with(self.data)

    def test_manifest(self):
        with open(os.path.join(ROOT, "games", "bully", "recomplauncher.json"), encoding="utf-8") as f:
            m = json.load(f)
        self.assertEqual(m["repo"], rl.GAME["repository"])
        self.assertEqual(m["prepare"]["done"], ["{data}/" + rl.READY])
        self.assertNotIn("options", m["prepare"])  # no ticks: Bully has no renderer choice to build
        self.assertIn(".chd", m["inputs"][0]["label"])  # RecompLauncher offers to convert a .chd unless the label names it


CPP = r'''#include "model/recomp_link.h"
#include <cstdio>
int main(int, char **argv)
{
    const std::string kind = argv[2];
    for (const auto &[n, v] : recomp_link::linkedVars(argv[1], kind == "stories", kind == "bully" ? "BULLY_BUILD_DIR" : nullptr,
                                                  kind == "bully" ? "BULLY_DATA_DIR" : nullptr))
        std::printf("%s=%s\n", n.c_str(), v.c_str());
}
'''
CHOSEN = ("RECOMPLAUNCHER_DATA", "RECOMPLAUNCHER", "SA_HOME", "SA_DATA_DIR", "SA_BUILD_DIR", "BULLY_BUILD_DIR",
          "BULLY_DATA_DIR", "VCS_BUILD_DIR", "VCS_DATA_DIR")


class OurLauncherOpenedByHand(unittest.TestCase):
    """The note in the source folder and what our launcher takes from it, in Python (the start scripts) and in C++."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = os.path.join(os.path.realpath(tmp.name), "install \u00e9")
        self.data = os.path.join(self.root, "recompdata")
        os.makedirs(os.path.join(self.data, "h"))
        env = mock.patch.dict(os.environ)
        env.start()
        self.addCleanup(env.stop)
        for name in CHOSEN:
            os.environ.pop(name, None)

    def expected(self, game):
        h, b = os.path.join(self.data, "h"), os.path.join(self.data, "b")
        names = {"sa": {"SA_HOME": h}, "bully": {"BULLY_BUILD_DIR": b, "BULLY_DATA_DIR": self.data},
                 "stories": {"RECOMPLAUNCHER_DATA": self.data}}[game]
        return dict(names, RECOMPLAUNCHER="1")

    def test_note(self):
        self.assertIsNone(rl.noted_data(self.root))
        rl.note_data(self.data, self.root)
        with open(os.path.join(self.root, rl.LINK), encoding="utf-8") as f:
            self.assertEqual(f.read(), "recompdata\n")
        moved = self.root + " moved"
        os.rename(self.root, moved)
        self.assertEqual(rl.noted_data(moved), os.path.join(moved, "recompdata"))
        outside = os.path.dirname(moved)
        rl.note_data(outside, moved)
        self.assertEqual(rl.noted_data(moved), outside)

    def test_python(self):
        for game in ("sa", "bully", "stories"):
            with mock.patch.object(rl, "GAME", rl.games.load(game)):
                self.assertEqual(rl.linked_env(self.data), self.expected(game), game)
                with mock.patch.dict(os.environ, {"SA_HOME": "x"}):
                    self.assertEqual(rl.linked_env(self.data), {})

    def test_env_step(self):
        out = io.StringIO()
        with mock.patch.object(rl, "noted_data", return_value=self.data), mock.patch("sys.stdout", out), \
                mock.patch.object(rl, "GAME", rl.games.load("sa")):
            self.assertEqual(rl.main(["env", "--batch"]), 0)
        self.assertEqual(out.getvalue().splitlines(), ["RECOMPLAUNCHER=1", "SA_HOME=" + os.path.join(self.data, "h")])

    @unittest.skipUnless(shutil.which("c++") and os.name != "nt", "NOT RUN: no c++ here")
    def test_launcher(self):
        work = os.path.dirname(self.root)
        source, exe = os.path.join(work, "t.cpp"), os.path.join(work, "t")
        with open(source, "w") as f:
            f.write(CPP)
        subprocess.check_call(["c++", "-std=c++20", "-I", os.path.join(ROOT, "launcher"), "-I", os.path.join(ROOT, "src"),
                               source, "-o", exe])

        def run(game, **env):
            text = subprocess.check_output([exe, self.root, game], env=dict(os.environ, **env), text=True, encoding="utf-8")
            return dict(line.split("=", 1) for line in text.splitlines())
        self.assertEqual(run("sa"), {})  # no note: as always
        rl.note_data(self.data, self.root)
        for game in ("sa", "bully", "stories"):
            self.assertEqual(run(game), self.expected(game), game)
        self.assertEqual(run("sa", SA_HOME="x"), {})
        os.remove(os.path.join(self.root, rl.LINK))  # Stories' own launcher under RecompLauncher writes it
        self.assertEqual(run("stories", RECOMPLAUNCHER_DATA=self.data), {})
        self.assertEqual(rl.noted_data(self.root), self.data)


LEGACY_PLAY_FILE = "recomplauncher-play.ini"

PLAY_CPP = r'''#include "model/recomp_play.h"
#include <cstdio>
int main(int argc, char **argv)
{
    const recomp_play::fs::path file = recomp_play::choiceFile(launcher::pathFrom(argv[1]));
    std::printf("%s %d\n", file.filename().string().c_str(), recomp_play::gameAtOnce(file));
}
'''
MANIFESTS = {"sa": "recomplauncher.json", "bully": "games/bully/recomplauncher.json", "stories": "games/stories/recomplauncher.json"}
EXIT_CODES = {"sa": "src/disc/sa_disc_id.h", "bully": "src/core/boot/start.h", "stories": "games/stories/common/vcs_disc_id.h"}


@unittest.skipIf(os.name == "nt", "NOT RUN: the stand-ins are shell scripts")
class PlayOpensOurLauncher(unittest.TestCase):
    """`play`: our launcher first, the game without it when the player chose that or no window comes up. Shell scripts stand in for both;
    tools/launcher_recomplauncher_check.py runs the real launchers."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = os.path.realpath(tmp.name)
        self.data = os.path.join(self.root, "Recomp Library \u00fc\u0131\u015f")
        self.build = os.path.join(self.data, "h")
        os.makedirs(self.build)
        self.log = os.path.join(self.root, "log")
        self.script(os.path.join(self.build, "sa"), 'echo "game $#" >>"$RL_LOG"; exit 7')
        self.launcher = os.path.join(self.root, "launcher")
        self.iso = os.path.join(self.root, "a disc.iso")
        open(self.iso, "w").close()

    def script(self, path, text):
        with open(path, "w", encoding="utf-8") as f:
            f.write("#!/bin/sh\n" + text + "\n")
        os.chmod(path, 0o755)

    def start(self, launcher=None, window=20, **env):
        """The running `play`; a launcher gets `window` seconds to say that its window is open."""
        if launcher is not None:
            self.script(self.launcher, 'echo "launcher $*" >>"$RL_LOG"\n' + launcher)
        with contextlib.suppress(OSError):
            os.remove(self.log)
        run = "import sys, recomplauncher as r; r.WINDOW_SECONDS = %d; r.note_data = lambda *a: None; sys.exit(r.main(sys.argv[1:]))" % window
        self.proc = subprocess.Popen([sys.executable, "-c", run, "play", "--data=" + self.data, "--game=" + self.iso],
                                     env=dict(os.environ, PYTHONPATH=os.path.join(ROOT, "tools"), RECOMP_GAME="sa", RL_LOG=self.log,
                                              SA_OWN_LAUNCHER=self.launcher, **env), stdout=subprocess.DEVNULL)
        return self.proc

    def ran(self):
        with open(self.log, encoding="utf-8") as f:
            return f.read().splitlines()

    def test_launcher_first_and_its_code(self):
        for code in (0, 2, 3, 4, 5, 64, 139):
            self.assertEqual(self.start('echo open >"$SA_PLAY_NOTE"; exit %d' % code).wait(), code)
            self.assertEqual(self.ran(), ["launcher --play-window --iso=" + self.iso])

    def test_no_window_does_not_start_a_game(self):
        for how in ("exit 1", "kill -SEGV $$", "sleep 20", 'echo open >"$SA_PLAY_NOTE"; kill -SEGV $$'):
            self.assertEqual(self.start(how, window=1 if "sleep" in how else 20).wait(), 1, how)
            self.assertEqual([r.split()[0] for r in self.ran()], ["launcher"], how)

    def test_a_game_that_ran_is_not_started_again(self):
        self.assertEqual(self.start('echo open >"$SA_PLAY_NOTE"; echo played >>"$SA_PLAY_NOTE"; kill -SEGV $$').wait(), 139)
        self.assertEqual(len(self.ran()), 1)

    def test_an_install_without_a_launcher(self):
        self.assertEqual(self.start().wait(), rl.EXIT_NOT_BUILT)
        self.assertFalse(os.path.exists(self.log))

    def test_the_choice(self):
        path = os.path.join(self.data, LEGACY_PLAY_FILE)
        for text, first in ((" play_opens = game \r\n", "game"), ("play_opens=launcher\n", "launcher"), ("other=1\n", "launcher")):
            with open(path, "w", encoding="utf-8", newline="") as f:
                f.write(text)
            self.start('echo open >"$SA_PLAY_NOTE"').wait()
            self.assertEqual(self.ran()[0].split()[0], "launcher", text)

    def test_stop_reaches_the_launcher(self):
        proc = self.start('trap "exit 0" TERM; echo open >"$SA_PLAY_NOTE"; while :; do sleep 0.1; done')
        while not os.path.isfile(self.log):
            time.sleep(0.05)
        time.sleep(0.5)
        proc.terminate()
        self.assertEqual(proc.wait(30), 0)
        self.assertEqual(len(self.ran()), 1)

    def test_stop_while_the_launcher_hangs_starts_no_game(self):
        proc = self.start('trap "" TERM; sleep 20', window=5)
        while not os.path.isfile(self.log):
            time.sleep(0.05)
        proc.terminate()
        self.assertEqual(proc.wait(30), 0)
        self.assertEqual(len(self.ran()), 1)

    def test_not_built_opens_nothing(self):
        os.remove(os.path.join(self.build, "sa"))
        self.assertEqual(self.start('echo open >"$SA_PLAY_NOTE"').wait(), rl.EXIT_NOT_BUILT)
        self.assertFalse(os.path.exists(self.log))

    def test_manifests(self):
        for game, name in MANIFESTS.items():
            with open(os.path.join(ROOT, name), encoding="utf-8") as f:
                m = json.load(f)
            self.assertNotIn("play", {c["id"] for c in m.get("config", [])}, game)
            self.assertNotIn("play-opens", {s["id"] for s in m.get("settings", [])}, game)
            self.assertEqual(m["start"]["args"], ["--play-window"] if game == "stories" else ["play"], game)
            # a text for every code the game returns before it starts; 0 and 1 (anything else, a crash too) have none
            with open(os.path.join(ROOT, EXIT_CODES[game]), encoding="utf-8") as f:
                codes = {c for c in re.findall(r"^ +k\w+ = (\d+),", f.read(), re.M)}
            self.assertLessEqual({"0", "1", "2", "3", "4", "5"}, codes, game)
            self.assertEqual(codes - {"0", "1"} | {str(rl.EXIT_NOT_BUILT)}, set(m["exit_codes"]), game)

    def test_a_crash_does_not_blame_the_disc(self):
        with open(os.path.join(ROOT, "src/main.cpp"), encoding="utf-8") as f:
            self.assertEqual(re.findall(r"exitCode = ([^;]+);", f.read()), ["0", "gtasa::disc::kExitError"])

    @unittest.skipUnless(shutil.which("c++"), "NOT RUN: no c++ here")
    def test_the_choice_in_the_launcher(self):
        source, exe = os.path.join(self.root, "t.cpp"), os.path.join(self.root, "t")
        with open(source, "w") as f:
            f.write(PLAY_CPP)
        subprocess.check_call(["c++", "-std=c++20", "-I", os.path.join(ROOT, "launcher"), "-I", os.path.join(ROOT, "src"), source, "-o", exe])
        env = {k: v for k, v in os.environ.items() if k != "RECOMPLAUNCHER_DATA"}

        def run(*args, **more):
            return subprocess.check_output([exe, self.root, *args], env=dict(env, **more), text=True).split()
        self.assertEqual(run(), ["0"])  # RecompLauncher did not set this folder up: no choice
        rl.note_data(self.data, self.root)
        self.assertEqual(run(), [LEGACY_PLAY_FILE, "0"])
        with open(os.path.join(self.data, LEGACY_PLAY_FILE), "w") as f:
            f.write("other=1\n")
        self.assertEqual(run(), [LEGACY_PLAY_FILE, "0"])
        with open(os.path.join(self.data, LEGACY_PLAY_FILE), "w") as f:
            f.write("other=1\nplay_opens=game\n")
        self.assertEqual(run("g"), [LEGACY_PLAY_FILE, "1"])
        self.assertEqual(run(RECOMPLAUNCHER_DATA=self.data), [LEGACY_PLAY_FILE, "1"])
        with open(os.path.join(self.data, LEGACY_PLAY_FILE), "w") as f:
            f.write("play_opens=launcher\n")
        self.assertEqual(run(), [LEGACY_PLAY_FILE, "0"])


@unittest.skipIf(os.name == "nt", "NOT RUN: a shell script")
class AppRun(unittest.TestCase):
    """tools/appimage/AppRun as RecompLauncher unpacks it, with stand-ins for its Python and launcher (not a real image)."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = os.path.realpath(tmp.name)
        self.app, self.data, self.home = (os.path.join(self.work, n) for n in ("app", "data \u00fc", "usual"))
        os.makedirs(self.data)
        shutil.copy(os.path.join(ROOT, "tools", "appimage", "AppRun"), self.put("app/AppRun", ""))
        self.put("bin/getconf", "echo glibc 2.39")
        self.put("bin/mv", '[ "$1" = -T ] && shift; exec /bin/mv "$@"')
        self.put("app/usr/lib/gta-sa-recompiled/GTASALauncher", 'echo "launcher $SA_HOME $RECOMPLAUNCHER"')
        self.put("app/usr/lib/sa-tools/python/bin/python3", """
case "$*" in
    *build-home*) echo "${SA_HOME:-%s}" ;;
    *sync-source*) mkdir -p "${SA_HOME:-%s}/source" ;;
    *"env --shell"*) echo "export SA_HOME='$RECOMPLAUNCHER_DATA/h'" ;;
    *) echo "python $* own=$SA_OWN_LAUNCHER" ;;
esac""" % (self.home, self.home))

    def put(self, name, text):
        path = os.path.join(self.work, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write("#!/bin/sh\n" + text + "\n")
        os.chmod(path, 0o755)
        return path

    def run_app(self, *args, **env):
        clean = {k: v for k, v in os.environ.items() if not k.startswith(("SA_", "RECOMP", "APPDIR"))}
        clean.update(env, PATH=os.path.join(self.work, "bin") + os.pathsep + clean["PATH"], APPDIR=self.app)
        return subprocess.check_output(["sh", os.path.join(self.app, "AppRun"), *args], env=clean, text=True, encoding="utf-8").strip()

    def test_opened_by_hand(self):
        self.assertEqual(self.run_app(), "launcher")  # never set up by RecompLauncher: the usual home
        out = self.run_app("play", RECOMPLAUNCHER_DATA=self.data)
        self.assertTrue(out.endswith("recomplauncher.py play own=%s/usr/lib/gta-sa-recompiled/GTASALauncher" % self.app), out)
        self.assertEqual(self.run_app(), "launcher %s/h 1" % self.data)
        self.assertEqual(self.run_app(SA_HOME=self.home), "launcher " + self.home)
        shutil.rmtree(self.data)
        self.assertEqual(self.run_app(), "launcher")


class NothingInstalled(unittest.TestCase):
    """The Windows download on a PC with neither Python nor Git."""

    def script(self, name):
        with open(os.path.join(ROOT, name), "rb") as f:
            data = f.read()
        self.assertEqual(data.count(b"\n"), data.count(b"\r\n"), name + ": cmd needs CRLF")
        return data.decode("ascii")

    def test_the_carried_python_is_first(self):
        for name in ("recomplauncher.cmd", "start-windows.bat"):
            text = self.script(name)
            own = text.index(r"if exist python\python.exe python\python.exe -c")
            self.assertLess(own, text.index("\nif not defined PY python -c" if "recomp" in name else 'set "PY=python"\r'))
            for line in text.splitlines():
                if " tools\\" in line and ".py" in line and not line.startswith("rem"):
                    self.assertIn(r"%PY% -I -X utf8 tools", line)  # the embeddable Python reads no PYTHONUTF8
            self.assertNotIn("git-scm", text)

    @mock.patch.dict(os.environ, SA_OWN_LAUNCHER="")
    def test_launcher_required_before_ready(self):
        with tempfile.TemporaryDirectory() as home:
            iso = os.path.join(home, "a.iso")
            open(iso, "w").close()
            ready = os.path.join(home, rl.READY)
            for code, launcher in ((1, "stale"), (0, None)):
                open(ready, "w").close()
                output = io.StringIO()
                with contextlib.redirect_stdout(output), mock.patch.object(rl, "disc_module") as disc, \
                        mock.patch.object(rl, "own_launcher", return_value=launcher), \
                        mock.patch.object(rl, "run_build", side_effect=[0, code]):
                    disc.return_value.check.return_value = {"ok": True}
                    self.assertEqual(rl.prepare(iso, home, {}), 1)
                self.assertFalse(os.path.exists(ready))
                self.assertNotIn("progress 1.000", output.getvalue())
                self.assertIn("Set Up", output.getvalue())

    @mock.patch.dict(os.environ, SA_OWN_LAUNCHER="")
    @mock.patch.object(rl, "own_launcher", return_value="launcher")
    def test_no_git_is_fine(self, launcher):
        home = tempfile.TemporaryDirectory()
        self.addCleanup(home.cleanup)
        iso = os.path.join(home.name, "a.iso")
        open(iso, "w").close()
        with mock.patch.object(rl.shutil, "which", return_value=None), mock.patch("sa_disc.check", return_value={"ok": True}), \
                mock.patch.object(rl, "run_build", return_value=0) as build, mock.patch("bundled.present", return_value=False):
            self.assertEqual(rl.prepare(iso, home.name, {}), 0)
            self.assertTrue(os.path.isfile(os.path.join(home.name, rl.READY)))
        self.assertEqual([c.args[0][4].split(os.sep)[-1] for c in build.call_args_list], ["prepare.py", "build.py"])  # the game, our launcher

    def test_launcher_stamp_without_git(self):
        import freshness
        with mock.patch.object(freshness.subprocess, "run", side_effect=FileNotFoundError(2, "git")):
            self.assertEqual(freshness.head_commit(), "")

    def test_package(self):
        self.assertEqual(pb.lock_problems(), [])
        self.assertIn("lib-volk", pb.system_ids("windows"))  # the Vulkan tick needs no Git either
        raw = io.BytesIO()
        with zipfile.ZipFile(raw, "w") as z:
            for name in ("python.exe", "python314._pth", "LICENSE.txt"):
                z.writestr(name, name)
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "python.zip")
            with open(path, "wb") as f:
                f.write(raw.getvalue())
            with mock.patch.object(pb, "cached", return_value=path):
                names = [n for n, _, _ in pb.python_files(d)]
        self.assertEqual(sorted(names), ["python/LICENSE.txt", "python/python.exe", "python/python314._pth"])

    def test_certificate_windows_has_not_fetched_yet(self):
        with tempfile.TemporaryDirectory() as d:
            curl = os.path.join(d, "curl")
            with open(curl, "w") as f:
                f.write("#!/bin/sh\nfor url; do :; done\necho \"$url\"\n")
            os.chmod(curl, 0o755)
            refused = urllib.error.URLError(ssl.SSLCertVerificationError(1, "unable to get local issuer certificate"))
            with mock.patch("urllib.request.urlopen", side_effect=refused), mock.patch("builtins.print"):
                if os.name != "nt":
                    with mock.patch.object(fetch_url, "system_curl", return_value=curl), fetch_url.open_url("https://a.example/x") as r:
                        self.assertEqual((r.read(), r.headers["Content-Length"]), (b"https://a.example/x\n", "20"))
                with mock.patch.object(fetch_url, "system_curl", return_value=None), self.assertRaises(urllib.error.URLError):
                    fetch_url.open_url("https://a.example/x")
            with mock.patch("urllib.request.urlopen", side_effect=urllib.error.URLError("no network")), \
                    mock.patch.object(fetch_url, "system_curl", return_value=curl), self.assertRaises(urllib.error.URLError):
                fetch_url.open_url("https://a.example/x")


if __name__ == "__main__":
    unittest.main()
