#!/usr/bin/env python3
"""Headless check of the game's input hash (tools/toolchain.py game_inputs_hash) and of the doctor's stale answer.

1. the hash is stable and the cache is fast; 2. docs, launcher, tests and other tools' edits do not change it;
3. a src/game edit does; 4. a copy of the tree without .git has the same hash; 5. the doctor says current / stale
accordingly (a scratch build folder with an empty stand-in for the game). Edits are made on a scratch COPY of the
tree (build/scratch/inputs/), never on the real files.
Usage: python3 tools/check_inputs_hash.py"""
import json
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import toolchain as tc  # noqa: E402

failed = []

# runs doctor.check_build() in a process with SA_BUILD_DIR = the scratch build; argv[1] = what to write as build_info
DOCTOR = """
import sys, json
sys.path.insert(0, %r)
import toolchain as tc, doctor, recompile
recompile.why_recompile = lambda *a, **k: None
gen = recompile.generated_root('sa')
mode = sys.argv[1]
info = {'generated_inputs': (recompile.read_stamp(gen) or {}).get('inputs', ''), 'cpu': 'AVX2', 'generated': gen}
if mode == 'hash_ok':
    info.update(inputs_hash=tc.game_inputs_hash(), source={'version': 'x', 'commit': 'other'})
elif mode == 'hash_bad':
    info.update(inputs_hash='0' * 64, source=tc.source_version())
elif mode == 'old_same_commit':
    info.update(source=tc.source_version())
elif mode == 'old_other_commit':
    info.update(source={'version': 'x', 'commit': 'other'})
open(tc.SA_EXE, 'wb').close()
json.dump(info, open(tc.BUILD + '/build_info.json', 'w'))
r = doctor.check_build()
print(json.dumps({'current': r['current'], 'reasons': r['reasons']}))
""" % HERE


def check(name, ok, extra=""):
    print("[%s] %s %s" % ("ok" if ok else "FAIL", name, extra))
    if not ok:
        failed.append(name)


def copy_tree(dst):
    for rel in tc.game_input_files(ROOT) + ["docs/LAUNCHER.md", "launcher/main.cpp", "tests/CMakeLists.txt",
                                            "README.md", "tools/doctor.py"]:
        src = os.path.join(ROOT, rel)
        if os.path.isfile(src):
            os.makedirs(os.path.dirname(os.path.join(dst, rel)), exist_ok=True)
            shutil.copy2(src, os.path.join(dst, rel))


def append(root, rel, text="\n// edit\n"):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "a", encoding="utf-8") as f:
        f.write(text)


def doctor(env, mode):
    out = subprocess.run([sys.executable, "-c", DOCTOR, mode], env=env, capture_output=True, text=True)
    try:
        return json.loads(out.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError):
        return {"current": None, "reasons": [out.stdout[-300:], out.stderr[-300:]]}


def main():
    scratch = os.path.join(ROOT, "build", "scratch", "inputs")
    shutil.rmtree(scratch, ignore_errors=True)
    tree = os.path.join(scratch, "tree")
    try:
        copy_tree(tree)

        def h():
            return tc.game_inputs_hash(tree, cache=False)

        base = h()
        check("stable", h() == base)
        cold = time.time()
        warm1 = tc.game_inputs_hash(ROOT)
        warm = time.time()
        warm2 = tc.game_inputs_hash(ROOT)
        done = time.time()
        check("cached equals uncached", warm1 == warm2 == tc.game_inputs_hash(ROOT, cache=False))
        check("warm call is fast", done - warm < 0.5, "(%.3f s first, %.3f s warm)" % (warm - cold, done - warm))
        for rel in ("docs/LAUNCHER.md", "launcher/main.cpp", "tests/CMakeLists.txt", "README.md", "tools/doctor.py",
                    "src/android/new_file.cpp"):
            append(tree, rel)
        check("docs / launcher / tests / other tools / src/android edits keep it", h() == base)
        gamefile = next(r for r in tc.game_input_files(tree) if r.startswith("src/game/") and r.endswith(".cpp"))
        append(tree, gamefile)
        check("src/game edit changes it (%s)" % gamefile, h() != base)
        shutil.copy2(os.path.join(ROOT, gamefile), os.path.join(tree, gamefile))
        check("reverted edit restores it", h() == base)
        append(tree, "CMakeLists.txt", "\n# edit\n")
        check("CMakeLists.txt edit changes it", h() != base)
        shutil.copy2(os.path.join(ROOT, "CMakeLists.txt"), os.path.join(tree, "CMakeLists.txt"))
        check("tarball (no .git) hash equals the clone's", not os.path.exists(os.path.join(tree, ".git")) and
              h() == tc.game_inputs_hash(ROOT, cache=False))

        build = os.path.join(scratch, "build")
        os.makedirs(os.path.join(build, "release"), exist_ok=True)
        env = dict(os.environ, SA_BUILD_DIR=build, SA_TOOLS_GAME="sa")
        res = doctor(env, "hash_ok")
        check("doctor: current when the hash matches (other commit)", res["current"] is True, str(res["reasons"]))
        res = doctor(env, "hash_bad")
        check("doctor: stale when the hash differs", res["current"] is False and
              any("source changed" in r for r in res["reasons"]), str(res["reasons"]))
        res = doctor(env, "old_same_commit")
        check("doctor: build_info without a hash, same commit = current", res["current"] is True, str(res["reasons"]))
        res = doctor(env, "old_other_commit")
        check("doctor: build_info without a hash, other commit = stale", res["current"] is False, str(res["reasons"]))
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    print("FAILED: %s" % ", ".join(failed) if failed else "all ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
