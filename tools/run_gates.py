#!/usr/bin/env python3
"""The merge gates (docs/HELPERS.md "The gates"): the table of gates and the runner behind
tools/hooks/pre-merge-gates.sh.

    python3 tools/run_gates.py [--set commit|merge] [--hook NAME] [--all] [--json OUT] [--list]

  commit  the fast set (pre-commit hook): what is cheap and needs no game
  merge   every gate (pre-merge-commit hook, tools/release_check.py): the commit set plus the checks of mods, packs, the
          layout of the F2 page, the claims file ...

A slow gate runs only when a file it reads (INPUTS) differs from every state it has passed on before: a merge runs what the merged branch
touched, and not again what passed on the branch. Such a line says "same". --all (or SA_GATES_ALL=1) runs everything; release_check does.

One line per gate: ok / FAIL / SKIP. A gate that cannot run (its tool is not in this tree, the game is not built) prints SKIP
and the reason; in the merge set a SKIP counts as NOT passed (exit 1) unless the gate is in ALLOWED_SKIPS (with its reason).
SA_GATES_TABLE=file.json replaces the table (the guard tests use it). A hook run on a branch that lacks a tool (an older branch) does not block on that missing file: it prints it and goes on.
A gate that runs longer than its timeout is a FAIL. `SA_GATES_ONLY="a b"` / `SA_GATES_SKIP="a b"` pick gates by hand (shown
as "skip (asked)"; --json records them as "skipped (asked)", which release_check does not accept).
Exit 0: every run gate passed (and, for merge, none was skipped without an allowance). 1 otherwise.
"""
import argparse
import glob
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))

ALL = ("commit", "merge")
# a timeout catches a HANG, not a slow machine: the shared PC runs at load 50-80 at times (a gate that takes 15 s alone took 120 s there)
SLOW = 300
VERY_SLOW = 600

