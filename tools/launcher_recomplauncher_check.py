#!/usr/bin/env python3
"""RecompLauncher's Play, our launcher and the game, from start to end, for every launcher built here (docs/LAUNCHER.md "Started
by RecompLauncher"). Hidden windows, a small program instead of the game, made-up data folders. On Windows without the two checks that end programs.

    python3 tools/launcher_recomplauncher_check.py [sa] [bully] [lcs] [vcs]

A launcher only starts a game with its real disc: SA_ISO, BULLY_ISO, LCS_ISO, VCS_ISO name them (only read). A game without its disc or
its launcher is said to be NOT RUN. Exits non-zero when something does not hold.
"""
import os
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import launcher_hits as lh  # noqa: E402
import recomplauncher as rl  # noqa: E402
import saves_native_check as cards  # noqa: E402

ROOT, games = rl.ROOT, rl.games
WINDOWS = os.name == "nt"
# The game: what it does next is the first line of the file FAKE_PLAN; every start is noted in FAKE_LOG
GAME = r"""
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define getpid GetCurrentProcessId
#define nap(ms) Sleep(ms)
#else
#include <unistd.h>
#define nap(ms) usleep((ms) * 1000)
#endif
static void quit(int n) { (void)n; _Exit(0); }
int main(void)
{
    char step[64] = "", rest[4096] = "";
    signal(SIGTERM, quit);
    FILE *f = fopen(getenv("FAKE_PLAN"), "rb");
    if (f) { if (fgets(step, sizeof step, f)) step[strcspn(step, "\r\n")] = 0; rest[fread(rest, 1, sizeof rest - 1, f)] = 0; fclose(f); }
    f = fopen(getenv("FAKE_PLAN"), "wb"); fputs(rest, f); fclose(f);
    f = fopen(getenv("FAKE_LOG"), "ab"); fprintf(f, "%d %s %s\n", (int)getpid(), getenv("SA_LAUNCHER_EXE") ? "back" : "alone", step); fclose(f);
    f = fopen(getenv("FAKE_DATA"), "wb");
#ifdef _WIN32
    { WCHAR w[2048] = L""; char u[8192] = ""; GetEnvironmentVariableA("FAKE_VAR", u, sizeof u); WCHAR n[64]; int i = 0; do n[i] = (WCHAR)u[i]; while (u[i++]);
      GetEnvironmentVariableW(n, w, 2048); WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, 0, 0); fputs(u, f); }
#else
    fputs(getenv(getenv("FAKE_VAR")), f);
#endif
    fclose(f);
    if (!strcmp(step, "wait")) for (;;) nap(100);
    nap(1000);
    if (!strcmp(step, "crash")) { signal(SIGSEGV, SIG_DFL); *(volatile int *)0 = 1; }
    return atoi(step + (strncmp(step, "short", 5) ? 0 : 5));
}
"""


failures = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what, flush=True)
    if not ok:
        failures.append(what)


def alive(pid):
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


