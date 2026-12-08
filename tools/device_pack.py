#!/usr/bin/env python3
"""The game pack built from your disc with no CMake and no computer-side build tree: the runner of the on-phone build
(internal plan; the computer's route, tools/android.py pack, stays).

    python3 tools/device_pack.py kit OUT --runtime-tree build/android/cxx-runtime
        copies what a build needs (these tools, game/sa, the runtime's headers, the pack's compile flags) into OUT:
        no game code. The app would carry this folder.
    python3 OUT/tools/device_pack.py build --iso DISC --work DIR --out FILE.sapack --recomp ps2_recomp
        --analyzer ps2_analyzer --libmain libmain.so --cxx "clang++ ..." [--jobs N] [--memory MB]
        recompiles the disc (the same tools as the computer's), compiles the generated code with `--cxx` and links
        libsa_game.so against the app's libmain.so. Run the kit's copy.

A stopped build goes on where it was: each compiled unit is kept with a hash of its command and inputs. While a file
named `pause` is in the work folder no new compile starts (the app writes it when the phone is hot). Progress is
printed as lines `SA_PACK {json}`. Everything made from the disc stays in the work folder and the output.
The idea and the unit batching follow the GTA Stories port's phone build (PhoneBuild.java), GPL-3.0 as this repository.
"""
import argparse
import ast
import concurrent.futures
import glob
import hashlib
import json
import os
import shlex
import shutil
import subprocess
import sys
import threading
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PACK_FORMAT = 1
PACK_LIBRARY = "libsa_game.so"  # src/android/pack_abi.h kLibraryName
BATCH = 32  # files in a unity unit, as the computer's build has them
MB_UNIT, MB_VU1, MB_SPARE = 500, 800, 1500  # memory of a compile, of a VU1 part (640 MB on a phone with clang 21), left alone
PCH_HEADERS = ("ps2_runtime_macros.h", "ps2_runtime.h", "ps2_recompiled_functions.h", "ps2_recompiled_stubs.h",
               "ps2_syscalls.h", "ps2_stubs.h")
KIT_SCRIPTS = ("device_pack", "recompile", "sa_disc", "sa_overlays", "relocate_tables", "sync_generated", "vu1_recomp",
               "find_functions", "make_config")
KIT_INCLUDES = ("src", "third_party/PS2Recomp/ps2xRuntime/include", "third_party/PS2Recomp/ps2xRuntime/src/lib/Kernel",
                "third_party/PS2Recomp/ps2xIOP/include")


def say(**event):
    print("SA_PACK " + json.dumps(event), flush=True)