# The commands run in the system's shell, on Windows cmd.exe: no NAME=value in front, no single quotes, no Unix tools.
# name, command ({py} = this python, {oldpy} = the oldest python at hand), sets, timeout (s), files the gate needs in the tree
# ("game" = the built game, "launcher" = the launcher built from this very tree). Keep the commit set as fast as it is: a gate that is slow or needs a build goes to merge only.
GATES = [
    ("duplicates", "{py} tools/check_duplicates.py", ALL, SLOW, ["tools/check_duplicates.py"]),
    # one copy of game-neutral code for both games (docs/SHARED_CODE.md): copies between games/<g>/ and the rest, a game using
    # San Andreas' src/game/, a shared folder that knows a game
    ("shared_code", "{py} tools/check_shared_code.py", ALL, SLOW, ["tools/check_shared_code.py", "tools/shared_code_baseline.json"]),
    # the folders the gates above leave out until their port stage (tools/parked_paths.txt): well formed, and the list only shrinks
    ("parked", "{py} tools/parked.py", ALL, SLOW, ["tools/parked.py", "tools/parked_paths.txt"]),
    ("platform_rules", "{py} tools/check_platform_rules.py --no-duplicates", ALL, SLOW, ["tools/check_platform_rules.py"]),
    ("docs", "{py} tools/check_docs.py", ALL, SLOW, ["tools/check_docs.py"]),
    # where the private notes go (nothing to check in a public repository)
    ("internal_docs", "{py} tools/check_internal_docs.py", ALL, SLOW, ["tools/check_internal_docs.py"]),
    ("offline_setup", "{py} tools/gen_offline_setup.py --check", ALL, SLOW, ["tools/gen_offline_setup.py"]),
    ("features", "{py} tools/gen_features.py --check", ALL, SLOW, ["tools/gen_features.py"]),
    ("i18n", "{py} tools/i18n.py check-all", ALL, SLOW, ["tools/i18n.py", "tools/i18n_game.py"]),
    # merge only: minutes on a busy machine, and a commit hook that takes minutes gets skipped with --no-verify
    ("unittest", "{py} -m unittest discover -s tests/tools -q", ("merge",), VERY_SLOW, ["tests/tools"]),
    # every tool must run on the oldest Python start.sh accepts, and the build's own tests pass on it
    ("old_python", "{oldpy} -I tools/py_compat_check.py && {oldpy} -m unittest discover -s tests/tools -p test_py_compat.py -q",
     ALL, SLOW, ["tools/py_compat_check.py"]),
    ("env_switches", "{py} tools/env_switch_check.py", ALL, SLOW, ["tools/env_switch_check.py"]),
    # no file is read straight into guest RAM, which can be write protected ("Load Failed!" by chance), and our own way to read there works
    ("guest_reads", "{py} tools/guest_read_check.py", ALL, SLOW, ["tools/guest_read_check.py"]),
    ("new_functions", "{py} tools/new_function_check.py --quiet", ("merge",),  # compares with all of main: as slow as unittest
     SLOW, ["tools/new_function_check.py"]),
    # no hook holds the checkpoints back around a game function that can wait for an interrupt, without a reason in the source
    ("held_calls", "{py} tools/hookcut.py --whole", ("merge",), SLOW, ["tools/hookcut.py"]),
    ("shaders", "{py} tools/shaderc.py --check --quiet", ALL, SLOW, ["tools/shaderc.py"]),  # passes as "skipped" without compilers
    ("privacy_hosts", "{py} tools/privacy_hosts_check.py", ALL, SLOW, ["tools/privacy_hosts_check.py"]),
    ("pack_abi", "{py} tools/pack_abi_check.py", ALL, SLOW, ["tools/pack_abi_check.py"]),
    ("tool_key_texts", "{py} tools/keymap_check.py --texts", ALL, SLOW, ["tools/keymap_check.py"]),  # no text names a plain tool key without "old mode"
    # no CMake file needs a path that a package leaves out
    ("package_paths", "{py} tools/package_paths_check.py", ALL, SLOW, ["tools/package_paths_check.py"]),
    # every folder of modes/ played by made-up players: two small test programs, then seconds
    ("modes", "{py} tools/mode_check.py", ("merge",), SLOW, ["tools/mode_check.py", "modes/lib/mode.lua"]),
    ("stories_net", "{py} tools/stories_net_check.py", ("merge",), SLOW, ["tools/stories_net_check.py"]),  # GTA Stories' script calls and reads
    ("net_create", "{py} tools/net_create_check.py", ("merge",), SLOW, ["tools/net_create_check.py"]),  # free roam: "Create your CJ"
    ("net_match", "{py} tools/net_match_check.py", ("merge",), SLOW, ["tools/net_match_check.py"]),  # races and fights in a game without mod scripts
    ("race_mod", "{py} tools/race_mod_check.py", ("merge",), SLOW, ["tools/race_mod_check.py"]),
    # merge only: they look, measure or list; none needs a disc. f2_layout needs the built game.
    ("claims", "{py} tools/claims_check.py", ("merge",), SLOW, ["tools/claims_check.py", "docs/compat_claims.json"]),
    ("f2_layout", "{py} tools/f2_layout_check.py", ("merge",), SLOW, ["tools/f2_layout_check.py", "game"]),
    ("settings_search", "{py} tools/settings_search_check.py", ("merge",), SLOW, ["tools/settings_search_check.py", "game"]),  # what a player types finds the setting
    ("settings_reset", "{py} tools/settings_reset_check.py", ("merge",), SLOW, ["tools/settings_reset_check.py"]),  # shared reset callbacks and settings
    ("bugshot_readback", "{py} tools/bugshot_readback_check.py", ("merge",), SLOW, ["tools/bugshot_readback_check.py"]),  # F9 readback ordering and errors
    ("sa_marker_handover", "{py} tools/sa_marker_handover_check.py", ("merge",), SLOW, ["tools/sa_marker_handover_check.py"]),  # checkpoint ownership during parallel drawing
    ("pack_status", "{py} tools/pack_status_check.py --no-launcher", ("merge",), SLOW, ["tools/pack_status_check.py"]),
    ("device_pack", "{py} tools/device_pack_check.py", ("merge",), SLOW, ["tools/device_pack_check.py"]),
    ("vu1_lean", "{py} tools/vu1_lean_check.py", ("merge",), SLOW, ["tools/vu1_lean_check.py"]),
    ("mods_gamefolder", "{py} tools/mods_gamefolder_check.py", ("merge",), SLOW, ["tools/mods_gamefolder_check.py"]),
    ("mods_parity", "{py} tools/mods_parity_check.py", ("merge",), SLOW, ["tools/mods_parity_check.py"]),
    ("modmgr_verdict", "{py} tools/modmgr_verdict_check.py", ("merge",), SLOW, ["tools/modmgr_verdict_check.py"]),
    ("modkeys", "{py} tools/modkeys_check.py", ("merge",), SLOW, ["tools/modkeys_check.py"]),
    ("modkeymap", "{py} tools/modkeymap_check.py", ("merge",), SLOW, ["tools/modkeymap_check.py"]),
    ("mod_order", "{py} tools/mod_order_check.py", ("merge",), SLOW, ["tools/mod_order_check.py"]),
    ("catalogue_view", "{py} tools/catalogue_view_check.py", ("merge",), SLOW, ["tools/catalogue_view_check.py"]),
    ("mod_meta", "{py} tools/mod_meta_check.py", ("merge",), SLOW, ["tools/mod_meta_check.py"]),
    ("modprofiles", "{py} tools/modprofiles_check.py", ("merge",), SLOW, ["tools/modprofiles_check.py"]),
    ("update_check", "{py} tools/update_check.py", ("merge",), SLOW, ["tools/update_check.py"]),
    ("overlay_exits", "{py} tools/overlay_exits_check.py", ("merge",), SLOW, ["tools/overlay_exits_check.py"]),
    ("debug_platform", "{py} tools/debug_platform_check.py", ("merge",), SLOW, ["tools/debug_platform_check.py"]),
    ("net", "{py} tools/net_check.py", ("merge",), SLOW, ["tools/net_check.py"]),  # packets and sessions on 127.0.0.1
    ("net_keep", "{py} tools/net_keep_check.py", ("merge",), SLOW, ["tools/net_keep_check.py"]),  # San Andreas: what waited while a player stood in the pause menu
    ("net_stats", "{py} tools/net_stats_check.py", ("merge",), SLOW, ["tools/net_stats_check.py"]),  # free roam: stats lent and given back
    ("net_meet", "{py} tools/net_meet_check.py", ("merge",), SLOW, ["tools/net_meet_check.py"]),  # the meeting point: the server's own tests, then the game's side with it
    ("look", "{py} tools/look_check.py", ("merge",), SLOW, ["tools/look_check.py"]),
    ("hold_bound", "{py} tools/hold_bound_check.py", ("merge",), SLOW, ["tools/hold_bound_check.py"]),
    ("big_angle", "{py} tools/big_angle_check.py", ("merge",), SLOW, ["tools/big_angle_check.py"]),
    ("frame_limit", "{py} tools/frame_limit_check.py", ("merge",), SLOW, ["tools/frame_limit_check.py"]),
    # the launcher itself, clicked without a window: only after a change to it (INPUTS), and then it has to be built
    ("launcher_saves", "{py} tools/saves_launcher_check.py", ("merge",), VERY_SLOW, ["tools/saves_launcher_check.py", "launcher"]),
    ("launcher_packs", "{py} tools/launcher_packs_check.py", ("merge",), VERY_SLOW, ["tools/launcher_packs_check.py", "launcher"]),
    ("launcher_extras", "{py} tools/launcher_extras_check.py", ("merge",), VERY_SLOW, ["tools/launcher_extras_check.py", "launcher"]),
    ("launcher_net", "{py} tools/launcher_multiplayer_check.py", ("merge",), VERY_SLOW, ["tools/launcher_multiplayer_check.py", "launcher"]),
]

