#!/usr/bin/env python3
"""One window: our launchers and a stand-in game change places as docs/LAUNCHER.md "The game's way back" says. Hidden: no window is opened,
shown or raised, both sides note each step with the system's clock ("[onewindow]" lines), and the notes are what is checked.

    python3 tools/one_window_check.py [sa] [bully] [lcs] [vcs]

Like tools/launcher_recomplauncher_check.py, whose made-up installs it uses: a launcher only starts a game with its real disc (SA_ISO,
BULLY_ISO, LCS_ISO, VCS_ISO, only read); without the disc or a built launcher a game is said to be NOT RUN. Non-zero when something fails.
"""
import os
import re
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import launcher_recomplauncher_check as rlc  # noqa: E402

WINDOWS = os.name == "nt"
# The first line of FAKE_PLAN is what this start does; words: old (says nothing), slow (4 s to its picture), early (ends before one), mute (never says it has one), crash,
# killed (code 9), late (an error code after its goodbye), again (Restart now), wait (plays until asked to close), good
GAME = r"""
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <process.h>
#define getpid _getpid
static FILE *open8(const char *path, const char *mode)
{
    wchar_t p[4096], m[8];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, p, 4096);
    MultiByteToWideChar(CP_UTF8, 0, mode, -1, m, 8);
    return _wfopen(p, m);
}
static const char *env8(const char *name)
{
    wchar_t n[64], v[4096];
    char *out = (char *)calloc(1, 8192);
    MultiByteToWideChar(CP_UTF8, 0, name, -1, n, 64);
    if (!GetEnvironmentVariableW(n, v, 4096)) return 0;
    WideCharToMultiByte(CP_UTF8, 0, v, -1, out, 8192, 0, 0);
    return out;
}
#define nap(ms) Sleep(ms)
static long long now(void) { FILETIME f; GetSystemTimeAsFileTime(&f); return (((long long)f.dwHighDateTime << 32 | f.dwLowDateTime) / 10000) - 11644473600000LL; }
#else
#include <sys/time.h>
#include <unistd.h>
#define nap(ms) usleep((ms) * 1000)
#define open8 fopen
#define env8 getenv
static long long now(void) { struct timeval t; gettimeofday(&t, 0); return t.tv_sec * 1000LL + t.tv_usec / 1000; }
#endif
static volatile sig_atomic_t asked;
static void ask(int n) { (void)n; asked = 1; }
static const char *link_name;
static void tell(const char *line)
{
    char path[4096];
    FILE *f;
    if (link_name && *link_name) { snprintf(path, sizeof path, "%s.g", link_name); f = open8(path, "ab"); fprintf(f, "%s\n", line); fclose(f); }
    f = open8(env8("FAKE_LOG"), "ab"); fprintf(f, "%lld %s\n", now(), line); fclose(f);
}
static int heard(const char *word)
{
    char path[4096], line[256];
    int n = 0;
    FILE *f;
    snprintf(path, sizeof path, "%s.l", link_name);
    f = open8(path, "rb");
    while (f && fgets(line, sizeof line, f)) n += !strncmp(line, word, strlen(word));
    if (f) fclose(f);
    return n;
}
int main(int argc, char **argv)
{
    char step[64] = "", rest[4096] = "", hello[64];
    int i, backs;
    FILE *f = open8(env8("FAKE_PLAN"), "rb");
    (void)argc;
    link_name = env8("SA_LAUNCHER_LINK");
    signal(SIGTERM, ask);
    if (f) { if (fgets(step, sizeof step, f)) step[strcspn(step, "\r\n")] = 0; rest[fread(rest, 1, sizeof rest - 1, f)] = 0; fclose(f); }
    f = open8(env8("FAKE_PLAN"), "wb"); fputs(rest, f); fclose(f);
    f = open8(env8("FAKE_LOG"), "ab"); fprintf(f, "%lld start %s %s\n", now(), step, link_name && *link_name ? "linked" : "alone"); fclose(f);
    if (!link_name || !*link_name || !strcmp(step, "old")) { link_name = 0; nap(4500); return 0; }
    snprintf(hello, sizeof hello, "hello 1 %d", (int)getpid());
    tell(hello);
    tell("words nobody knows");
    if (!strcmp(step, "early")) { nap(800); return 2; }
    if (!strcmp(step, "mute")) { nap(28000); return 0; }
    if (!env8("SA_LAUNCHER_LINK_AGAIN"))
    {
        nap(!strcmp(step, "slow") ? 4000 : 500);
        tell("shown 140 150 1000 700 0 0");
    }
    nap(1200);
#ifndef _WIN32
    if (!strcmp(step, "again")) { tell("restarting"); setenv("SA_LAUNCHER_LINK_AGAIN", "1", 1); execv(argv[0], argv); return 7; }
#endif
    if (!strcmp(step, "crash")) { signal(SIGSEGV, SIG_DFL); *(volatile int *)0 = 1; }
    if (!strcmp(step, "killed")) return 9;
    while (!strcmp(step, "wait") && !asked) nap(20);
    backs = heard("back");
    tell("closing 160 170 1000 700 0 0");
    for (i = 0; i < 400 && heard("back") == backs; ++i) nap(5);
    tell(heard("back") > backs ? "gone" : "noanswer");
    nap(300);
    return !strcmp(step, "late") ? 5 : 0;
}
"""


