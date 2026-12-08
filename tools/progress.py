"""Progress lines for the launcher: with SA_PROGRESS=json (build.py --progress json) the tools also print
machine-readable lines, `@sa {...}`. One home for event / stage / die (tools/toolchain.py, android.py, ios.py, phone.py,
prepare.py, android_env.py, android_doctor.py, sa_paths.py). Standard library only, no side effects on import, so any
script can import it before tools/toolchain.py.

Also `apply_game_arg()`: `--game NAME` on a build script's command line -> SA_TOOLS_GAME, which tools/toolchain.py reads
when it is imported (build.py, doctor.py, recompile.py call it before `import toolchain`).
"""
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EVENT_PREFIX = "@sa "


def json_progress():
    """SA_PROGRESS=json: the launcher reads `@sa {...}` lines."""
    return os.environ.get("SA_PROGRESS") == "json"


def event(**fields):
    """One `@sa {...}` line (only with SA_PROGRESS=json)."""
    if json_progress():
        print(EVENT_PREFIX + json.dumps(fields), flush=True)


def stage(tag, stage_id, title):
    """A new step: `[tag] title` for people, plus the stage event for the launcher."""
    print("[%s] %s" % (tag, title), flush=True)
    event(stage=stage_id, title=title)


def die(tool, msg, code, log=None, with_log=True):
    """Stops with exit code 1: the error event (with a `log` field relative to the repository when with_log), then
    `tool: msg` on stderr."""
    if json_progress():
        fields = {"error": code, "message": msg}
        if with_log:
            fields["log"] = os.path.relpath(log, ROOT).replace(os.sep, "/") if log else None
        print(EVENT_PREFIX + json.dumps(fields), flush=True)
    print(tool + ": " + msg, file=sys.stderr)
    sys.exit(1)


def game_from_argv(argv=None):
    """The value of `--game NAME` / `--game=NAME` in argv (default sys.argv), None when absent."""
    argv = sys.argv if argv is None else argv
    for i, arg in enumerate(argv[1:], 1):
        if arg == "--game" and i + 1 < len(argv):
            return argv[i + 1]
        if arg.startswith("--game="):
            return arg.partition("=")[2]
    return None


def apply_game_arg():
    """`--game NAME` -> SA_TOOLS_GAME (call before `import toolchain`, only from a script's __main__)."""
    if game_from_argv():
        os.environ["SA_TOOLS_GAME"] = game_from_argv()
