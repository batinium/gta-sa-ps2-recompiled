#!/usr/bin/env python3
"""The game pack built from your disc with no CMake and no computer-side build tree: the runner of the on-phone build
(internal plan; the computer's route, tools/android.py pack, stays).

    python3 tools/device_pack.py kit OUT --runtime-tree build/android/cxx-runtime
        copies what a build needs (these tools, game/sa, the runtime's headers, the pack's compile flags) into OUT:
        no game code. The app carries this folder. San Andreas' kit; tools/android.py build makes every game's, from what
        "pack_build" in tools/games/<game>.json says (kit_game).
    python3 OUT/tools/device_pack.py build --iso DISC --work DIR --out FILE.sapack --recomp ps2_recomp
        --analyzer ps2_analyzer --libmain libmain.so --cxx "clang++ ..." [--jobs N] [--memory MB]
        recompiles the disc (the same tools as the computer's), compiles the generated code with `--cxx` and links
        lib<game>_game.so against the app's libmain.so. Run the kit's copy. --title ID: for which disc, in an app with several.

A stopped build goes on where it was: each compiled unit is kept with the checksums of its command, the compiler and every
file it read (Objects). With --kept FILE --keep BYTES a finished build leaves them packed for the next one, which then converts
the disc only when the converter changed and compiles only what is different. While a file
named `pause` is in the work folder no new compile starts (the app writes it when the phone is hot). Progress is
printed as lines `SA_PACK {json}`. Everything made from the disc stays in the work folder and the output.
The idea and the unit batching follow the GTA Stories port's phone build (PhoneBuild.java), GPL-3.0 as this repository.
"""
import argparse
import ast
import concurrent.futures
import glob
import hashlib
import importlib
import json
import local_codepack
import os
import pack_content  # the content and layout ids of a pack (the kit carries it; HERE is on the path)
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import zipfile
import zlib

from filehash import file_hash

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PACK_FORMAT = 1
DEFAULT_MARCH = pack_content.DEFAULT_MARCH  # the -march of every Android native library and pack: ARMv8.0, with -moutline-atomics
arch_name, flags_arch = pack_content.arch_name, pack_content.flags_arch  # the baseline a pack says it was built for (pack.json "arch")
POINTS = 10000  # the whole compile, in the progress it says
BATCH = 32  # files in a unity unit, as the computer's build has them
MB_UNIT, MB_VU1, MB_SPARE = 500, 800, 1500  # memory of a compile, of a VU1 part (690 MB on a phone), left alone
PCH_HEADERS = ("ps2_runtime_macros.h", "ps2_runtime.h", "ps2_recompiled_functions.h", "ps2_recompiled_stubs.h",
               "ps2_syscalls.h", "ps2_stubs.h")
# what every game's kit has of tools/, each with what it imports; the game's own: "scripts" of its "pack_build"
KIT_SCRIPTS = ("device_pack", "pack_content", "recompile", "sa_disc", "chd", "sync_generated", "vu1_recomp", "find_functions", "make_config")
KIT_INCLUDES = ("src", "third_party/PS2Recomp/ps2xRuntime/include", "third_party/PS2Recomp/ps2xRuntime/src/lib/Kernel",
                "third_party/PS2Recomp/ps2xIOP/include", "third_party/PS2Recomp/ps2xRuntime/host_include")


def say(**event):
    print("SA_PACK " + json.dumps(event), flush=True)


def library_name(pack):
    """The library in the pack of a game or title (src/android/pack_loader.cpp)."""
    return "lib%s_game.so" % pack