class Run:
    """One hidden launcher opened by hand: `plan` is what each start of the game does."""

    def __init__(self, i, plan, script, setting="", seconds=120, watch=None, **env):
        self.i = i
        with open(os.path.join(i.build, "launcher.ini"), "w") as f:
            f.write("after_launch=%s\n" % (setting or "minimize"))
        plain = {"SA_HOME": i.build} if i.name == "sa" else {"BULLY_BUILD_DIR": i.build, "BULLY_DATA_DIR": i.data} if i.name == "bully" else {}
        i.start(plan, script, command=[i.launcher, "--hidden", "--quit-after", str(seconds)] + (["--game", i.name] if i.stories else []), **{**plain, "SA_ONE_WINDOW": "1", **env})
        self.seen = watch(self) if watch else None
        self.code = i.end(seconds + 20)[0]
        with open(i.env["FAKE_LOG"]) as f:
            self.game = [(int(t), rest) for t, rest in (line.rstrip("\n").split(" ", 1) for line in f)]
        self.launcher = [(int(t), what) for t, what in re.findall(r"\[onewindow\] (\d+) launcher: (.*)", i.text)]

    def at(self, side, word, nth=0):
        times = [t for t, what in side if what.split()[0] == word]
        return times[nth] if nth < len(times) else None

    def count(self, side, word):
        return len([1 for _, what in side if what.split()[0] == word])


def before(a, b):
    return a is not None and b is not None and a <= b


def held_up(run, end_game=False):
    """The launcher does not run for 6 seconds from the game's start on (a computer under load, stood in for by a stop signal)."""
    until = time.time() + 60
    while time.time() < until and not run.i.games():
        time.sleep(0.01)
    os.kill(run.i.proc.pid, signal.SIGSTOP)
    time.sleep(6)
    os.kill(run.i.proc.pid, signal.SIGCONT)
    if end_game:
        time.sleep(2)
        os.kill(int([g for g in run.i.games() if g[1] == "hello"][-1][-1]), signal.SIGTERM)


def waiting_memory(run):
    """The launcher's memory while the game plays, and before: (MB before Play, MB away)."""
    def footprint():
        out = subprocess.run(["/usr/bin/footprint", str(run.i.proc.pid)], capture_output=True, text=True).stdout
        found = re.search(r"phys_footprint: ([\d.]+) (KB|MB|GB)", out)
        return float(found.group(1)) * {"KB": 1 / 1024, "MB": 1, "GB": 1024}[found.group(2)] if found else 0
    first, until = 0, time.time() + 30
    while time.time() < until and not run.i.games():  # the highest until Play: the first readings are of a launcher that still loads
        first = max(first, footprint())
        time.sleep(0.05)
    until = time.time() + 30
    while time.time() < until and not any(g[1] == "shown" for g in run.i.games()):
        time.sleep(0.1)
    time.sleep(2.5)
    away = footprint()
    try:
        os.kill(int([g for g in run.i.games() if g[1] == "hello"][-1][-1]), 15)
    except (OSError, IndexError):
        pass
    return first, away