# gates that may be SKIP in the merge set without failing it: name -> why
ALLOWED_SKIPS = {
    "shaders": "needs shader compilers (Metal / DXC / glslang) that not every machine has; docs/SHADERS.md names the machine that checks them",
    "net_create": ["tools/net_create_check.py"],
    "net_meet": "needs Node for the server; docs/MULTIPLAYER.md names it as a check to run after a change there",
}

# Checks of the private notes: their tool is in no public repository, so a tree without that folder does not have the gate at all. Where the
# folder is, a missing tool is a FAIL, never a skip.
PRIVATE = {"internal_docs"}

# The slow gates and where their input starts (tools/gate_inputs.py follows includes, imports and named files from there; "=x": x alone,
# "*" also matches "/"). A gate that is not here runs every time. A gate that reads a folder by walking it must name the folder here.
# `python3 tools/gate_inputs.py GATE` prints the whole list of one.
LAUNCHER = ["=launcher/*", "=src/util/*", "=VERSION"]  # what tools/freshness.py calls the launcher's own (LAUNCHER_INPUTS)
GAME_TEXTS = ["=src/*.cpp", "=src/*.h", "=src/*.inc", "=src/*.mm", "=src/ui/lang/*"]
INPUTS = {
    "duplicates": ["tools/check_duplicates.py", "=tools/*", "=src/*", "=launcher/*", "=tests/*"],
    "old_python": ["tools/py_compat_check.py", "tests/tools/test_py_compat.py", "=*.py", "=tools/parked_paths.txt"],
    "guest_reads": ["tools/guest_read_check.py", "tests/guest_read/guest_read_check.cpp", "=tests/guest_read/*", "=src/*", "=third_party/PS2Recomp/ps2xRuntime/*",
                    "=third_party/PS2Recomp/ps2xIOP/src/*"],
    "modes": ["tools/mode_check.py", "tests/race_mod/lua_main.cpp", "=tests/race_mod/*", "=modes/*", "=src/core/net/rules/*", "=src/ui/lang/*", "=third_party/lua/*"],
    "race_mod": ["tools/race_mod_check.py", "tests/race_mod/lua_main.cpp", "=tests/race_mod/*", "=modes/lib/*", "=src/core/net/rules/*", "=src/ui/lang/*", "=third_party/lua/*"],
    "f2_layout": ["tools/f2_layout_check.py", *GAME_TEXTS],
    "settings_search": ["tools/settings_search_check.py", "tests/settings_search/settings_search_check.cpp", *GAME_TEXTS],
    "settings_reset": ["tools/settings_reset_check.py", "tests/settings_reset/settings_reset_check.cpp", "src/settings/settings.cpp",
                       "src/settings/profiles.cpp", "src/platform/touch/touch_json.cpp", "=tools/headless.py"],
    "bugshot_readback": ["tools/bugshot_readback_check.py", "=tools/headless.py", "tests/bugshot_readback",
                         "src/core/capture/problem_frames.h", "src/rhi/rhi.h", "src/rhi/upscale.h"],
    "sa_marker_handover": ["tools/sa_marker_handover_check.py", "=tools/headless.py", "tests/sa_marker_handover",
                           "src/game/sa_pardraw_marker.h", "src/game/sa_addr.h"],
    "pack_status": ["tools/pack_status_check.py", *GAME_TEXTS],
    "device_pack": ["tools/device_pack_check.py", "=src/*", "=VERSION"],
    "mods_parity": ["tools/mods_parity_check.py"],
    "modmgr_verdict": ["tools/modmgr_verdict_check.py"],
    "mod_meta": ["tools/mod_meta_check.py"],
    "modprofiles": ["tools/modprofiles_check.py"],
    "update_check": ["tools/update_check.py", "=VERSION", "=NEWS"],
    "debug_platform": ["tools/debug_platform_check.py"],
    "net": ["tools/net_check.py"],
    "stories_net": ["tools/stories_net_check.py"],
    "net_keep": ["tools/net_keep_check.py"],
    "net_match": ["tools/net_match_check.py", "tests/net/match_test.cpp", "=src/core/net/rules/*", "=third_party/lua/*"],
    "net_stats": ["tools/net_stats_check.py"],
    "net_meet": ["tools/net_meet_check.py"],
    "look": ["tools/look_check.py"],
    "launcher_saves": ["=tools/saves_launcher_check.py", "=tools/launcher_hits.py", "=tools/backup.py", *LAUNCHER],
    "launcher_packs": ["=tools/launcher_packs_check.py", "=tools/launcher_hits.py", "=tools/mods*.py", "=src/core/mods/*", *LAUNCHER],
    "launcher_extras": ["=tools/launcher_extras_check.py", "=tools/launcher_hits.py", "=tools/game_backup.py", "=tools/file_swap.py", "=tools/program_libraries.py", *LAUNCHER],
    "launcher_net": ["=tools/launcher_multiplayer_check.py", "=tools/launcher_hits.py", "=src/net/*", *LAUNCHER],
}
# tests/tools/test_<name>.py is a gate of its own, "unittest:<name>"; the slow ones have their input here
INPUTS.update({
    "unittest:guardrails": ["=tests/tools/test_guardrails.py", "=tools/run_gates.py", "=tools/gate_inputs.py", "=tools/hooks/*", "=tools/install_hooks.py",
                            "=tools/freshness.py", "=tools/release_check.py", "=tools/claims_check.py", "=tools/gamectl.py",
                            "=tools/toolchain.py", "=tools/build.py", "=tools/package_paths_check.py", "=modes/*", "=tools/pack_content.py", "=tools/recompile.py"],
    "unittest:mod_profiles": ["tests/tools/test_mod_profiles.py", "=tools/mod_index_seed.json"],
})