def write_pack(library, out, info):
    """A game pack: pack.json (read first by the app) and the library. `info` gets the size and checksum, and says whose it is when it is
    not San Andreas' (`game`)."""
    game = info.get("game", "sa")
    name = library_name(game)
    with open(library, "rb") as f:
        data = f.read()
    info = dict(info, format=PACK_FORMAT, game=game, library=name, size=len(data),
                sha256=hashlib.sha256(data).hexdigest(), made=int(time.time()))
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    with zipfile.ZipFile(out + ".part", "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        z.writestr("pack.json", json.dumps(info, indent=1))
        z.writestr(name, data)
    os.replace(out + ".part", out)
    return info


# ---- whose pack ---------------------------------------------------------------------------------------------------------
# The computer's route (tools/android.py) and the phone's ask the same functions, so both make the same ids. `game`: what kit_game()
# says, or the whole description; `recompile`: the game's own tools/recompile.py; `title`: "" for a game with one disc.

def kit_game(description):
    """What a build has to know about the game, out of tools/games/<game>.json: kit.json carries it to the phone."""
    phone = description["phone"]
    own = phone["pack_build"]
    return {"id": description["id"], "tools": description["tools"], "disc_module": own.get("disc_module", description["disc_module"]),
            "build_variable": description["build_folder"]["variable"], "titles": list(phone.get("titles", {}).get("ids", ())),
            "title_variable": own.get("title_variable", ""), "entry": own["entry"], "includes": own.get("includes", []),
            "moved_tables": "moved_tables" in phone["features"]}


def shared_tools(game):
    """Whether the game's tools are tools/ itself (San Andreas), not a folder of its own."""
    return game["tools"] == "tools"


def content_of(game, recompile, abi, flags, title=""):
    """The content id (tools/pack_content.py) of what is converted and compiled now."""
    if game["id"] == pack_content.GAME:
        return pack_content.content_id(ROOT, abi, flags)
    return pack_content.content_id_of(inputs_of(recompile, title), abi, flags)


def inputs_of(recompile, title=""):
    return recompile.inputs_hash(title) if title else recompile.inputs_hash()


def revision_of(game, recompile):
    """The newest fix in the code converted now: tools/pack_content.py for San Andreas, another game's recompile.py says its own."""
    if game["id"] == pack_content.GAME:
        return pack_content.made_with()
    return recompile.revision() if hasattr(recompile, "revision") else 0


def disc_to_code(game, recompile, tc, iso, env, pack, generated):
    """The disc into C++ in `generated`. A game with tools and one disc of its own has one place for the code: tc.GENERATED."""
    if shared_tools(game) or game["titles"]:
        recompile.recompile(iso, env, game=pack, out_dir=generated)
    else:
        tc.GENERATED = generated
        recompile.recompile(iso, env)


# ---- the kit -----------------------------------------------------------------------------------------------------------

def tool_modules(names, own=()):
    """The scripts (from the source's root) of `names` and of every module they import, at any depth. `own`: the game's folders; a script
    there comes along with the one of the same name in tools/, which it usually loads (tools/games.py shared_module)."""
    seen, found, todo = set(), set(), list(names)
    while todo:
        name = todo.pop()
        if name in seen:
            continue
        seen.add(name)
        for folder in tuple(own) + ("tools",):
            rel = "%s/%s.py" % (folder, name)
            path = os.path.join(ROOT, *rel.split("/"))
            if rel in found or not os.path.isfile(path):
                continue
            found.add(rel)
            with open(path, encoding="utf-8") as f:
                tree = ast.parse(f.read())
            for node in ast.walk(tree):
                if isinstance(node, ast.Import):
                    todo += [a.name for a in node.names]
                elif isinstance(node, ast.ImportFrom) and node.module:
                    todo.append(node.module)
    return sorted(found)


def kit_modules(description):
    """The scripts in the kit of the game tools/games/<game>.json describes."""
    tools = description["tools"]
    own = () if tools == "tools" else (tools, os.path.dirname(tools))
    return tool_modules(KIT_SCRIPTS + tuple(description["phone"]["pack_build"]["scripts"]), own)


def codegen_flags(command):
    """The code generation part of a CMake compile command of the runtime: defines, -f / -m / -O / -std options, in their
    order. Not the runtime's own defines (the split switch, the id table addresses): the game's code is compiled without."""
    args = shlex.split(command)
    keep = ("-D", "-f", "-march", "-mcpu", "-moutline-atomics", "-mno-outline-atomics", "-O", "-std", "--target")
    own = ("-DPS2X_SPLIT_RUNTIME", "-Dps2EntryRunner")
    return [a for a in args if a.startswith(keep) and not a.startswith(own)
            and (not a.startswith("-DSA_") or a.startswith("-DSA_HAVE_"))]


def make_kit(out, runtime_tree, sse2neon=None, description=None):
    """`description`: the game's, with its own tools already loaded (tools/games.py of_script); None: San Andreas'."""
    import recompile
    import toolchain as tc
    if description is None:
        with open(os.path.join(HERE, "games", pack_content.GAME + ".json"), encoding="utf-8") as f:
            description = json.load(f)
    game = kit_game(description)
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

    for rel in kit_modules(description):
        copy(rel)
    if game["titles"]:
        inputs = sorted({i for title in game["titles"] for i in recompile.stamp_inputs(title)})
    else:
        inputs = recompile.stamp_inputs() if hasattr(recompile, "stamp_inputs") else recompile.STAMP_INPUTS
    for inp in inputs:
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
    for base in game["includes"]:  # the game's own headers, for its entry file
        for path in sorted(glob.glob(os.path.join(glob.escape(os.path.join(ROOT, base)), "*.h"))):
            copy(os.path.relpath(path, ROOT))
    for rel in [game["entry"], description["version_file"]] + description["phone"]["pack_build"].get("files", []):
        copy(rel)
    if not shared_tools(game):  # what its tools read about the game (tools/games.py)
        copy("tools/games/%s.json" % game["id"])
    os.makedirs(os.path.join(out, "sse2neon"), exist_ok=True)
    shutil.copy2(os.path.join(sse2neon, "sse2neon.h"), os.path.join(out, "sse2neon", "sse2neon.h"))
    src = tc.source_version()
    flags = codegen_flags(command)
    info = {"abi": abi, "commit": src.get("commit") or "", "version": src.get("version") or "", "flags": flags,
            "arch": flags_arch(flags),  # the pack made on the phone says which phones it runs on
            "content": {t: content_of(game, recompile, abi, flags, t) for t in game["titles"]} or content_of(game, recompile, abi, flags),
            "content_rev": revision_of(game, recompile),
            # where this app's own code expects the game's tables
            "layout": pack_content.layout_from_flags(shlex.split(command)) if game["moved_tables"] else "",
            "game": game}
    with open(os.path.join(out, "kit.json"), "w", encoding="utf-8") as f:
        json.dump(info, f, indent=1)
    return info


# ---- the build ---------------------------------------------------------------------------------------------------------

class Unit:
    def __init__(self, name, source, flags, inputs, mb=MB_UNIT):
        self.name, self.source, self.flags, self.inputs, self.mb = name, source, flags, inputs, mb
        self.work = self.functions = 0  # for the progress (measure_work)


def file_sha(path):
    """A file's SHA-1, "" when it is not there."""
    try:
        return file_hash(path, "sha1")
    except OSError:
        return ""


def compiler_id(cxx):
    """What the compiler is, by content: its own words and the checksums of its program and of the LLVM libraries it loads.
    An object is only as good as the compiler that made it, whatever the version number says."""
    h = hashlib.sha1(subprocess.run(cxx + ["--version"], capture_output=True).stdout)
    # (not /system/bin/linker64, which starts it on a phone: a system update makes no other compiler)
    programs = [shutil.which(a) or "" for a in cxx if not a.startswith("-") and not os.path.basename(a).startswith("linker")]
    for d in filter(None, os.environ.get("LD_LIBRARY_PATH", "").split(os.pathsep)):
        programs += sorted(glob.glob(os.path.join(glob.escape(d), "libclang*.so*")) + glob.glob(os.path.join(glob.escape(d), "libLLVM*.so*")))
    for real in sorted({os.path.realpath(p) for p in programs if p}):
        h.update(("%s\n" % file_sha(real)).encode())
    return h.hexdigest()


class Objects:
    """The compiled objects and why each may be used again. Next to obj/X.o lies obj/X.json: the checksum of the command (with the
    compiler's), of every file the compiler read for it (its own list, -MD) and of the object itself. An object counts only while
    all of them are what they were: never a date, so neither a stopped clean-up, a new compiler nor an update can leave a wrong one.
    `include`: the folders where a new file could come before one that was read (the names seen there count too).

    `kept`: the file a finished build may leave (keep below); objects missing in obj/ are taken from it by the same rule."""

    def __init__(self, work, compiler="", include=(), kept=None):
        self.obj, self.compiler, self.sums, self.lock = os.path.join(work, "obj"), compiler, {}, threading.Lock()
        os.makedirs(self.obj, exist_ok=True)
        self.places = {}
        for base in include:
            for d, _, names in os.walk(base):
                for name in names:
                    self.places.setdefault(name, []).append(d)
        self.zip, self.members = None, frozenset()
        if kept and os.path.isfile(kept):
            try:
                self.zip = zipfile.ZipFile(kept)
                self.members = frozenset(self.zip.namelist())
            except (OSError, zipfile.BadZipFile):
                pass

    def close(self):
        if self.zip:
            self.zip.close()
        self.zip, self.members = None, frozenset()

    def path(self, name, end=".o"):
        return os.path.join(self.obj, name + end)

    def sum(self, path):
        with self.lock:
            have = self.sums.get(path)
        if have is None:
            have = file_sha(path)
            with self.lock:
                self.sums[path] = have
        return have

    def where(self, deps):
        """In which of the include folders the names of `deps` are found, as one checksum."""
        names = sorted({os.path.basename(p) for p in deps})
        return hashlib.sha1(json.dumps([[n, sorted(self.places[n])] for n in names if n in self.places]).encode()).hexdigest()

    def command(self, command):
        return hashlib.sha1(json.dumps([self.compiler, command]).encode()).hexdigest()

    def same(self, record, command):
        return record.get("command") == self.command(command) and bool(record.get("object")) and bool(record.get("deps")) and \
            all(self.sum(p) == s for p, s in record["deps"].items()) and record.get("where") == self.where(record["deps"])

    def read(self, name):
        try:
            with open(self.path(name, ".json"), encoding="utf-8") as f:
                record = json.load(f)
            return record if isinstance(record, dict) else {}
        except (OSError, ValueError):
            return {}

    def current(self, name, command):
        """obj/NAME.o is what `command` would make now (taken from the kept file when that has it)."""
        out = self.path(name)
        record = self.read(name)
        if record and self.same(record, command) and file_sha(out) == record["object"]:
            return True
        if not {"obj/" + name + ".o", "obj/" + name + ".json"} <= self.members:
            return False
        try:
            with self.lock:
                record = json.loads(self.zip.read("obj/" + name + ".json"))
            if not self.same(record, command):
                return False
            with self.lock:
                data = self.zip.read("obj/" + name + ".o")
        except (OSError, ValueError, AttributeError, zipfile.BadZipFile, zlib.error):
            return False
        if hashlib.sha1(data).hexdigest() != record["object"]:
            return False
        self.forget(name)
        with open(out, "wb") as f:
            f.write(data)
        self.write(name, record)
        return True

    def forget(self, name):
        """Before obj/NAME.o is written: what is written about it counts no more."""
        for end in (".json", ".ok"):  # .ok: 0.1.1's
            if os.path.exists(self.path(name, end)):
                os.remove(self.path(name, end))

    def write(self, name, record):
        with open(self.path(name, ".json") + ".part", "w", encoding="utf-8") as f:
            json.dump(record, f)
        os.replace(self.path(name, ".json") + ".part", self.path(name, ".json"))

    def made(self, name, command, out, skip=()):
        """`command` has just made `out`. Without the compiler's list of files it is used once and never again."""
        listing = self.path(name, ".d")
        try:
            with open(listing, encoding="utf-8") as f:
                deps = depfile_paths(f.read())
            os.remove(listing)
        except OSError:
            return
        deps = {p: self.sum(p) for p in deps if p not in skip}
        self.write(name, {"command": self.command(command), "deps": deps, "where": self.where(deps), "object": file_sha(out)})


def depfile_paths(text):
    """The files a compiler's -MD list names ("out.o: a.cpp b\\ c.h \\")."""
    text = text.replace("\\\n", " ")
    text = text[text.index(": ") + 2:] if ": " in text else ""
    words = re.findall(r"(?:\\.|[^\s\\])+", text)
    return [re.sub(r"\\([ #\\])", r"\1", w).replace("$$", "$") for w in words]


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


# A VU1 file that defines an untimed `vu1u_*` function (a few huge ones, up to ~1900 lines each) and no `vu1c_*` one.
# LLVM's GVN is superlinear on them: on the Mac, 19 such files (today parts 14-32) take 2003 CPU s at -O2 and 415 s at
# -O1 (heavy_vu1() is the rule, chosen by what a file defines, not by part number). Game speed with them at -O1,
# measured on the Mac only: ABBA runs in three scenes, worker_ms within the noise, some programs a few percent slower per
# batch, SA_UNTIMED_VERIFY=1 found no differing packet (docs/ANDROID.md "What the phone compiles"). Off: `build --vu1-o2` or SA_PACK_VU1_O1=0.
# Since 0.1.2 vu1_lean.py arranges these files first; this rule is for generated files it can't read.
VU1_UNTIMED = re.compile(r"^[\w:<>&*\s]*\bvu1u_\w+\s*\([^;)]*\)\s*\{", re.M)
VU1_COMPILED = re.compile(r"^[\w:<>&*\s]*\bvu1c_\w+\s*\([^;)]*\)\s*\{", re.M)


FUNCTION = re.compile(r"^(?:static |PS2_GUEST_CC )*(?:void|Vu1\w+Result) \w+\([^;{)]*\)\s*\{", re.M)


def heavy_vu1(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            text = f.read()
    except OSError:
        return False
    return bool(VU1_UNTIMED.search(text)) and not VU1_COMPILED.search(text)


# The fast VU1 programs (vu1_fast_*.cpp): the same speed (docs/PERFORMANCE.md) for under half the compile time
FAST_VU1_FLAGS = ["-O2", "-fno-unroll-loops"] + [a for o in ("rotation-max-header-size=0", "enable-misched=false", "enable-load-pre=false",
                                                             "enable-pre=false") for a in ("-mllvm", "-" + o)]


def plan_units(generated, work, kit, elf_sha1, batch=BATCH, light_vu1=True, entry="src/android/pack_entry.cpp"):
    """The compile units, the slowest first: VU1 parts, then the overlays and tables, then the game's code in batches.
    With `light_vu1` the VU1 code is arranged for a short compile (vu1_lean.py)."""
    ee = sorted(glob.glob(os.path.join(glob.escape(generated), "ee", "*.cpp")))
    tables = [p for p in ee if os.path.basename(p).startswith("register_functions")]
    code = [p for p in ee if p not in tables]
    vu1 = sorted(glob.glob(os.path.join(glob.escape(generated), "vu1", "*.cpp")), reverse=True)
    overlays = sorted(glob.glob(os.path.join(glob.escape(generated), "overlays", "*.cpp")))
    if not code or not tables:
        raise SystemExit("device_pack: no generated code in " + generated)
    units = []
    if light_vu1:  # the same code in other files, under half the work (vu1_lean.py); [] when it can't read them
        import vu1_lean
        lean = vu1_lean.write_lean(os.path.join(generated, "vu1"), os.path.join(work, "vu1"), write_if_changed, vu1_lean.fast_programs(generated))
        units += [Unit(os.path.basename(p)[:-4], p, ["-I" + os.path.join(generated, "vu1")] + flags, [p], MB_VU1) for p, flags in lean]
        if lean:
            vu1 = [p for p in vu1 if "_part" not in p]
    for p in vu1:
        light = light_vu1 and heavy_vu1(p)
        units.append(Unit(os.path.basename(p)[:-4], p, ["-O1"] if light else [], [p],
                          MB_VU1 if "_part" in p else MB_UNIT))
    # the fast versions of the VU1 programs and of the busiest functions (fast_functions.py)
    for p in sorted(glob.glob(os.path.join(glob.escape(generated), "fast", "vu1_fast_*.cpp"))):
        units.append(Unit(os.path.basename(p)[:-4], p, FAST_VU1_FLAGS if light_vu1 else [], [p], MB_VU1 if "_part" in p else MB_UNIT))
    for p in sorted(glob.glob(os.path.join(glob.escape(generated), "fast", "fast_*.cpp"))):
        units.append(Unit(os.path.basename(p)[:-4], p, [], [p], MB_UNIT))
    for p in overlays:
        extra = ["-Dsa_overlays=sa_overlays_pack"] if p.endswith("sa_overlay_registry.cpp") else []
        units.append(Unit(os.path.basename(p)[:-4], p, extra, [p]))
    entry = os.path.join(kit, *entry.split("/"))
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


WORK = (("vu1_casino", 8), ("vu1_untimed", 8), ("vu1_fast", 5), ("vu1_compiled_part", 8), ("vu1_compiled", 0.5), ("register_functions", 0.3),
        ("pack_entry", 100))


def measure_work(units):
    """What the progress counts: for each unit its share of the work (bytes of code, a VU1 file's weighted by what they cost against
    the game's code: WORK) and the functions in it."""
    for unit in units:
        size = sum(os.path.getsize(p) for p in unit.inputs)
        unit.work = max(1, int(size * next((w for prefix, w in WORK if unit.name.startswith(prefix)), 1)))
        unit.functions = 0
        if re.match(r"u\d", unit.name):
            unit.functions = len(unit.inputs)  # the recompiler writes one to a file
        elif not unit.name.startswith(("register_functions", "vu1_exact")):  # tables, stand-ins
            for path in unit.inputs:
                with open(path, encoding="utf-8", errors="replace") as f:
                    unit.functions += len(FUNCTION.findall(f.read()))


def available_mb():
    try:
        with open("/proc/meminfo", encoding="ascii") as f:
            for line in f:
                if line.startswith("MemAvailable:"):
                    return int(line.split()[1]) // 1024
    except OSError:
        pass
    return None


def compiler_env(memory_mb=None):
    """clang's environment: on the phone it gets the app's own allocator (src/android/build_malloc.c), which the app names
    in SA_BUILD_MALLOC; Android's spent a third to half of a big file's time in the kernel. It takes more memory, so not where that is short (`memory_mb`).
    Only speed, the output is the same."""
    library = os.environ.get("SA_BUILD_MALLOC", "")
    if not library or not os.path.isfile(library) or (memory_mb is not None and memory_mb < MB_VU1):
        return None
    return dict(os.environ, LD_PRELOAD=library)


def compile_all(units, base, pch, work, jobs, memory_mb, objects=None, make_pch=None):
    """Compiles what is not done, at most `jobs` at once and within `memory_mb` (one unit always runs). A free worker takes
    the first unit, in the order given, that fits the memory left: while the big ones fill it, small ones use the other cores.
    `pch`: (the precompiled header's file, the checksum of what went into it); `make_pch` makes the file, when a unit needs it."""
    objects = objects or Objects(work)
    done, used, cond = [0, 0], [0], threading.Condition()
    measure_work(units)
    work_total, functions_total = sum(u.work for u in units), sum(u.functions for u in units)
    env = compiler_env(memory_mb)
    failed = []
    pch_file, pch_content = pch

    def command_of(unit):
        extra = [a for a in unit.flags if a != "pch"]
        if "pch" in unit.flags:
            extra += ["-include-pch", pch_file]
        return base + extra + ["-MD", "-MF", objects.path(unit.name, ".d"), "-c", unit.source, "-o", objects.path(unit.name)]

    def key_of(unit):
        return command_of(unit) + ([pch_content] if "pch" in unit.flags else [])

    def finished(unit):
        done[0] += unit.work
        done[1] += unit.functions

    # what is there first: the progress starts behind it
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        there = list(pool.map(lambda u: objects.current(u.name, key_of(u)), units))
    waiting = [u for u, ok in zip(units, there) if not ok]
    for unit, ok in zip(units, there):
        if ok:
            finished(unit)
    print("[compile] %d of %d files are there from before" % (len(units) - len(waiting), len(units)), flush=True)
    say(stage="compile", done=done[0] * POINTS // work_total, total=POINTS, functions=done[1], functions_total=functions_total,
        to_compile=len(waiting))
    if make_pch and any("pch" in u.flags for u in waiting):
        make_pch()

    def take():
        """The next unit (its memory taken), or None when there is nothing left or a unit failed."""
        with cond:
            while True:
                if failed or not waiting:
                    return None
                if not os.path.exists(os.path.join(work, "pause")):
                    for i, unit in enumerate(waiting):
                        if not used[0] or used[0] + unit.mb <= memory_mb:
                            used[0] += unit.mb
                            return waiting.pop(i)
                cond.wait(2.0)

    def compile_one(unit):
        objects.forget(unit.name)
        started = time.time()
        r = subprocess.run(command_of(unit), capture_output=True, text=True, errors="replace", env=env)
        if r.returncode:
            import toolchain as tc
            failed.append("%s (%s): %s" % (unit.name, tc.describe_exit(r.returncode), r.stderr[-3000:]))
            return
        objects.made(unit.name, key_of(unit), objects.path(unit.name), skip=(pch_file,))
        print("[compile] %s %.1f s" % (unit.name, time.time() - started), flush=True)

    def worker():
        while True:
            unit = take()
            if unit is None:
                return
            try:
                compile_one(unit)
            except BaseException as e:
                failed.append("%s: %s" % (unit.name, e))
                raise
            finally:
                with cond:
                    used[0] -= unit.mb
                    finished(unit)
                    say(stage="compile", done=done[0] * POINTS // work_total, total=POINTS, functions=done[1], functions_total=functions_total)
                    cond.notify_all()

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for future in [pool.submit(worker) for _ in range(jobs)]:
            future.result()
    if failed:
        raise SystemExit("device_pack: compile failed: " + failed[0])
    return [objects.path(unit.name) for unit in units]


# ---- what stays for the next build ---------------------------------------------------------------------------------------

def kept_codepack_member(name):
    """Only flat converter output and its stamps may travel in a local kept archive."""
    parts = name.split("/")
    if any(not p or p in (".", "..") or "\\" in p or ":" in p for p in parts) or parts[0] != "generated":
        return False
    if len(parts) == 2:
        return parts[1] in local_codepack.MANAGED[3:]
    return len(parts) == 3 and parts[1] in local_codepack.PARTS[:3]


def generated_parts(generated):
    """The converted code as (path in the kept file, path here), its stamp last."""
    out = []
    for d, _, names in os.walk(generated):
        rel = os.path.relpath(d, generated).replace(os.sep, "/")
        for name in names:
            member = "generated/" + (rel + "/" if rel != "." else "") + name
            path = os.path.join(d, name)
            if kept_codepack_member(member) and not os.path.islink(path):
                out.append((member, path))
    return sorted(out, key=lambda p: (p[0] == "generated/recompile_stamp.json", p[0]))


def keep(path, work, units, reserve):
    """Leaves the converted code and the objects for the next build in one packed file, `path`, when `reserve` bytes of the
    phone's storage are free after the work folder is cleared. Its size, or 0 (then no such file is there: an older one would
    only hold what this build replaced). A file that is half written has another name."""
    part = path + ".part"
    members = generated_parts(os.path.join(work, "generated")) + \
        [("obj/%s%s" % (u.name, end), os.path.join(work, "obj", u.name + end)) for u in units for end in (".json", ".o")]
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        members = [(n, p) for n, p in members if os.path.isfile(p)]
        with zipfile.ZipFile(part, "w", zipfile.ZIP_DEFLATED, compresslevel=1, strict_timestamps=False) as z:
            for name, source in members:
                z.write(source, name)
        replaced = os.path.getsize(path) if os.path.exists(path) else 0
        free = shutil.disk_usage(os.path.dirname(path)).free + replaced + sum(os.path.getsize(p) for _, p in members)
        if free < reserve:
            raise OSError("%d MB would be free, %d are asked for" % (free // 1000000, reserve // 1000000))
        os.replace(part, path)
        return os.path.getsize(path)
    except (OSError, ValueError, zipfile.BadZipFile) as e:
        print("device_pack: nothing is kept for the next build: %s" % e, flush=True)
        for old in (part, path):
            if os.path.exists(old):
                os.remove(old)
        return 0


def restore_generated(kept, generated, inputs, revision, *, disc=None, title=None, validate=None):
    """Restore a matching local archive into a new output folder after validation."""
    if os.path.lexists(generated):
        return
    try:
        with zipfile.ZipFile(kept) as z:
            stamp = json.loads(z.read("generated/recompile_stamp.json"))
            if stamp.get("inputs") != inputs or int(stamp.get("revision") or 0) < revision:
                return
            if disc:
                metadata = json.loads(z.read("generated/" + local_codepack.NAME))
                if metadata.get("title") != title or metadata.get("converter") != inputs:
                    return
                recorded = metadata.get("disc")
                if not isinstance(recorded, dict):
                    return
                actual = local_codepack.digest_record(disc, recorded)
                if actual["sha256"] != recorded.get("sha256"):
                    return
                metadata["disc"] = actual
            parent = os.path.dirname(os.path.abspath(generated))
            os.makedirs(parent, exist_ok=True)
            with tempfile.TemporaryDirectory(prefix=".kept-codepack-", dir=parent) as tmp:
                candidate = os.path.join(tmp, "generated")
                for name in (n for n in z.namelist() if kept_codepack_member(n)):
                    to = os.path.join(candidate, *name.split("/")[1:])
                    os.makedirs(os.path.dirname(to), exist_ok=True)
                    with z.open(name) as source, open(to, "xb") as f:
                        shutil.copyfileobj(source, f, 1 << 20)
                if disc:
                    local_codepack.write_codepack_sidecar(candidate, metadata)
                if validate and validate(candidate):
                    return
                if not os.path.lexists(generated):
                    os.rename(candidate, generated)
    except (OSError, ValueError, KeyError, AttributeError, TypeError, OverflowError, zipfile.BadZipFile, zlib.error) as e:
        print("device_pack: the kept converted code is not used: %s" % e, flush=True)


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
    r = subprocess.run(cxx + ["-###"] + args, capture_output=True, text=True, errors="replace")
    if r.returncode:
        raise SystemExit("device_pack: link: " + " ".join(ln for ln in r.stderr.splitlines() if "error" in ln)[:600])
    write_if_changed(response, "".join('"%s"\n' % x.replace("\\", "\\\\").replace('"', '\\"') for x in link_args(r.stderr)))
    subprocess.run(shlex.split(lld) + ["@" + response], check=True)


def place_builtins(cxx, folder):
    """clang's own runtime library for Android, from `folder` into clang's resource folder (Termux ships none)."""
    r = subprocess.run(cxx + ["-print-resource-dir"], capture_output=True, text=True, errors="replace", check=True)
    to = os.path.join(r.stdout.strip(), "lib", "linux")
    os.makedirs(to, exist_ok=True)
    for name in os.listdir(folder):
        if not os.path.isfile(os.path.join(to, name)):
            shutil.copyfile(os.path.join(folder, name), os.path.join(to, name))


def build_pack(a):
    work = os.path.abspath(a.work)
    with open(os.path.join(ROOT, "kit.json"), encoding="utf-8") as f:
        kit = json.load(f)
    game, title = kit["game"], a.title
    if title not in (game["titles"] or [""]):
        raise SystemExit("device_pack: --title is one of: %s" % (", ".join(game["titles"]) or "none, this app has one game"))
    pack = title or game["id"]
    # read when toolchain is imported
    os.environ[game["build_variable"]] = os.environ["SA_BUILD_DIR"] = os.path.join(work, "build")
    os.environ["SA_HOME"] = os.path.join(work, "home")
    if title:
        os.environ[game["title_variable"]] = title
    if not shared_tools(game):
        sys.path.insert(0, os.path.join(ROOT, *game["tools"].split("/")))
    import toolchain as tc  # first: a game's own puts its tools and folders in place
    import recompile
    disc_module = importlib.import_module(game["disc_module"])
    started = time.time()

    say(stage="disc")
    disc = disc_module.check(a.iso, (title,)) if title else disc_module.check(a.iso)
    if not disc.get("ok"):
        raise SystemExit("device_pack: " + str(disc.get("message")))
    generated = os.path.join(work, "generated")
    if local_codepack.codepack_interrupted(generated):
        with local_codepack.codepack_lock(generated):
            pass  # allow reuse of the recovered set
    why = recompile.why_recompile(pack, generated, disc=a.iso)
    if why and a.kept and os.path.isfile(a.kept) and not os.path.lexists(generated):
        restore_generated(a.kept, generated, inputs_of(recompile, title), revision_of(game, recompile),
                          disc=a.iso, title=pack, validate=lambda root: recompile.why_recompile(pack, root, disc=a.iso))
        why = recompile.why_recompile(pack, generated, disc=a.iso)
    if why:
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
        disc_to_code(game, recompile, tc, a.iso, dict(os.environ), pack, generated)
        why = recompile.why_recompile(pack, generated, disc=a.iso)
        if why:
            raise SystemExit("device_pack: could not verify converted code: " + why)

    layout = pack_content.layout_from_json(os.path.join(generated, "relocate_tables.json"))
    if kit.get("layout") and layout != kit["layout"]:  # before an hour of compiling: this app would read other memory
        raise SystemExit("device_pack: the recompiled code has the game's tables at other addresses than this app (%s; the app: %s)"
                         % (layout or "not moved", kit["layout"]))

    cxx = shlex.split(a.cxx)
    if a.builtins:
        place_builtins(cxx, a.builtins)
    include = [os.path.join(ROOT, "sse2neon"), os.path.join(generated, "ee")] + \
        [os.path.join(ROOT, p) for p in KIT_INCLUDES + tuple(game["includes"])]
    base = cxx + kit["flags"] + ["-Dps2GameLibrary_EXPORTS", "-fPIC"] + ["-I" + p for p in include]
    source = (kit["version"] or "dev") + (" (%s)" % kit["commit"][:10] if kit["commit"] else "")

    say(stage="headers")
    objects = Objects(work, compiler_id(cxx), include, a.kept)
    header = os.path.join(work, "pch.hxx")
    write_if_changed(header, "".join('#include "%s"\n' % h for h in PCH_HEADERS))
    pch = header + ".pch"
    pch_command = base + ["-x", "c++-header", header, "-MD", "-MF", objects.path("pch", ".d"), "-o", pch]

    def make_pch():
        """clang takes the file only while the headers have the dates it saw: made again when one has another."""
        record = objects.read("pch")
        dates = [os.stat(p).st_mtime_ns if os.path.exists(p) else 0 for p in sorted(record.get("deps", {}))]
        if record and objects.same(record, pch_command) and record.get("dates") == dates and file_sha(pch) == record["object"]:
            return
        objects.forget("pch")
        subprocess.run(pch_command, check=True, env=compiler_env())
        objects.made("pch", pch_command, pch)
        record = objects.read("pch")
        if not record:
            raise SystemExit("device_pack: the compiler did not say which headers it read")
        objects.write("pch", dict(record, dates=[os.stat(p).st_mtime_ns for p in sorted(record["deps"])]))

    def pch_record():
        """What went into the precompiled header, without making it: from the last build, or the kept file's."""
        record = objects.read("pch")
        if not record and "obj/pch.json" in objects.members:
            try:
                record = json.loads(objects.zip.read("obj/pch.json"))
            except (OSError, ValueError, zipfile.BadZipFile, zlib.error):
                record = {}
        return record if record and objects.same(record, pch_command) else {}

    record = pch_record()
    if not record:
        make_pch()
        record = objects.read("pch")
    # the units depend on what the header holds, not on the file (clang writes dates into it)
    pch_content = hashlib.sha1(json.dumps([record["command"], sorted(record["deps"].items()), record["where"]]).encode()).hexdigest()

    if game["moved_tables"]:  # the second versions of busy functions are San Andreas' (tools/android.py pack)
        import fast_functions
        fast_functions.make_fast(generated)
    units = plan_units(generated, work, ROOT, disc["sha1"],
                       light_vu1=not a.vu1_o2 and os.environ.get("SA_PACK_VU1_O1") != "0", entry=game["entry"])
    for unit in units:  # the version and the interface id are in the pack's own entry, so only that file is new with every version
        if unit.name == "pack_entry":
            unit.flags = unit.flags + ['-DSA_PACK_ABI="%s"' % kit["abi"], '-DSA_PACK_SOURCE="%s"' % source] + \
                (['-DSA_PACK_GAME="%s"' % title] if title else [])
    free = a.memory or (available_mb() or 8000) - MB_SPARE
    jobs = a.jobs or max(1, min(os.cpu_count() or 4, free // MB_UNIT))
    say(stage="compile", done=0, total=POINTS, units=len(units), jobs=jobs, memory_mb=free)
    compiled = compile_all(units, base, (pch, pch_content), work, jobs, free, objects, make_pch)
    objects.close()

    say(stage="link")
    library = os.path.join(work, library_name(pack))
    response = os.path.join(work, "objects.rsp")
    write_if_changed(response, "".join('"%s"\n' % o for o in compiled))
    target = [f for f in kit["flags"] if f.startswith("--target")]
    # libc++ is named here: Termux's clang would otherwise ask for libc++_shared, which the app does not load
    link_library(cxx, target + ["-shared", "-nostdlib++", "-fuse-ld=lld", "-Wl,-soname," + library_name(pack),
                                "-Wl,--no-undefined", "-Wl,--gc-sections", "-Wl,--strip-all", "-Wl,--build-id=sha1",
                                "@" + response, os.path.abspath(a.libmain), "-lc++_static", "-lc++abi", "-latomic", "-lm",
                                "-o", library], a.lld, os.path.join(work, "link.rsp"))
    stamp = recompile.read_stamp(generated) or {}
    # the content id again from the kit's own files: what is on this phone is what the pack was made from
    content = content_of(game, recompile, kit["abi"], kit["flags"], title)
    info = write_pack(library, os.path.abspath(a.out),
                      {"game": pack, "abi": kit["abi"], "elf_sha1": disc["sha1"], "source": source, "commit": kit["commit"],
                       "version": kit["version"], "arch": kit.get("arch") or flags_arch(kit["flags"]), "generated_inputs": stamp.get("inputs", ""),
                       "content": content, "content_rev": revision_of(game, recompile),
                       "layout": layout})
    kept = 0
    if a.kept and a.keep >= 0:
        begun = time.time()
        kept = keep(os.path.abspath(a.kept), work, units + [Unit("pch", header, [], [])], a.keep)
        print("[keep] %.1f MB in %.1f s" % (kept / 1e6, time.time() - begun), flush=True)
    say(stage="done", out=os.path.abspath(a.out), size=info["size"], seconds=int(time.time() - started), kept=kept)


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
    b.add_argument("--title", default="", help="an app with several games: which one's disc this is")
    b.add_argument("--lld", help="start the linker with this command instead of letting clang do it")
    b.add_argument("--builtins", help="folder with clang's Android runtime library, for a clang without it")
    b.add_argument("--kept", help="the file an earlier build left (--keep): what is still right in it is not made again")
    b.add_argument("--keep", type=int, default=-1, metavar="BYTES",
                   help="leave such a file when this much storage is free afterwards (default: no)")
    b.add_argument("--vu1-o2", action="store_true", help="compile the heavy VU1 files at -O2 too (as before; same as SA_PACK_VU1_O1=0)")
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
