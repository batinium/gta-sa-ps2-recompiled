"""src/platform/exit_game.cpp: a game that ends normally hands over to what the player asked for (Restart now, Exit to launcher) without
a call of its own. The real file with a stand-in for SDL; and each game's main() ends through it."""
import re
import subprocess
import tempfile
import unittest

import os
import sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
from headless import ROOT, compiler  # noqa: E402

SDL = r"""#pragma once
#include <cstdio>
#include <cstdint>
typedef unsigned SDL_PropertiesID;
struct SDL_Process;
#define SDL_PROP_PROCESS_CREATE_ARGS_POINTER "args"
#define SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN "background"
inline SDL_PropertiesID SDL_CreateProperties() { return 1; }
inline void SDL_SetPointerProperty(SDL_PropertiesID, const char *, void *v) { std::printf("launcher %s\n", static_cast<char **>(v)[0]); }
inline void SDL_SetBooleanProperty(SDL_PropertiesID, const char *, bool) {}
inline SDL_Process *SDL_CreateProcessWithProperties(SDL_PropertiesID) { return nullptr; }
inline void SDL_DestroyProperties(SDL_PropertiesID) {}
inline void SDL_DestroyProcess(SDL_Process *) {}
"""
GAME = r"""#include "platform/platform.h"
#include <cstdlib>
#include <cstring>
#include <unistd.h>
namespace platform { void requestQuit(const char *) {} }
int main(int argc, char **argv)
{
    std::printf("run %ld %s\n", long(getpid()), argv[1]);
    const char *how = argv[1];
    if (!strcmp(how, "again"))
        platform::endWithoutHandover(0);
    if (!strncmp(how, "restart", 7))
        std::printf("in place %d\n", platform::restartInPlace({argv[0], "again"}));
    if (!strncmp(how, "leave", 5))
        platform::exitGame("test");
    if (strstr(how, "-guard"))
        platform::endWithoutHandover(0);
    if (strstr(how, "-twice"))
        platform::afterShutdown();
    platform::exitNow(argc > 2 ? std::atoi(argv[2]) : 0);
}
"""


@unittest.skipIf(os.name == "nt", "a restart in place is macOS and Linux only")
class HandOver(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        work = cls.tmp.name
        os.makedirs(os.path.join(work, "SDL3"))
        for name, text in (("SDL3/SDL.h", SDL), ("game.cpp", GAME)):
            with open(os.path.join(work, name), "w", encoding="utf-8") as f:
                f.write(text)
        cls.game = os.path.join(work, "game")
        subprocess.check_call([compiler(), "-std=c++20", "-I", work, "-I", os.path.join(ROOT, "src"), os.path.join(work, "game.cpp"),
                               os.path.join(ROOT, "src", "platform", "exit_game.cpp"), "-o", cls.game])

    def run_game(self, *args, **env):
        clean = {k: v for k, v in os.environ.items() if not k.startswith("SA_")}
        done = subprocess.run([self.game, *args], env=dict(clean, **env), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        return done.returncode, [line.split() for line in done.stdout.splitlines()]

    def waiting(self):  # a launcher that waits: this process
        return {"SA_LAUNCHER_EXE": "/our/launcher", "SA_LAUNCHER_PID": str(os.getpid())}

    def test_restart_keeps_the_process(self):
        for how in ("restart", "restart-twice"):
            code, said = self.run_game(how, **self.waiting())
            self.assertEqual((code, [line[0] for line in said], said[-1][2:]), (0, ["run", "in", "run"], ["again"]), how)
            self.assertEqual(said[0][1], said[-1][1])

    def test_switched_off_or_no_launcher(self):
        for env in (dict(self.waiting(), SA_RESTART_IN_PLACE="0"), {}):
            code, said = self.run_game("restart", **env)
            self.assertEqual((code, said[1:]), (0, [["in", "place", "0"]]))

    def test_exit_to_a_launcher_that_has_quit(self):
        gone = subprocess.Popen(["true"])
        gone.wait()
        env = {"SA_LAUNCHER_EXE": "/our/launcher", "SA_LAUNCHER_PID": str(gone.pid)}
        for how in ("leave", "leave-twice"):
            self.assertEqual(self.run_game(how, **env)[1][1:], [["launcher", "/our/launcher"]], how)
        self.assertEqual(self.run_game("leave", **self.waiting())[1][1:], [])  # it is there and brings its window back

    def test_errors_and_the_guard_hand_nothing_over(self):
        self.assertEqual(self.run_game("restart", "3", **self.waiting())[0], 3)
        self.assertEqual(len(self.run_game("restart", "3", **self.waiting())[1]), 2)
        self.assertEqual(len(self.run_game("restart-guard", **self.waiting())[1]), 2)


class EveryGame(unittest.TestCase):
    def test_phones_too(self):  # Android: the message that brings the launcher back is sent in afterShutdown()
        with open(os.path.join(ROOT, "src", "platform", "exit_game.cpp"), encoding="utf-8") as f:
            body = re.search(r"void exitNow\(int code\)\n    \{\n(.*?)\n    \}\n", f.read(), re.S).group(1)
        self.assertIn("afterShutdown();", body)
        self.assertNotIn("#", body)

    def test_the_normal_end(self):
        for name in ("src/main.cpp", "games/bully/main.cpp", "games/stories/main.cpp"):
            with open(os.path.join(ROOT, *name.split("/")), encoding="utf-8") as f:
                text = f.read()
            self.assertIn("platform::rememberArgs(argc, argv);", text, name)  # else "Restart now" only says: close the game
            after = text.split("runtime.run();")
            self.assertEqual(len(after), 2, name)
            first = re.search(r"platform::exitNow\((\w+)\)|\b(?:_Exit|_exit|exit|quick_exit|endWithoutHandover)\(|\breturn\b", after[1])
            code = first and first.group(1)
            if code and code not in ("0", "kOk"):  # a variable: 0 unless something between the two lines says otherwise
                start = re.search(r"\bint %s = (\w+);" % code, after[1][:first.start()])
                code = start and start.group(1)
            self.assertIn(code, ("0", "kOk"), name)


if __name__ == "__main__":
    unittest.main()