def one(name, work):
    i = rlc.Install(name, work)
    if not os.path.isfile(i.launcher) or not os.path.isfile(i.iso):
        print("NOT RUN  %s: no %s" % (name, "launcher built here" if not os.path.isfile(i.launcher) else "disc named"))
        return
    source = i.env["FAKE_PLAN"] + ".c"
    with open(source, "w") as f:
        f.write(GAME)
    subprocess.check_call([headless.compiler(), "-x", "c", source, "-o", i.program])
    with open(os.path.join(i.build, "build_info.json"), "w") as f:
        f.write('{"generated_revision": 99999}')
    run_dir = os.path.join(i.build, "run")

    def left():
        return [n for n in os.listdir(run_dir) if n.startswith("window-")]

    def say(ok, what, r):
        rlc.check(ok, "%s: %s" % (name, what))
        if not ok:
            print("      launcher %s\n      game %s\n      %s" % (r.launcher, r.game, i.text[-600:].replace("\n", "\n      ")))

    def gap(r):
        """ms between the launcher's window going and the game's picture; between the launcher's window coming and the game's going"""
        return r.at(r.launcher, "away") - r.at(r.game, "shown"), r.at(r.game, "gone") - r.at(r.launcher, "back")

    r = Run(i, ["good", "good"], "play@1,play@7,quit@13")
    ok = r.code == 0 and r.count(r.game, "start") == 2 and r.count(r.launcher, "away") == 2 and r.count(r.launcher, "back") == 2 and r.count(r.game, "gone") == 2
    say(ok and before(r.at(r.game, "shown"), r.at(r.launcher, "away")) and before(r.at(r.launcher, "back"), r.at(r.game, "gone")),
        "the launcher goes after the game's first picture and is back before the game's window goes, twice", r)
    if ok:
        print("      both windows there together for %d ms at the start, %d ms at the end" % gap(r))
    say(any(w == "back 160 170 1000 700 0 0" for _, w in r.launcher), "it comes back where the game was", r)
    say(not left(), "no file of the hand-over is left", r)

    r = Run(i, ["good", "good"], "play@1,play@1.0,quit@6")
    say(r.count(r.game, "start") == 1 and r.count(r.launcher, "back") == 1, "two quick presses of Play start one game", r)

    r = Run(i, ["slow"], "play@1,quit@9")
    say(r.count(r.launcher, "away") == 1 and before(r.at(r.game, "shown"), r.at(r.launcher, "away")), "a first picture after 4 seconds is waited for", r)

    if not WINDOWS:
        r = Run(i, ["good"], "play@1,quit@3", watch=held_up)
        say(r.code == 0 and r.count(r.game, "noanswer") == 1 and "held up" in str(r.launcher) and "the game ended" in str(r.launcher),
            "the launcher stands still while the game starts and ends: the end is seen all the same", r)
        r = Run(i, ["wait"], "play@1,quit@3", watch=lambda r: held_up(r, True))
        say(r.count(r.launcher, "away") == 1 and r.count(r.launcher, "back") == 1, "it stands still at the start only: it makes way late and comes back", r)

    r = Run(i, ["early"], "play@1,quit@9")
    say(r.code == 0 and r.count(r.launcher, "away") == 0 and r.count(r.launcher, "starting") == 1, "a game that ends before its picture: the launcher never went", r)

    r = Run(i, ["mute"], "play@1,quit@3")
    ended = [t for t, w in r.launcher if w.startswith("the game ended")]
    way = [t for t, w in r.launcher if "makes way" in w]
    say(r.code == 0 and way and ended and 24000 < way[0] - r.at(r.launcher, "starting") < 27000 and ended[0] - r.at(r.game, "start") < 30000,
        "a game that never reports a picture: the launcher makes way after 25 s, and the end of the process is seen without a word of it", r)

    for step, code in (("killed", 9), ("crash", None)):
        r = Run(i, [step], "play@1,quit@9")
        say(r.count(r.launcher, "back") == 1 and not r.count(r.game, "closing") and "back 140 150" in str(r.launcher), "%s without a goodbye: back at the last place" % step, r)

    r = Run(i, ["old"], "play@1,quit@9")
    say(any("older game" in w for _, w in r.launcher) and not r.count(r.launcher, "away"), "an older game that says nothing: as before", r)

    if WINDOWS:
        print("NOT RUN  %s: Restart now (macOS and Linux only)" % name)
    else:
        r = Run(i, ["again", "good"], "play@1,quit@9")
        say(r.count(r.game, "start") == 2 and r.count(r.launcher, "away") == 1 and r.count(r.launcher, "back") == 1 and before(r.at(r.game, "gone"), r.at(r.launcher, "back") + 2000)
            and before(r.at(r.game, "start", 1), r.at(r.launcher, "back")), "Restart now: the launcher stays away between the two starts", r)

    r = Run(i, ["good"], "play@1,quit@9", setting="stay")
    say(not r.launcher and "alone" in str(r.game), "Stay open: nothing is handed over", r)
    for setting in "minimize", "close":  # what a player has: the switch is off unless it is asked for
        r = Run(i, ["good"], "play@1,quit@9", setting=setting, SA_ONE_WINDOW="")
        say(not r.launcher and r.count(r.game, "start") == 1 and "alone" in str(r.game), "off by default (%s): nothing is handed over, nobody waits for a picture" % setting, r)
    r = Run(i, ["good"], "play@1,quit@30", setting="close")
    say(r.code == 0 and r.count(r.launcher, "closes") == 1 and before(r.at(r.game, "shown"), r.at(r.launcher, "closes")) and not r.count(r.launcher, "back"),
        "Close: the launcher ends at the first picture, not before", r)
    until = time.time() + 20  # its game plays on by itself: its last line belongs to no other run
    while time.time() < until and not any(g[1] in ("gone", "noanswer") for g in i.games()):
        time.sleep(0.1)

    if sys.platform == "darwin":
        r = Run(i, ["wait"], "play@1,quit@2", watch=waiting_memory)
        if r.seen:
            print("      %s: the launcher holds %.0f MB before Play, %.0f MB behind the game" % (name, *r.seen))
            say(r.count(r.launcher, "back") == 1 and r.seen[1] <= r.seen[0], "behind the game it holds no more memory than before", r)
    else:
        print("NOT RUN  %s: the waiting launcher's memory (macOS only)" % name)

    # started by RecompLauncher: an error code after the goodbye still goes on, and the note for the next start is kept
    with open(os.path.join(i.build, "launcher.ini"), "w") as f:
        f.write("after_launch=minimize\n")
    i.start(["good", "late"], "play@1,play@7,quit@200", SA_ONE_WINDOW="1")
    code = i.end(90)[0]
    note = os.path.join(run_dir, "launcher_last_end.txt")
    rlc.check(code == 5 and os.path.isfile(note), "%s: RecompLauncher: back after a normal end; an error code ends it, passed on and noted (%s)" % (name, code))


def main():
    note = os.path.join(rlc.ROOT, rlc.rl.LINK)  # the launchers note the made-up data folder there
    before = open(note, encoding="utf-8").read() if os.path.isfile(note) else None
    try:
        for name in sys.argv[1:] or ["sa", "bully", "lcs", "vcs"]:
            with tempfile.TemporaryDirectory(prefix="ow_") as work:
                one(name, os.path.realpath(work))
    finally:
        if before is not None:
            with open(note, "w", encoding="utf-8") as f:
                f.write(before)
        elif os.path.isfile(note):
            os.remove(note)
    print("one_window_check: " + ("FAIL (%d)" % len(rlc.failures) if rlc.failures else "ok"))
    return 1 if rlc.failures else 0


if __name__ == "__main__":
    sys.exit(main())