class Install:
    def __init__(self, name, work):
        self.name = name
        self.stories = name in ("lcs", "vcs")
        self.game = games.load("stories" if self.stories else name)
        self.iso = os.environ.get({"sa": "SA_ISO", "bully": "BULLY_ISO", "lcs": "LCS_ISO", "vcs": "VCS_ISO"}[name], "")
        self.data = os.path.join(work, "Recomp Library \u00fc\u0131\u015f", "data")
        app = os.path.join(ROOT, self.game["launcher"])
        inside = os.path.join(app + ".app", "Contents", "MacOS", self.game["launcher"])
        self.launcher = app + ".exe" if WINDOWS else inside if os.path.isfile(inside) else app
        self.env = {k: v for k, v in os.environ.items() if k not in ("SA_HOME", "SA_DATA_DIR", "SA_LAUNCHER_PID", "SA_LAUNCHER_EXE")}
        self.env.update(RECOMPLAUNCHER="1", RECOMPLAUNCHER_DATA=self.data, RECOMPLAUNCHER_MODE="desktop", PS2X_HIDDEN="1",
                        FAKE_PLAN=os.path.join(work, "plan"), FAKE_LOG=os.path.join(work, "log"),
                        FAKE_DATA=os.path.join(work, "seen"), FAKE_VAR={"sa": "SA_HOME", "bully": "BULLY_DATA_DIR"}.get(name, "RECOMPLAUNCHER_DATA"))
        if self.stories:
            self.build = os.path.join(work, "build")
            self.env["VCS_BUILD_DIR"] = self.build
            self.command = [self.launcher, "--play-window", "--game", name, "--iso=" + self.iso]
        else:
            self.build = os.path.join(self.data, "h" if name == "sa" else "b")
            self.env.update(RECOMP_GAME=name, RECOMP_ISO=self.iso)
            self.command = [os.path.join(ROOT, "recomplauncher" + (".cmd" if WINDOWS else ".sh")), "play"]
        os.makedirs(self.build)
        self.program = os.path.join(self.build, (name if self.stories else self.game["build_folder"]["program"]) + (".exe" if WINDOWS else ""))
        self.proc = None

    def make(self):
        source = self.env["FAKE_PLAN"] + ".c"
        with open(source, "w") as f:
            f.write(GAME)
        subprocess.check_call([headless.compiler(), "-x", "c", source, "-o", self.program])
        with open(os.path.join(self.build, "build_info.json"), "w") as f:
            f.write('{"generated_revision": 99999}')

    def choose(self, value):
        with open(os.path.join(self.data, "recomplauncher-play.ini"), "w") as f:
            f.write("play_opens=%s\n" % value)

    def start(self, plan, script="", command=None, **env):
        with open(self.env["FAKE_PLAN"], "w") as f:
            f.write("\n".join(plan) + "\n")
        open(self.env["FAKE_LOG"], "w").close()
        self.out = open(self.env["FAKE_PLAN"] + ".out", "w+", encoding="utf-8", errors="replace")
        # as RecompLauncher does: the program leads a process group, and Close Game ends that group
        self.proc = subprocess.Popen(command or self.command, cwd=ROOT, env=dict(self.env, SA_PLAY_SCRIPT=script, **env),
                                     start_new_session=True, stdout=self.out, stderr=subprocess.STDOUT)
        self.began = time.time()

    def games(self):
        with open(self.env["FAKE_LOG"]) as f:
            return [line.split() for line in f]

    def wait_game(self, count=1, seconds=90):
        until = time.time() + seconds
        while time.time() < until and len(self.games()) < count and self.proc.poll() is None:
            time.sleep(0.05)
        time.sleep(0.3)
        return len(self.games()) >= count

    def end(self, seconds=90):
        """(exit code, None when it did not end; is anything of the group left)"""
        try:
            code = self.proc.wait(seconds)
        except subprocess.TimeoutExpired:
            code = None
        time.sleep(0.3)
        left = code is None
        try:
            if WINDOWS:
                raise OSError
            os.killpg(self.proc.pid, 0)
            left = True
            os.killpg(self.proc.pid, signal.SIGKILL)
        except OSError:
            if left:
                self.proc.kill()
        self.proc.wait()
        self.out.seek(0)
        self.text = self.out.read()
        self.out.close()
        return code, left


def card_import(i, work, say):
    """The launcher opened by hand in the install folder (the note tells it the data folder): Saves > Import with a memory card image made
    here. The save is on the card in RecompLauncher's data folder, the one the game was told."""
    folder, name, data = {"sa": (cards.FOLDER, "1  Into the Country.b", cards.make_save("Into the Country")),
                          "bully": ("BASLUS-21269BULLY000", "BullyFile1", b"made up" * 900)}.get(i.name) or \
        (cards.CITIES[i.name][0], cards.CITIES[i.name][4], cards.stories_save(i.name))
    support = [] if i.name == "sa" else [("icon.sys", b"PS2D" + b"i" * 960), ("icon", b"icon" * 500)] + ([(folder, b"data" * 20)] if i.stories else [])
    card = os.path.join(work, "my card.ps2")
    with open(card, "wb") as f:
        f.write(cards.make_card(support + [(name, data)], folder=folder))
    env = lh.scratch_env(os.path.join(work, "hand"), SA_LAUNCHER_PICK_FILE=card)
    for key in list(env):
        if key.startswith(("RECOMP", "SA_HOME", "BULLY_", "VCS_")):
            del env[key]

    def saves(script=""):
        hits = os.path.join(work, "hits")
        subprocess.run([i.launcher] + (["--game", i.name] if i.stories else []) + ["--screenshot", os.path.join(work, "saves.png"), "--screen", "sheet:saves",
                       "--size", "900x1900", "--wait", "5" if script else "1.5", "--hits", hits] + (["--touch-script", script] if script else []),
                       env=env, cwd=work, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=300, check=True)
        return lh.read_hits(hits)
    hits = saves()
    button = lh.find_hit(hits, "Import a PS2 or PC save") or lh.find_hit(hits, "Import a PS2 save")
    if button:
        saves(lh.tap(*lh.center(button), 1.5, hover=True))
    home = os.path.join(i.data, *{"sa": ["h", "data"], "bully": []}.get(i.name, [i.name.upper()]), "mc0", folder)
    found = [n for n in os.listdir(home)] if os.path.isdir(home) else []
    kept = [n for n in found if open(os.path.join(home, n), "rb").read() == data]
    with open(i.env["FAKE_DATA"], encoding="utf-8") as f:
        told = f.read()
    say(len(kept) == 1 and home.startswith(told), "a memory card imported by the launcher opened by hand is on the card the game reads (%s)" % (kept or found))