def write_pack(library, out, info):
    """The .sapack: pack.json (read first by the app) and the library. `info` gets the size and checksum."""
    with open(library, "rb") as f:
        data = f.read()
    info = dict(info, format=PACK_FORMAT, game="sa", library=PACK_LIBRARY, size=len(data),
                sha256=hashlib.sha256(data).hexdigest(), made=int(time.time()))
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    with zipfile.ZipFile(out + ".part", "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        z.writestr("pack.json", json.dumps(info, indent=1))
        z.writestr(PACK_LIBRARY, data)
    os.replace(out + ".part", out)
    return info


# ---- the kit -----------------------------------------------------------------------------------------------------------

def tool_modules(names):
    """`names` and every module of tools/ they import, at any depth."""
    seen, todo = set(), list(names)
    while todo:
        name = todo.pop()
        path = os.path.join(HERE, name + ".py")
        if name in seen or not os.path.isfile(path):
            continue
        seen.add(name)
        with open(path, encoding="utf-8") as f:
            tree = ast.parse(f.read())
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                todo += [a.name for a in node.names]
            elif isinstance(node, ast.ImportFrom) and node.module:
                todo.append(node.module)
    return sorted(seen)


def codegen_flags(command):
    """The code generation part of a CMake compile command of the runtime: defines, -f / -m / -O / -std options, in their
    order. Not the runtime's own defines (the split switch, the id table addresses): the game's code is compiled without."""
    args = shlex.split(command)
    keep = ("-D", "-f", "-march", "-mcpu", "-O", "-std", "--target")
    own = ("-DPS2X_SPLIT_RUNTIME", "-Dps2EntryRunner")
    return [a for a in args if a.startswith(keep) and not a.startswith(own)
            and (not a.startswith("-DSA_") or a.startswith("-DSA_HAVE_"))]


def make_kit(out, runtime_tree, sse2neon=None):
    import recompile
    import toolchain as tc
    with open(os.path.join(runtime_tree, "compile_commands.json"), encoding="utf-8") as f:
        commands = json.load(f)
    command = next(c["command"] for c in commands if c["file"].endswith("/src/android/pack_loader.cpp"))
    with open(os.path.join(runtime_tree, "sa_pack_abi.txt"), encoding="utf-8") as f:
        abi = f.read().strip()
    if not sse2neon:
        sse2neon = next(a[2:] for a in shlex.split(command) if a.startswith("-I") and "sse2neon" in a)
    shutil.rmtree(out, ignore_errors=True)

    def copy(rel, to=None):
        dest = os.path.join(out, to or rel)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        shutil.copy2(os.path.join(ROOT, rel), dest)

    for name in tool_modules(KIT_SCRIPTS):
        copy("tools/%s.py" % name)
    for inp in recompile.stamp_inputs():
        path = os.path.join(ROOT, inp)
        if os.path.isfile(path):
            copy(inp)
        else:
            for d, _, files in os.walk(path):
                for name in files:
                    if "__pycache__" not in d:
                        copy(os.path.relpath(os.path.join(d, name), ROOT))
    for base in KIT_INCLUDES:
        for d, _, files in os.walk(os.path.join(ROOT, base)):
            for name in files:
                if name.endswith((".h", ".hpp", ".inl")):
                    copy(os.path.relpath(os.path.join(d, name), ROOT))
    for rel in ("src/android/pack_entry.cpp", "VERSION"):
        copy(rel)
    os.makedirs(os.path.join(out, "sse2neon"), exist_ok=True)
    shutil.copy2(os.path.join(sse2neon, "sse2neon.h"), os.path.join(out, "sse2neon", "sse2neon.h"))
    src = tc.source_version()
    info = {"abi": abi, "commit": src.get("commit") or "", "version": src.get("version") or "",
            "flags": codegen_flags(command)}
    with open(os.path.join(out, "kit.json"), "w", encoding="utf-8") as f:
        json.dump(info, f, indent=1)
    return info


# ---- the build ---------------------------------------------------------------------------------------------------------

class Unit:
    def __init__(self, name, source, flags, inputs, mb=MB_UNIT):
        self.name, self.source, self.flags, self.inputs, self.mb = name, source, flags, inputs, mb

    def key(self, command):
        h = hashlib.sha1(json.dumps(command).encode())
        for path in self.inputs:
            st = os.stat(path)
            h.update(("%s %d %d\n" % (path, st.st_size, st.st_mtime_ns)).encode())
        return h.hexdigest()


def write_if_changed(path, text):
    try:
        with open(path, encoding="utf-8") as f:
            if f.read() == text:
                return
    except OSError:
        pass
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def plan_units(generated, work, kit, elf_sha1, batch=BATCH):
    """The compile units, the slowest first: VU1 parts, then the overlays and tables, then the game's code in batches."""
    ee = sorted(glob.glob(os.path.join(glob.escape(generated), "ee", "*.cpp")))
    tables = [p for p in ee if os.path.basename(p).startswith("register_functions")]
    code = [p for p in ee if p not in tables]
    vu1 = sorted(glob.glob(os.path.join(glob.escape(generated), "vu1", "*.cpp")), reverse=True)
    overlays = sorted(glob.glob(os.path.join(glob.escape(generated), "overlays", "*.cpp")))
    if not code or not tables:
        raise SystemExit("device_pack: no generated code in " + generated)
    units = []
    for p in vu1:
        units.append(Unit(os.path.basename(p)[:-4], p, [], [p], MB_VU1 if "_part" in p else MB_UNIT))
    for p in overlays:
        extra = ["-Dsa_overlays=sa_overlays_pack"] if p.endswith("sa_overlay_registry.cpp") else []
        units.append(Unit(os.path.basename(p)[:-4], p, extra, [p]))
    entry = os.path.join(kit, "src", "android", "pack_entry.cpp")
    defines = ['-DSA_PACK_ELF_SHA1="%s"' % elf_sha1] + (["-DSA_PACK_HAVE_OVERLAYS=1"] if overlays else [])
    units.append(Unit("pack_entry", entry, defines, [entry]))
    for p in tables:
        units.append(Unit(os.path.basename(p)[:-4], p, ["pch"], [p]))
    for i in range(0, len(code), batch):
        members = code[i:i + batch]
        unity = os.path.join(work, "unity", "u%04d.cpp" % (i // batch))
        write_if_changed(unity, "".join('#include "%s"\n' % p for p in members))
        units.append(Unit("u%04d" % (i // batch), unity, ["pch"], members))
    return units


def available_mb():
    try:
        with open("/proc/meminfo", encoding="ascii") as f:
            for line in f:
                if line.startswith("MemAvailable:"):
                    return int(line.split()[1]) // 1024
    except OSError:
        pass
    return None


def compile_all(units, base, pch, work, jobs, memory_mb):
    """Compiles what is not done, at most `jobs` at once and within `memory_mb` (one unit always runs)."""
    obj = os.path.join(work, "obj")
    os.makedirs(obj, exist_ok=True)
    done, used, lock = [0], [0], threading.Condition()
    failed = []

    def one(unit):
        extra = [a for a in unit.flags if a != "pch"]
        if "pch" in unit.flags:
            extra += ["-include-pch", pch]
        out = os.path.join(obj, unit.name + ".o")
        command = base + extra + ["-c", unit.source, "-o", out]
        key = unit.key(command + ([str(os.stat(pch).st_mtime_ns)] if "pch" in unit.flags else []))
        mark = os.path.join(obj, unit.name + ".ok")
        try:
            with open(mark, encoding="ascii") as f:
                if f.read() == key and os.path.isfile(out):
                    with lock:
                        done[0] += 1
                    return out
        except OSError:
            pass
        with lock:
            while (used[0] and used[0] + unit.mb > memory_mb) or os.path.exists(os.path.join(work, "pause")):
                lock.wait(2.0)
            used[0] += unit.mb
        try:
            if failed:
                return out
            r = subprocess.run(command, capture_output=True, text=True, errors="replace")
            if r.returncode:
                failed.append("%s (exit %d): %s" % (unit.name, r.returncode, r.stderr[-3000:]))
                return out
            with open(mark, "w", encoding="ascii") as f:
                f.write(key)
        finally:
            with lock:
                used[0] -= unit.mb
                done[0] += 1
                say(stage="compile", done=done[0], total=len(units))
                lock.notify_all()
        return out

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        objects = list(pool.map(one, units))
    if failed:
        raise SystemExit("device_pack: compile failed: " + failed[0])
    return objects


def link_args(driver_output):
    """The linker's arguments out of what `clang -###` prints (its last command), without the run path Termux's clang
    adds."""
    command = [ln for ln in driver_output.splitlines() if ln.lstrip().startswith('"')][-1]
    return [x for x in shlex.split(command)[1:] if not x.startswith("-rpath")]


def link_library(cxx, args, lld, response):
    """clang links, or, with `lld`, clang only says how and `lld` is started here: in an Android app clang can't start it."""
    if not lld:
        subprocess.run(cxx + args, check=True)
        return
    r = subprocess.run(cxx + ["-###"] + args, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit("device_pack: link: " + " ".join(ln for ln in r.stderr.splitlines() if "error" in ln)[:600])
    write_if_changed(response, "".join('"%s"\n' % x.replace("\\", "\\\\").replace('"', '\\"') for x in link_args(r.stderr)))
    subprocess.run(shlex.split(lld) + ["@" + response], check=True)


def place_builtins(cxx, folder):
    """clang's own runtime library for Android, from `folder` into clang's resource folder (Termux ships none)."""
    r = subprocess.run(cxx + ["-print-resource-dir"], capture_output=True, text=True, check=True)
    to = os.path.join(r.stdout.strip(), "lib", "linux")
    os.makedirs(to, exist_ok=True)
    for name in os.listdir(folder):
        if not os.path.isfile(os.path.join(to, name)):
            shutil.copyfile(os.path.join(folder, name), os.path.join(to, name))


def build_pack(a):
    work = os.path.abspath(a.work)
    os.environ["SA_BUILD_DIR"] = os.path.join(work, "build")  # read when toolchain is imported
    os.environ["SA_HOME"] = os.path.join(work, "home")
    import recompile
    import sa_disc
    import toolchain as tc
    started = time.time()
    with open(os.path.join(ROOT, "kit.json"), encoding="utf-8") as f:
        kit = json.load(f)

    say(stage="disc")
    disc = sa_disc.check(a.iso)
    if not disc.get("ok"):
        raise SystemExit("device_pack: " + str(disc.get("message")))
    generated = os.path.join(work, "generated")
    if recompile.why_recompile("sa", generated):
        say(stage="recompile")
        # the recompiler and analyzer are the app's own programs, where the tools look for built ones
        for given, rel in ((a.recomp, "ps2xRecomp/ps2_recomp"), (a.analyzer, "ps2xAnalyzer/ps2_analyzer")):
            link = tc.exe(os.path.join(tc.BUILD_DIR, "third_party", "PS2Recomp", *rel.split("/")))
            os.makedirs(os.path.dirname(link), exist_ok=True)
            if os.path.lexists(link):
                os.remove(link)
            os.symlink(os.path.abspath(given), link)
        tc.configure = lambda *args, **kw: None
        tc.cmake_build = lambda *args, **kw: True
        recompile.recompile(a.iso, dict(os.environ), out_dir=generated)

    cxx = shlex.split(a.cxx)
    if a.builtins:
        place_builtins(cxx, a.builtins)
    include = [os.path.join(ROOT, "sse2neon"), os.path.join(generated, "ee")] + [os.path.join(ROOT, p) for p in KIT_INCLUDES]
    base = cxx + kit["flags"] + ['-DSA_PACK_ABI="%s"' % kit["abi"], "-Dps2GameLibrary_EXPORTS", "-fPIC"]
    source = (kit["version"] or "dev") + (" (%s)" % kit["commit"][:10] if kit["commit"] else "")
    base += ['-DSA_PACK_SOURCE="%s"' % source] + ["-I" + p for p in include]

    say(stage="headers")
    header = os.path.join(work, "pch.hxx")
    write_if_changed(header, "".join('#include "%s"\n' % h for h in PCH_HEADERS))
    pch = header + ".pch"
    key_unit = Unit("pch", header, [], [os.path.join(generated, "ee", h) for h in PCH_HEADERS[2:4]] + [header])
    pch_command = base + ["-x", "c++-header", header, "-o", pch]
    key, mark = key_unit.key(pch_command), pch + ".ok"
    if not (os.path.isfile(pch) and os.path.isfile(mark) and open(mark, encoding="ascii").read() == key):
        subprocess.run(pch_command, check=True)
        with open(mark, "w", encoding="ascii") as f:
            f.write(key)

    units = plan_units(generated, work, ROOT, disc["sha1"])
    free = a.memory or (available_mb() or 8000) - MB_SPARE
    jobs = a.jobs or max(1, min(os.cpu_count() or 4, free // MB_UNIT))
    say(stage="compile", done=0, total=len(units), jobs=jobs, memory_mb=free)
    objects = compile_all(units, base, pch, work, jobs, free)

    say(stage="link")
    library = os.path.join(work, PACK_LIBRARY)
    response = os.path.join(work, "objects.rsp")
    write_if_changed(response, "".join('"%s"\n' % o for o in objects))
    target = [f for f in kit["flags"] if f.startswith("--target")]
    # libc++ is named here: Termux's clang would otherwise ask for libc++_shared, which the app does not load
    link_library(cxx, target + ["-shared", "-nostdlib++", "-fuse-ld=lld", "-Wl,-soname," + PACK_LIBRARY,
                                "-Wl,--no-undefined", "-Wl,--gc-sections", "-Wl,--strip-all", "-Wl,--build-id=sha1",
                                "@" + response, os.path.abspath(a.libmain), "-lc++_static", "-lc++abi", "-latomic", "-lm",
                                "-o", library], a.lld, os.path.join(work, "link.rsp"))
    stamp = recompile.read_stamp(generated) or {}
    info = write_pack(library, os.path.abspath(a.out),
                      {"abi": kit["abi"], "elf_sha1": disc["sha1"], "source": source, "commit": kit["commit"],
                       "version": kit["version"], "generated_inputs": stamp.get("inputs", "")})
    say(stage="done", out=os.path.abspath(a.out), size=info["size"], seconds=int(time.time() - started))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    k = sub.add_parser("kit")
    k.add_argument("out")
    k.add_argument("--runtime-tree", required=True)
    k.add_argument("--sse2neon")
    b = sub.add_parser("build")
    for name in ("--iso", "--work", "--out", "--recomp", "--analyzer", "--libmain", "--cxx"):
        b.add_argument(name, required=True)
    b.add_argument("--lld", help="start the linker with this command instead of letting clang do it")
    b.add_argument("--builtins", help="folder with clang's Android runtime library, for a clang without it")
    b.add_argument("--jobs", type=int, default=0)
    b.add_argument("--memory", type=int, default=0, help="MB the compiles may use together")
    a = ap.parse_args()
    sys.path.insert(0, HERE)
    if a.cmd == "kit":
        info = make_kit(os.path.abspath(a.out), os.path.abspath(a.runtime_tree), a.sse2neon)
        print("kit: %s (interface %s)" % (a.out, info["abi"]))
    else:
        build_pack(a)


if __name__ == "__main__":
    main()