SKIP_EXIT = 77  # a gate's own exit code for "I could not run"; its last line is the reason


def python_cmds(env=None):
    env = env if env is not None else os.environ
    py = env.get("PYTHON") or sys.executable or "python3"
    oldpy = env.get("OLDPY") or "/usr/bin/python3"
    try:
        ok = subprocess.run([oldpy, "-c", "pass"], capture_output=True).returncode == 0
    except OSError:
        ok = False
    return py, (oldpy if ok else py)


def game_exe():
    try:
        import toolchain as tc
        return tc.SA_EXE
    except Exception:  # a tree without the build tools
        return os.path.join("build", "sa")


def select(gates, which):
    return [g for g in gates if which in g[2]]


def split_unit_tests(gates, root):
    """The "unittest" gate as one gate per test file, so that a change runs the files it concerns."""
    out = []
    for g in gates:
        tests = sorted(f for f in os.listdir(os.path.join(root, "tests", "tools")) if f.startswith("test_") and f.endswith(".py")) \
            if g[0] == "unittest" and os.path.isdir(os.path.join(root, "tests", "tools")) else []
        out += [("unittest:" + t[5:-3], g[1] + " -p " + t, g[2], g[3], g[4]) for t in tests] or [g]
    return out


class Passed:
    """Which gates passed on which contents: empty files named by key in the git folder that all worktrees share."""

    def __init__(self, root, py, oldpy):
        import gate_inputs
        self.tree = gate_inputs.Tree(root)
        common = subprocess.run(["git", "rev-parse", "--path-format=absolute", "--git-common-dir"], cwd=root, capture_output=True, text=True, check=True)
        self.dir = os.path.join(common.stdout.strip(), "sa-gates-passed")
        os.makedirs(self.dir, exist_ok=True)
        for f in os.scandir(self.dir):
            if time.time() - f.stat().st_mtime > 30 * 86400:
                os.remove(f.path)
        self.machine = [sys.platform] + [subprocess.run(c, capture_output=True, text=True).stdout for c in
                                         ([py, "-VV"], [oldpy, "-VV"], [os.environ.get("CXX") or shutil.which("c++") or py, "--version"])]

    def file(self, gate):
        """The marker of `gate` on the files as they are now; None for a gate that runs every time."""
        specs = INPUTS.get(gate[0])
        if not specs:
            return None
        also = list(self.machine)
        if "game" in gate[4]:
            st = os.stat(game_exe())
            also.append("%s %d %d" % (game_exe(), st.st_size, st.st_mtime_ns))
        return os.path.join(self.dir, self.tree.key(specs, gate[0], gate[1], *also))