def ended_from_outside(i, say):
    i.start(["wait"], "play@1")
    ran = i.wait_game()
    pid = int(i.games()[0][0]) if ran else 0
    os.kill(i.proc.pid, signal.SIGTERM)
    say(i.end(20) == (0, False) and ran and not alive(pid), "asked to end: the game and the launcher end")
    i.start(["wait"], "play@1")
    ran = i.wait_game()
    pid = int(i.games()[0][0]) if ran else 0
    same = ran and os.getpgid(pid) == i.proc.pid
    os.killpg(i.proc.pid, signal.SIGKILL)
    time.sleep(1)
    say(ran and same and not alive(pid), "Close Game (the group is killed) leaves no game behind")
    i.end()


def one(name, work):
    i = Install(name, work)
    if not os.path.isfile(i.launcher) or not os.path.isfile(i.iso):
        print("NOT RUN  %s: no %s" % (name, "launcher built here" if not os.path.isfile(i.launcher) else "disc named"))
        return

    def say(ok, what):
        check(ok, "%s: %s" % (name, what))
        if not ok:
            print("      " + i.text[-1500:].replace("\n", "\n      "))
    i.start([], "quit@1")
    say(i.end() == (64, False) and not i.games(), "a game that is not built: 64, no window")
    i.make()

    i.start([], "quit@1")
    say(i.end() == (0, False) and not i.games(), "the launcher closed without playing: 0")
    i.start(["short0", "short0"], "a@1,play@3,b@5")
    code = i.end()
    say(code == (0, False) and [g[1] for g in i.games()] == ["back", "back"], "a gamepad presses Play; a normal end brings the launcher back; played again; B closes it, ends all with 0")
    card_import(i, work, say)
    for number in (2, 3, 4, 5):
        i.start(["short%d" % number], "play@1,quit@200")
        say(i.end(120) == (number, False), "the game's code %d ends the launcher at once and is passed on" % number)
    i.start(["crash"], "play@1,quit@200")
    say(i.end(120) == (0xC0000005 if WINDOWS else 128 + signal.SIGSEGV, False), "a crash ends the launcher at once and is passed on")
    note = os.path.join(i.build, "run", "launcher_last_end.txt")
    kept = os.path.isfile(note)
    i.start([], "quit@1")
    code = i.end()
    say(kept and code == (0, False) and not os.path.exists(note), "the launcher's next start takes the note of the crash")

    if WINDOWS:
        print("NOT RUN  %s: asked to end, Close Game (macOS and Linux only here)" % name)
    else:
        ended_from_outside(i, say)
    i.start(["short4"], "play@1", SA_LAUNCHER_TEST_CLOSE="1")
    say(i.end(120) == (4, False), "the launcher's window closed during the game: this process ends with the game")

    i.choose("game")
    i.start(["short3"], "quit@1")
    say(i.end(120) == (0, False) and not i.games(), "a scripted launcher never auto-starts even with the old preference")
    i.choose("launcher")
    i.start(["short0"], "quit@1", SA_LAUNCHER_TEST_NO_WINDOW="1")
    say(i.end(120) == (1, False) and not i.games(), "no window can open: no game is started behind the player's back")

    plain = {"SA_HOME": i.build} if name == "sa" else {"BULLY_BUILD_DIR": i.build, "BULLY_DATA_DIR": i.data} if name == "bully" else {}
    i.start(["short4"], "play@1", command=[i.launcher, "--hidden", "--quit-after", "20"] + (["--game", name] if i.stories else []), **plain)
    began = time.time()
    code = i.end(60)
    say(code == (0, False) and len(i.games()) == 1 and time.time() - began > 12, "opened by hand: the launcher stays after the game's error")


def main():
    names = sys.argv[1:] or ["sa", "bully", "lcs", "vcs"]
    note = os.path.join(ROOT, rl.LINK)
    before = open(note, encoding="utf-8").read() if os.path.isfile(note) else None
    try:
        for name in names:
            with tempfile.TemporaryDirectory(prefix="rl_") as work:
                one(name, os.path.realpath(work))
    finally:
        if before is not None:
            with open(note, "w", encoding="utf-8") as f:
                f.write(before)
        elif os.path.isfile(note):
            os.remove(note)
    print("launcher_recomplauncher_check: " + ("FAIL (%d)" % len(failures) if failures else "ok"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
