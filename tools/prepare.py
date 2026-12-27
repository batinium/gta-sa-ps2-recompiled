#!/usr/bin/env python3
"""Everything from your disc to a game to play, in one go (the launcher's one button; the same from a terminal).

    python3 tools/prepare.py ISO                     check the disc, set up the data home, check the build tools
                                                     (offer their install), recompile and build the game (ThinLTO)
    python3 tools/prepare.py ISO --install-deps      install missing build tools without asking (macOS: Apple's
                                                     installer for the Command Line Tools; Linux: the password prompt)
    python3 tools/prepare.py ISO --android           also prepare the phone's game pack (tools/android.py pack)
    python3 tools/prepare.py ISO --android --phone [--dry-run]
                                                     and install the app and the pack on the connected phone
                                                     (tools/phone.py install; --dry-run: say what adb would do)
    python3 tools/prepare.py --plan ISO              what would run, nothing changed

Resumable: each step skips what is done (the recompile when the generated code is current, the build what is built).
Stop it any time and start it again. Where it all goes: tools/sa_paths.py (the data home).
"""
import importlib
import json
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cliargs  # noqa: E402
import games  # noqa: E402
import progress  # noqa: E402  the launcher's @sa progress lines (event / stage / die)
import sa_paths  # noqa: E402

if __name__ == "__main__":
    games.hand_to_own_script("prepare.py")  # a game with one of its own (GTA Stories): RecompLauncher's older settings name this one

GAME = games.use_tools()  # `import toolchain` gives the game's own (Bully)
PY = [sys.executable, "-I", "-X", "utf8"]  # UTF-8 whatever the code page: tools/toolchain.py PY


event = progress.event


def stage(sid, title):
    progress.stage("prepare", sid, title)


def fail(msg, code="error"):
    progress.die("prepare.py", msg, code, with_log=False)


def run(args, plan):
    cmd = PY + [os.path.join(games.ROOT, *GAME.tool(args[0]).split("/"))] + args[1:]
    if plan:
        print("[prepare] would run: " + " ".join(cmd[2:]))
        return 0
    return subprocess.call(cmd)


def remember_iso(ini, iso):
    lines = []
    if os.path.isfile(ini):
        with open(ini, encoding="utf-8", errors="replace") as f:
            lines = [ln for ln in f.read().splitlines() if not ln.strip().lower().startswith("iso=")]
    os.makedirs(os.path.dirname(ini), exist_ok=True)
    with open(ini, "w", encoding="utf-8") as f:
        f.write("\n".join(lines + ["iso=" + iso]) + "\n")


def main(argv=None):
    ap = cliargs.parser(__doc__,
                        ("iso", {"nargs": "?"}),
                        ("--install-deps", {"action": "store_true"}),
                        ("--android", {"action": "store_true"}),
                        ("--phone", {"action": "store_true"}),
                        ("--dry-run", {"action": "store_true", "help": "--phone: say what adb would do, install nothing"}),
                        ("--plan", {"action": "store_true"}),
                        ("--progress", {"choices": ("text", "json"), "default": "text"}))
    a = ap.parse_args(argv)
    if a.progress == "json":
        os.environ["SA_PROGRESS"] = "json"
    import toolchain as tc  # after SA_PROGRESS
    paths = tc.PATHS
    disc = importlib.import_module(GAME["disc_module"])

    stage("home", "Setting up your data folder")
    print("[prepare] data: %s (%s)" % (paths["build"], paths["why"]))
    if GAME["data_home"] and sa_paths.home_mode(paths) and not a.plan:
        sa_paths.init_home(paths["home"])

    stage("disc", "Checking your disc")
    iso = os.path.abspath(a.iso) if a.iso else tc.find_iso(None)
    r = disc.check(iso)
    if not r.get("ok"):
        fail("%s: %s" % (iso, r.get("message")), r.get("code") or "wrong_disc")
    print("[prepare] disc ok: %s (%s sha1 %s)" % (iso, disc.ELF_NAME, r.get("sha1", "")[:12]))
    tree = sa_paths.inside_git_tree(iso)
    if tree and os.path.normcase(tree) == os.path.normcase(tc.ROOT):
        print("[prepare] note: the disc is inside the source folder (%s): it is kept out of git, but its place is "
              "outside it (it stays where it is)" % tree)
    if not a.plan:
        remember_iso(tc.GAME_INI, iso)

    stage("tools", "Checking the build tools")
    doctor = subprocess.run(PY + [os.path.join(games.ROOT, *GAME.tool("doctor.py").split("/")), "--json", "--iso", iso], capture_output=True, text=True, errors="replace")
    try:
        report = json.loads(doctor.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError):
        fail("the check (doctor.py) gave no answer: " + doctor.stderr[-400:], "python_failed")
    if report["next"] == "cpu":
        fail(report["cpu"]["message"], "cpu_unsupported")
    if report["next"] == "tools":
        if report["compiler"].get("advice"):
            fail("build tools are missing (%s). %s" % (report["compiler"]["message"], report["compiler"]["advice"]), "missing_packages")
        if not a.install_deps or tc.IS_WINDOWS:
            fail("build tools are missing (%s): run again with --install-deps, or the launcher's Install button" %
                 report["compiler"]["message"], "no_clt" if tc.IS_MACOS else "missing_packages")
        if run(["build.py", "--install-deps", "--progress", a.progress], a.plan) != 0:
            fail("installing the build tools did not finish", "install_failed")
        if tc.IS_MACOS and not a.plan and tc.macos_missing():
            fail("Apple's installer is open: finish it, then prepare again (it continues)", "no_clt")
        if tc.IS_WINDOWS:
            fail("build tools are missing (%s): install them, then prepare again" % report["compiler"]["message"], "no_vs")

    if report["next"] != "play" or a.plan:
        stage("build", "Recompiling and building the game (the first time takes longer than later ones)")
        if run(["build.py", "--recompile-if-needed", iso, "--opt", "lto", "--progress", a.progress], a.plan) != 0:
            fail("the build stopped (its log is in %s)" % paths["build"], "build_failed")
    else:
        print("[prepare] the game is built and current")

    if a.android or a.phone:
        stage("android", "Preparing the phone's game pack")
        if run(["android.py", "pack", "--recompile-if-needed", iso, "--progress", a.progress], a.plan) != 0:
            fail("the pack stopped", "android_failed")
    if a.phone:
        stage("phone", "Installing the app and the pack on the phone")
        args = ["phone.py", "install"] + (["--dry-run"] if a.dry_run else [])
        if run(args, a.plan) != 0:
            fail("installing on the phone stopped", "adb_failed")
    event(result="ok", home=paths["build"], iso=iso, exe=tc.SA_EXE)
    print("[prepare] ready: Play (or start %s)" % tc.SA_EXE)


if __name__ == "__main__":
    main()