def passed_before(root, py, oldpy):
    try:
        return Passed(root, py, oldpy)
    except (OSError, ImportError, subprocess.SubprocessError) as e:
        print("gates: every gate runs (%s)" % e)
        return None


def launcher_missing(root):
    """Why the launcher's own checks cannot run here: not built, or built from other files. None: it is there."""
    try:
        import freshness
        state = freshness.check("launcher", root=root)["status"]
    except Exception as e:  # a tree without the build tools
        return "the launcher's state is not known (%s)" % e
    return None if state == "current" else "the launcher of this tree is %s: python3 tools/build.py --launcher" % (
        "not built" if state == "missing" else "older than its source")


def skip_reason(gate, root):
    """-> (kind, reason) when the gate cannot run in this tree ("absent": the branch lacks the tool; "needs": a build is missing)."""
    for f in gate[4]:
        if f == "game":
            exe = game_exe()
            if not os.path.isfile(exe):
                return "needs", "the game is not built (%s): python3 tools/build.py" % exe
        elif f == "launcher":
            why = launcher_missing(root)
            if why:
                return "needs", why
        elif not os.path.exists(os.path.join(root, f)):
            if gate[0] in PRIVATE:
                return None  # it runs, and fails: the file is gone
            if f.startswith("build/"):
                return "needs", "this tree has no %s: it is built or made by a tool (the build, a pack ...), not a missing branch file" % f
            return "absent", "this tree has no %s (an older branch?)" % f
    return None


