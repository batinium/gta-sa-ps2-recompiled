#!/usr/bin/env python3
"""Library navigation and "Compiled game" of a launcher, hidden (pictures only, no window, no browser, no real game or save).

    python3 tools/launcher_extras_check.py LAUNCHER [--keep DIR]     GTASALauncher, BullyLauncher or GTAStoriesLauncher

The header returns to the shared Library from Home and Manage game. Compiled game: "Back up" makes the file, "Restore" asks first,
puts the program back and changes nothing else in the build folder and the saves. An invalid backup changes nothing.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402
import launcher_hits as lh  # noqa: E402

ROOT = headless.ROOT
GAMES = {"GTASALauncher": ("sa", [""], "SA_DATA_DIR"), "BullyLauncher": ("bully", [""], "BULLY_DATA_DIR"), "GTAStoriesLauncher": ("stories", ["lcs"], "VCS_DATA_DIR")}
failures = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


class Run:
    def __init__(self, exe, work):
        self.exe, self.work, self.n = exe, work, 0
        self.game, self.titles, data = GAMES[os.path.splitext(os.path.basename(exe))[0]]
        self.env = lh.scratch_env(work, RECOMP_GAME=self.game, SA_PROGRESS="json")
        self.env["DT_SHARED_ROOT"] = self.env["SA_HOME_DEFAULT"]
        self.data = os.path.join(work, "data")
        self.env[data] = self.data
        if self.game != "sa":
            self.env[{"bully": "BULLY_BUILD_DIR", "stories": "VCS_BUILD_DIR"}[self.game]] = os.path.join(work, "build")
        if self.game == "stories":
            self.env["VCS_TOOLS_GAME"] = "lcs"
        if os.name != "nt":  # a game somebody plays on this computer meanwhile is not this check's
            tools = os.path.join(work, "bin")
            os.makedirs(tools)
            with open(os.path.join(tools, "pgrep"), "w") as f:
                f.write("#!/bin/sh\nexit 1\n")
            os.chmod(os.path.join(tools, "pgrep"), 0o755)
            self.env["PATH"] = tools + os.pathsep + self.env.get("PATH", "")

    def look(self, screen, script="", wait=1.0, size="1200x2600", more=(), **env):
        self.n += 1
        out = os.path.join(self.work, "look%02d" % self.n)
        r = subprocess.run([self.exe, "--screenshot", out + ".png", "--screen", screen, "--size", size, "--wait", "%g" % wait, "--hits", out + ".hits"] + list(more) +
                           (["--game", "lcs"] if self.game == "stories" else []) + (["--touch-script", script] if script else []),
                           env=dict(self.env, **env), stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=300, cwd=self.work)
        self.said = r.stderr.decode("utf-8", "replace")
        check(r.returncode == 0, "%s is drawn%s" % (screen, "" if r.returncode == 0 else ": " + self.said[-300:]))
        return lh.read_hits(out + ".hits") if r.returncode == 0 else []

    def press(self, screen, labels, after=1.5, enter=False, **env):
        """The labels (a widget's whole id label, or how it starts) pressed one after the other, then Enter; what is there then."""
        script, t = "", 1.5
        for label in labels:
            hits = [h for h in self.look(screen, script, t + 0.2, **env) if h.label.startswith(label) and h.on]
            check(bool(hits), "%s: %r is there" % (screen, label))
            if not hits:
                return []
            script, t = lh.join(script, lh.tap(*lh.center(hits[-1]), t, hover=True)), t + 1.2
        if enter:
            script = lh.join(script, "k:13@%g" % (t + 1))
        return self.look(screen, script, t + after + (6 if enter else 0), **env)


def library_navigation(run):
    management = run.look("sheet:settings")
    home = run.look("home", size="1200x760", more=("--demo", "ready"))
    check(not any("#other-" in h.label for h in management + home), "no old per-project links")
    check(not any(lh.find_hit(management, label, enabled=False) for label in
                  ("Open game library", "Launcher settings", "Other games")), "Manage game has no duplicate shortcuts")
    expected = {f"#library-card#{i}" for i in range(4)} | {f"#library-preview#{i}" for i in range(2)}

    def opens_library(screen, hits, control, **options):
        buttons = lh.find_all(hits, control)
        check(len(buttons) == 1, f"{screen} has exactly one {control}")
        if len(buttons) != 1:
            return
        opened = run.look(screen, lh.tap(*lh.center(buttons[0]), 1.5, hover=True), 3.0, **options)
        cards = [h.label for h in opened if h.on and h.label.startswith(("#library-card#", "#library-preview#"))]
        check(set(cards) == expected and len(cards) == len(expected), f"{control} opens four game cards and two previews")
        check(len(lh.find_all(opened, "Launcher settings")) == 1, "Library has a single launcher settings entry")
        check(len(lh.find_all(opened, "#library-back")) == 1, "Library has one way back to Home")
        check(lh.find_hit(opened, "#library-options") is None, "Library has no duplicate toolbar")

    opens_library("sheet:settings", management, "Library")
    options = dict(size="1200x760", more=("--demo", "ready"))
    opens_library("home", home, "#brand", **options)
    if lh.find_hit(home, "#home-library-card", enabled=False):
        opens_library("home", home, "#home-library-card", **options)


def files_in(*folders):
    out = {}
    for folder in folders:
        for d, _, names in os.walk(folder):
            for n in names:
                if not n.startswith("inputs_hash_") and "logs" not in d and n != "doctor.json" and not n.startswith("launcher"):
                    with open(os.path.join(d, n), "rb") as f:
                        out[os.path.join(d, n)] = f.read()
    return out


def compiled_game(run):
    said = subprocess.run([sys.executable, "-I", "-X", "utf8", os.path.join(ROOT, "tools", "game_backup.py"), "describe"], env=run.env, stdout=subprocess.PIPE)
    here = json.loads(said.stdout.decode("utf-8").splitlines()[-1])
    program, info = os.path.join(here["folder"], here["program"]), os.path.join(here["folder"], "build_info.json")
    check(os.path.abspath(program).startswith(os.path.abspath(run.work)), "the build folder is the scratch one")
    os.makedirs(here["folder"], exist_ok=True)
    os.makedirs(os.path.join(run.data, "mc0"), exist_ok=True)
    for path, text in ((program, b"the program" * 1000), (os.path.join(run.data, "mc0", "save"), b"a save"), (os.path.join(here["folder"], "sa.ini"), b"a = 1\n")):
        with open(path, "wb") as f:
            f.write(text)
    with open(info, "w", encoding="utf-8") as f:
        json.dump({"inputs_hash": here["inputs_hash"], "generated_inputs": here["generated_inputs"], "cpu": here["cpu"], "generated_revision": 10 ** 6}, f)
    folder = os.path.join(run.work, "my backups \u00fc")
    os.makedirs(folder)
    before = files_in(here["folder"], run.data)
    run.press("sheet:settings", ["Back up##game-" + run.titles[0]], after=8, SA_LAUNCHER_PICK_FILE=folder)
    made = os.listdir(folder)
    check(len(made) == 1 and made[0].endswith(".zip"), "Back up makes one file (%s)" % made)
    check(files_in(here["folder"], run.data) == before, "and changes nothing")
    if not made:
        return
    os.remove(program), os.remove(info)
    kept = files_in(here["folder"], run.data)
    pick = os.path.join(folder, made[0])
    run.press("sheet:settings", ["Restore##game-" + run.titles[0]], SA_LAUNCHER_PICK_FILE=pick)
    check(files_in(here["folder"], run.data) == kept, "Restore asks first")
    after = [h.label for h in run.press("sheet:settings", ["Restore##game-" + run.titles[0]], enter=True, SA_LAUNCHER_PICK_FILE=pick)]
    check(files_in(here["folder"], run.data) == kept and "Restore##dialog" not in after and "Cancel##dialog" not in after, "and Enter means Cancel")
    run.press("sheet:settings", ["Restore##game-" + run.titles[0], "Restore"], after=8, SA_LAUNCHER_PICK_FILE=pick)
    after = files_in(here["folder"], run.data)
    check(after.get(program) == before[program], "then the program is back")
    check({k: v for k, v in after.items() if k not in (program, info)} == kept, "and saves and settings are as they were")
    bad = os.path.join(folder, "holiday.zip")
    with open(bad, "wb") as f:
        f.write(b"no backup")
    run.press("sheet:settings", ["Restore##game-" + run.titles[0], "Restore"], after=6, SA_LAUNCHER_PICK_FILE=bad)
    check(files_in(here["folder"], run.data) == after, "a file that is no backup changes nothing")


def main():
    keep = lh.pop_option(sys.argv, "--keep")
    exe = os.path.abspath(lh.launcher_exe())
    work = os.path.abspath(keep) if keep else tempfile.mkdtemp(prefix="launcher-extras-")
    os.makedirs(work, exist_ok=True)
    try:
        run = Run(exe, work)
        library_navigation(run)
        compiled_game(run)
    finally:
        if not keep:
            shutil.rmtree(work, ignore_errors=True)
    print("launcher_extras_check %s" % ("FAILED (%d)" % len(failures) if failures else "ok"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