def quoted(path):
    """`path` as one word of a command for the system's shell."""
    return subprocess.list2cmdline([path]) if os.name == "nt" else shlex.quote(path)


def stop_all(p):
    """Ends a gate's shell and everything it started."""
    try:
        if os.name == "nt":
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(p.pid)], capture_output=True, timeout=30)
        else:
            os.killpg(p.pid, signal.SIGKILL)
    except (OSError, subprocess.SubprocessError):
        pass
    if p.poll() is None:
        p.kill()


def shown_output(lines, last=40, most=30):
    """What a failed gate shows: its last lines, and before them the ones further up that say FAIL (a long check goes on after a failure)."""
    above = [ln[:300] for ln in lines[:-last] if re.search(r"\bFAIL|^(ERROR|error|Traceback)\b", ln)]
    if not above:
        return "\n".join(lines[-last:])
    more = ["... and %d more" % (len(above) - most)] if len(above) > most else []
    return "\n".join(["further up:"] + above[:most] + more + ["the last %d lines:" % last] + lines[-last:])


def run_one(gate, root, py, oldpy, env):
    name, cmd, _sets, timeout, _files = gate
    cmd = cmd.format(py=quoted(py), oldpy=quoted(oldpy))
    start = time.time()
    p = subprocess.Popen(cmd, shell=True, cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
                         start_new_session=True)
    try:
        out = p.communicate(timeout=timeout)[0]
        rc = p.returncode
        timed_out = False
    except subprocess.TimeoutExpired:
        stop_all(p)
        out = p.communicate()[0] or b""
        rc, timed_out = 124, True
    text = out.decode("utf-8", "replace")
    lines = [ln for ln in text.splitlines() if ln.strip()]
    last = lines[-1][:110] if lines else ""
    secs = int(time.time() - start)
    if timed_out:
        return {"name": name, "status": "FAIL", "rc": rc, "secs": secs, "reason": "TIMEOUT after %ds" % timeout, "command": cmd,
                "tail": shown_output(lines)}
    if rc == SKIP_EXIT:
        return {"name": name, "status": "SKIP", "kind": "needs", "rc": rc, "secs": secs, "reason": last or "the gate could not run",
                "command": cmd, "tail": ""}
    return {"name": name, "status": "ok" if rc == 0 else "FAIL", "rc": rc, "secs": secs, "reason": last, "command": cmd,
            "tail": shown_output(lines)}


def run_all(root, which="commit", hook=None, gates=None, env=None, only="", skip="", allow="", jobs=8, out=print, reuse=False):
    """Runs the gates of one set. -> (exit code, [result dicts]). Results are in table order. reuse: a slow gate that passed on these very
    files is not run again."""
    env = dict(env if env is not None else os.environ)
    if os.name == "nt":  # the gates read and print UTF-8; Python there takes the computer's code page for both
        env.setdefault("PYTHONUTF8", "1")
        if not env.get("CXX") and not any(shutil.which(c, path=env.get("PATH")) for c in ("c++", "clang++", "g++")):  # the build's own compiler
            bins = sorted(glob.glob(os.path.join(root, "build", "build-tools", "llvm-mingw-*", "bin")))
            if bins:
                env["PATH"] = bins[-1] + os.pathsep + env.get("PATH", "")
    py, oldpy = python_cmds(env)
    chosen = split_unit_tests(select(gates if gates is not None else GATES, which), root)
    if not os.path.isdir(os.path.join(root, "internal")):
        chosen = [g for g in chosen if g[0] not in PRIVATE]
    only_l, skip_l, allow_l = only.split(), skip.split(), allow.split()
    results = [None] * len(chosen)
    todo, marks = [], {}
    passed = passed_before(root, py, oldpy) if reuse else None
    for i, g in enumerate(chosen):
        name = g[0]
        names = {name, name.split(":")[0]}  # "unittest" means all of them
        if (only_l and not names & set(only_l)) or names & set(skip_l):
            results[i] = {"name": name, "status": "skipped (asked)", "kind": "asked", "rc": None, "secs": 0,
                          "reason": "left out by SA_GATES_ONLY / SA_GATES_SKIP", "command": g[1]}
            continue
        why = skip_reason(g, root)
        if why and not ("launcher" in g[4] and passed and os.path.exists(passed.file(g) or "")):  # (passed on these files elsewhere: no build needed)
            results[i] = {"name": name, "status": "SKIP", "kind": why[0], "rc": None, "secs": 0, "reason": why[1], "command": g[1]}
            continue
        marks[i] = passed.file(g) if passed else None
        if marks[i] and os.path.exists(marks[i]):
            os.utime(marks[i])
            results[i] = {"name": name, "status": "ok", "reused": True, "rc": 0, "secs": 0, "reason": "same files as when it passed", "command": g[1]}
            continue
        todo.append(i)
    started = time.time()
    with ThreadPoolExecutor(max_workers=max(1, jobs)) as ex:
        futs = {i: ex.submit(run_one, chosen[i], root, py, oldpy, env) for i in todo}
        for i, f in futs.items():
            results[i] = f.result()
            if marks[i] and results[i]["status"] == "ok":
                open(marks[i], "w").close()
    merge = which == "merge"
    failed, not_passed = [], []
    same = [r["name"] for r in results if r.get("reused")]
    if same:
        out("  same  %d gates passed on these very files before: %s" % (len(same), " ".join(same)))
    for r in results:
        tag = r["status"]
        if r.get("reused"):
            continue
        if tag == "ok":
            out("  ok    %-16s %3ss  %s" % (r["name"], r["secs"], r["reason"]))
        elif tag == "FAIL":
            out("  FAIL  %-16s %3ss  %s" % (r["name"], r["secs"], r["reason"]))
            failed.append(r["name"])
        elif tag == "SKIP":
            allowed = r["name"] in ALLOWED_SKIPS or r["name"] in allow_l
            tolerated = allowed or (hook and r.get("kind") == "absent")
            out("  SKIP  %-16s %s%s" % (r["name"], r["reason"], "  [allowed: %s]" % (ALLOWED_SKIPS.get(r["name"]) or "SA_GATES_ALLOW_SKIP")
                                        if allowed else ("  [not blocking: older branch]" if tolerated else "")))
            r["allowed"] = bool(allowed)
            if merge and not tolerated:
                not_passed.append(r["name"])
        else:
            out("  skip  %-16s (asked)" % r["name"])
    for r in results:
        if r["status"] == "FAIL":
            out("\n---- %s: %s ----\n%s" % (r["name"], r["command"], r.get("tail", "")))
    total = int(time.time() - started)
    if failed or not_passed:
        if failed:
            out("\ngates (%s): FAILED: %s (%ds). Fix them; run one again with: SA_GATES_ONLY=\"<name>\" sh tools/hooks/pre-merge-gates.sh --set %s"
                % (which, " ".join(failed), total, which))
        if not_passed:
            out("\ngates (%s): NOT PASSED, could not run: %s. A gate that did not run is not a pass: build / fetch what the SKIP line names, "
                "or (a deliberate exception) SA_GATES_ALLOW_SKIP=\"<name>\" and say why in the report." % (which, " ".join(not_passed)))
        if hook:
            out("(a deliberate exception: git commit --no-verify, and say why in the report)")
        return 1, results
    left_out = [r["name"] for r in results if r["status"] not in ("ok", "SKIP")]
    if left_out:
        out("gates (%s): %d passed, %d LEFT OUT on request: this is not a full pass (%ds)"
            % (which, sum(1 for r in results if r["status"] == "ok"), len(left_out), total))
    else:
        out("gates (%s): all passed (%ds)%s" % (which, total, ", %d run, %d unchanged" % (len(results) - len(same), len(same)) if same else ""))
    return 0, results


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--set", choices=ALL, dest="which")
    ap.add_argument("--hook", help="the git hook that runs this (pre-commit: commit set, or the merge set while a merge is being concluded; pre-merge-commit: merge set)")
    ap.add_argument("--json", help="write the results here")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--all", action="store_true", help="run every gate of the set, also those whose files have not changed since they passed")
    ap.add_argument("--root", help="the checkout (default: the one the current folder is in)")
    a = ap.parse_args(argv)
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(errors="replace")  # a line the console cannot show does not end the run
    # git runs pre-merge-commit only for a merge without conflicts; one whose conflicts were resolved ends in `git commit`
    merging = a.hook == "pre-commit" and subprocess.run(["git", "rev-parse", "-q", "--verify", "MERGE_HEAD"], capture_output=True).returncode == 0
    which = a.which or ("merge" if a.hook == "pre-merge-commit" or merging else "commit")
    if a.list:
        for g in select(GATES, which):
            print("%-16s %s" % (g[0], g[1].format(py="python3", oldpy="/usr/bin/python3")))
        return 0
    gates = None
    if os.environ.get("SA_GATES_TABLE"):  # tests: a JSON list of [name, command, [sets], timeout, [files]] instead of GATES
        with open(os.environ["SA_GATES_TABLE"], encoding="utf-8") as f:
            gates = [tuple(g) for g in json.load(f)]
    root = a.root or subprocess.run(["git", "rev-parse", "--show-toplevel"], capture_output=True, text=True).stdout.strip() or os.getcwd()
    os.chdir(root)
    head = subprocess.run(["git", "rev-parse", "--abbrev-ref", "HEAD"], capture_output=True, text=True).stdout.strip()
    print("gates (%s)%s: %s in %s" % (which, " (%s hook)" % a.hook if a.hook else "", head, root))
    rc, results = run_all(root, which, a.hook, gates=gates, only=os.environ.get("SA_GATES_ONLY", ""), skip=os.environ.get("SA_GATES_SKIP", ""),
                          allow=os.environ.get("SA_GATES_ALLOW_SKIP", ""), jobs=int(os.environ.get("SA_GATES_JOBS", "8") or 8),
                          reuse=not (a.all or os.environ.get("SA_GATES_ALL") or gates))
    if a.json:
        with open(a.json, "w", encoding="utf-8") as f:
            json.dump({"set": which, "exit": rc, "gates": [{k: v for k, v in r.items() if k != "tail"} for r in results]}, f, indent=1)
    return rc


if __name__ == "__main__":
    sys.exit(main())
