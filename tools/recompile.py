#!/usr/bin/env python3
"""Recompile the game: your ISO -> generated C++ (ee/, vu1/, overlays/).

    python tools/recompile.py ["path/to/Grand Theft Auto - San Andreas (USA) (v1.03).iso"]

Without an argument the disc is taken from SA_ISO, iso=... in build/sa.ini or sa.ini, or a '*San Andreas*.iso'
in the repository root. `--check` says whether generated code is current (recompile_stamp.json: a hash of the
recompiler, its config and the function map). Uses the committed function map (game/sa); Ghidra is only needed
to redo the analysis (tools/ghidra_analyze.py). To recompile and build in one go: python tools/build.py --recompile
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


import progress  # noqa: E402

if __name__ == "__main__":
    progress.apply_game_arg()  # --game NAME -> SA_TOOLS_GAME before toolchain reads it
import local_codepack  # noqa: E402
import pack_content  # noqa: E402
import toolchain as tc  # noqa: E402

ELF_NAME = "SLUS_209.46"
ELF = os.path.join(tc.BUILD, "elf", ELF_NAME)
GENERATED = tc.PATHS["generated"] if tc.HOME_MODE else os.path.join(tc.ROOT, "generated")
STAMP = os.path.join(GENERATED, "recompile_stamp.json")

# What the generated code depends on besides the disc: the recompiler (and the runtime headers it compiles in: the
# stub list), the config and function map, and the scripts that translate and sync. A change to any of them means a
# recompile; nothing else does (the runtime and src/ are compiled, not generated).
STAMP_INPUTS = [
    "game/sa",
    "third_party/PS2Recomp/ps2xRecomp",
    "third_party/PS2Recomp/ps2xRuntime/include/ps2_call_list.h",
    "third_party/PS2Recomp/ps2xRuntime/include/ps2_runtime_calls.h",
    "third_party/PS2Recomp/ps2xRuntime/include/runtime/ps2_address.h",
    "third_party/PS2Recomp/ps2xRuntime/include/runtime/ps2_memory.h",
    "tools/recompile.py",
    "tools/vu1_recomp.py",
    "tools/sa_overlays.py",
    "tools/relocate_tables.py",
    "tools/make_config.py",
]


def step(title, stage_id=None):
    print(f"[recompile] {title}")
    if stage_id:
        tc.stage(stage_id, title[0].upper() + title[1:])


def generated_root(game="sa", override=None):
    """The folder of generated code (ee/, vu1/, overlays/, recompile_stamp.json): `override` - the folder or its
    ee/ - else generated-sa/ if present or generated/."""
    _ = game
    if override:
        path = os.path.abspath(os.path.expanduser(override)).rstrip(os.sep)
        return os.path.dirname(path) if os.path.basename(path) == "ee" else path
    if tc.HOME_MODE:  # the data home's generated-sa/ (tools/sa_paths.py)
        return GENERATED
    sa_gen = os.path.join(tc.ROOT, "generated-sa")
    if os.path.isdir(os.path.join(sa_gen, "ee")) and not os.path.isdir(os.path.join(GENERATED, "ee")):
        return sa_gen
    return GENERATED


def reloc_base(root, table="ptrs"):
    """The address tools/relocate_tables.py put a table at in the generated code of `root` (the game's own: not relocated)."""
    own = {
        "ptrs": 0x007A8780, "stream": 0x007C3C70, "cargen": 0x007BC770, "img": 0x007FE850,
        "objdat": 0x006A2F70, "carcols": 0x007B7320, "darkel": 0x008014E0,
        "vislist": 0x00703BC0, "lodlist": 0x00704B80, "invlist": 0x00705C40, "scratchlod": 0x70000018,
        "loadedveh": 0x007FE6B0,
        "cargrp": 0x006A1FF0, "cargrpcnt": 0x006A2690,
        "pedgrp": 0x006A1690, "pedgrpcnt": 0x006A2610,
    }[table]
    try:
        with open(os.path.join(root, "relocate_tables.json"), encoding="utf-8") as f:
            j = json.load(f)
        t = j.get("tables", {}).get(table)
        return "0x%08X" % int(t["new_base"] if t else (j["new_base"] if table == "ptrs" and "tables" not in j else own))
    except (OSError, ValueError, KeyError):
        return "0x%08X" % own


def cmake_game_defines(build_dir, game, root):
    """The CMake values a build tree needs for generated code in `root`, only those its cache lacks."""
    want = {"SA_GAME": game, "SA_GENERATED_DIR": os.path.join(root, "ee").replace(os.sep, "/")}
    # CMakeLists.txt's own default, beside the source: in a player's data folder GENERATED is elsewhere and has to be passed
    default = {"SA_GAME": "sa", "SA_GENERATED_DIR": os.path.join(tc.ROOT, "generated", "ee").replace(os.sep, "/")}
    want["SA_MODELINFO_PTRS_BASE"] = reloc_base(root)  # [sa] wide ids: the relocation pass's table address (tools/relocate_tables.py)
    default["SA_MODELINFO_PTRS_BASE"] = "0x007A8780"
    want["SA_STREAMINFO_BASE"] = reloc_base(root, "stream")
    want["SA_CARGEN_BASE"] = reloc_base(root, "cargen")
    want["SA_CARGEN_CAPACITY"] = "400"
    want["SA_IMAGE_BASE"] = reloc_base(root, "img")
    want["SA_IMAGE_CAPACITY"] = "8"
    want["SA_OBJECTDAT_BASE"] = reloc_base(root, "objdat")
    want["SA_OBJECTDAT_CAPACITY"] = "160"
    want["SA_CARCOLS_BASE"] = reloc_base(root, "carcols")
    want["SA_CARCOLS_CAPACITY"] = "128"
    want["SA_DARKEL_BASE"] = reloc_base(root, "darkel")
    want["SA_DARKEL_CAPACITY"] = "800"
    want["SA_VISLIST_BASE"] = reloc_base(root, "vislist")
    want["SA_VISLIST_CAPACITY"] = "1000"
    want["SA_LODLIST_BASE"] = reloc_base(root, "lodlist")
    want["SA_LODLIST_CAPACITY"] = "1000"
    want["SA_INVLIST_BASE"] = reloc_base(root, "invlist")
    want["SA_INVLIST_CAPACITY"] = "149"
    want["SA_SCRATCHLOD_BASE"] = reloc_base(root, "scratchlod")
    want["SA_SCRATCHLOD_CAPACITY"] = "1019"
    want["SA_LOADEDVEH_BASE"] = reloc_base(root, "loadedveh")
    want["SA_LOADEDVEH_CAPACITY"] = "8"
    want["SA_CARGRP_BASE"] = reloc_base(root, "cargrp")
    want["SA_CARGRP_CAPACITY"] = "34"
    want["SA_CARGRP_MEMBERS"] = "23"
    want["SA_CARGRPCNT_BASE"] = reloc_base(root, "cargrpcnt")
    want["SA_PEDGRP_BASE"] = reloc_base(root, "pedgrp")
    want["SA_PEDGRP_CAPACITY"] = "57"
    want["SA_PEDGRPCNT_BASE"] = reloc_base(root, "pedgrpcnt")
    want["SA_CARMODS_SLOTS"] = "18"
    try:
        with open(os.path.join(root, "relocate_tables.json"), encoding="utf-8") as f:
            j = json.load(f)
            want["SA_ID_EXTRA"] = str(int(j.get("id_extra", 0)))
            want["SA_TXD_EXTRA"] = str(int(j.get("txd_extra", 0)))
            want["SA_COL_EXTRA"] = str(int(j.get("col_extra", 0)))
            want["SA_IPL_EXTRA"] = str(int(j.get("ipl_extra", 0)))
            for tbl, cap_key in (
                ("cargen", "SA_CARGEN_CAPACITY"),
                ("img", "SA_IMAGE_CAPACITY"),
                ("objdat", "SA_OBJECTDAT_CAPACITY"),
                ("carcols", "SA_CARCOLS_CAPACITY"),
                ("darkel", "SA_DARKEL_CAPACITY"),
                ("vislist", "SA_VISLIST_CAPACITY"),
                ("lodlist", "SA_LODLIST_CAPACITY"),
                ("invlist", "SA_INVLIST_CAPACITY"),
                ("scratchlod", "SA_SCRATCHLOD_CAPACITY"),
                ("loadedveh", "SA_LOADEDVEH_CAPACITY"),
                ("cargrp", "SA_CARGRP_CAPACITY"),
                ("pedgrp", "SA_PEDGRP_CAPACITY"),
                ("carmods", "SA_CARMODS_SLOTS"),
            ):
                entry = j.get("tables", {}).get(tbl)
                if entry and "capacity" in entry:
                    want[cap_key] = str(int(entry["capacity"]))
                if tbl == "cargrp" and entry and "members" in entry:
                    want["SA_CARGRP_MEMBERS"] = str(int(entry["members"]))
    except (OSError, ValueError):
        want["SA_ID_EXTRA"] = "0"
        want["SA_TXD_EXTRA"] = "2390"
        want["SA_COL_EXTRA"] = "145"
        want["SA_IPL_EXTRA"] = "0"
    default["SA_ID_EXTRA"] = "5900"
    default["SA_TXD_EXTRA"] = "2390"
    default["SA_COL_EXTRA"] = "145"
    default["SA_IPL_EXTRA"] = "0"
    default["SA_STREAMINFO_BASE"] = "0x007C3C70"
    default["SA_CARGEN_BASE"] = "0x007BC770"
    default["SA_CARGEN_CAPACITY"] = "400"
    default["SA_IMAGE_BASE"] = "0x007FE850"
    default["SA_IMAGE_CAPACITY"] = "8"
    default["SA_OBJECTDAT_BASE"] = "0x006A2F70"
    default["SA_OBJECTDAT_CAPACITY"] = "160"
    default["SA_CARCOLS_BASE"] = "0x007B7320"
    default["SA_CARCOLS_CAPACITY"] = "128"
    default["SA_DARKEL_BASE"] = "0x008014E0"
    default["SA_DARKEL_CAPACITY"] = "800"
    default["SA_VISLIST_BASE"] = "0x00703BC0"
    default["SA_VISLIST_CAPACITY"] = "1000"
    default["SA_LODLIST_BASE"] = "0x00704B80"
    default["SA_LODLIST_CAPACITY"] = "1000"
    default["SA_INVLIST_BASE"] = "0x00705C40"
    default["SA_INVLIST_CAPACITY"] = "149"
    default["SA_SCRATCHLOD_BASE"] = "0x70000018"
    default["SA_SCRATCHLOD_CAPACITY"] = "1019"
    default["SA_LOADEDVEH_BASE"] = "0x007FE6B0"
    default["SA_LOADEDVEH_CAPACITY"] = "8"
    default["SA_CARGRP_BASE"] = "0x006A1FF0"
    default["SA_CARGRP_CAPACITY"] = "34"
    default["SA_CARGRP_MEMBERS"] = "23"
    default["SA_CARGRPCNT_BASE"] = "0x006A2690"
    default["SA_PEDGRP_BASE"] = "0x006A1690"
    default["SA_PEDGRP_CAPACITY"] = "57"
    default["SA_PEDGRPCNT_BASE"] = "0x006A2610"
    default["SA_CARMODS_SLOTS"] = "18"
    out = {}
    for key, value in want.items():
        have = tc.cached_value(build_dir, key)
        have = have if have is not None else default[key]
        same = os.path.realpath(have) == os.path.realpath(value) if key == "SA_GENERATED_DIR" else have == value
        if not same:
            out[key] = value
    return out


def stamp_inputs(game="sa"):
    _ = game
    return list(STAMP_INPUTS)


def inputs_hash(game="sa"):
    """What decides about the converted code, as one number (pack_content.converter_id: STAMP_INPUTS without comments, line
    endings and the code that only starts the programs)."""
    _ = game
    return pack_content.converter_id(tc.ROOT)


def generated_files(root, ends=None):
    """One number for which files the generated code has and how long each is: a stamp belongs to the files it was written for.
    `ends`: the lengths as they would be with "lf" or "crlf" line endings (a copy through git on Windows has the other ones); None:
    as the files are."""
    def length(e):
        if not ends:
            return e.stat().st_size
        with open(e.path, "rb") as f:
            data = f.read()
        crlf = data.count(b"\r\n")
        return len(data) - crlf if ends == "lf" else len(data) + data.count(b"\n") - crlf

    h = hashlib.sha1()
    for part in ("ee", "vu1", "overlays"):
        try:
            with os.scandir(os.path.join(root, part)) as found:
                for name, size in sorted((e.name, length(e)) for e in found):
                    h.update(("%s/%s %d\n" % (part, name, size)).encode())
        except OSError:
            pass
    return h.hexdigest()


def read_stamp(root=GENERATED):
    try:
        with open(os.path.join(root, "recompile_stamp.json"), encoding="utf-8") as f:
            data = json.load(f)
        return data if isinstance(data, dict) else None
    except (OSError, ValueError):
        return None


def why_recompile(game="sa", root=None, source="game/sa", inputs=None, made_with=None, disc=None):
    """None when generated code came from this source's recompiler and config, else the reason. Another game (Bully) gives the folder its
    config is in, the hash of what its code depends on, and the newest fix in that code."""
    root = root or generated_root(game)
    if not os.path.isfile(os.path.join(root, "ee", "register_functions.cpp")):
        return "no generated code yet"
    if os.path.isfile(os.path.join(tc.ROOT, source, "vu1_uploads.txt")) and \
            not os.path.isfile(os.path.join(root, "vu1", "vu1_compiled.cpp")):
        return "no compiled VU1 microcode yet"
    stamp = read_stamp(root)
    if not stamp:
        return "the generated code has no stamp (made before stamps existed)"
    if stamp.get("game", "sa") != game:
        return "the generated code is %s's, not %s's" % (stamp.get("game", "sa"), game)
    if local_codepack.stamp_revision(stamp) < (pack_content.made_with() if made_with is None else made_with):
        return "this version has a fix in the converted code that this build lacks"
    if not local_codepack.converter_matches(root, stamp, inputs or inputs_hash(game), disc):
        return "the recompiler, its config or the function map changed (%s)" % source
    # as the files are, else with the other line endings (the files are read only then)
    if not any(stamp.get("files") == generated_files(root, ends) for ends in (None, "lf", "crlf")):
        return "the generated code is not the one its stamp was written for"
    return local_codepack.why_codepack_stale(root, game, stamp["inputs"], disc)


def write_stamp(game="sa", root=GENERATED):
    os.makedirs(root, exist_ok=True)
    info = {"inputs": inputs_hash(game), "files": generated_files(root), "source": tc.source_version(), "time": int(time.time()), "game": game,
            "revision": pack_content.made_with()}  # the fixes in this converted code (pack_content.REVISION)
    with open(os.path.join(root, "recompile_stamp.json"), "w", encoding="utf-8") as f:
        json.dump(info, f, indent=1)


def for_recompiler(path):
    """A path for ps2_recomp's config, relative to the build folder it runs in (cwd=tc.BUILD). The recompiler opens
    files with narrow (ANSI code page) paths on Windows: in a folder with non-English letters ("E:\\Spiele Über",
    "C:\\Users\\Jürgen") the UTF-8 path from the .toml became mojibake and the ELF "could not load" (2026-11-18). The
    path from the build folder to its files is plain ASCII; another drive (a build folder elsewhere) keeps it absolute."""
    try:
        path = os.path.relpath(path, tc.BUILD)
    except ValueError:
        pass
    return path.replace(os.sep, "/")


def toml_paths(config, input_path, output_path):
    """The config's input, output and Ghidra map paths, for a recompiler started in tc.BUILD (for_recompiler)."""
    config = re.sub(r'(?m)^output = .*$', lambda _: 'output = "%s"' % for_recompiler(output_path), config)
    config = re.sub(r'(?m)^input = .*$', lambda _: 'input = "%s"' % for_recompiler(input_path), config)
    # ghidra_output is relative to the repository (game/<game>/functions.csv)
    return re.sub(r'(?m)^ghidra_output = "([^"]+)"', lambda m: 'ghidra_output = "%s"' % for_recompiler(
        m.group(1) if os.path.isabs(m.group(1)) else os.path.join(tc.ROOT, m.group(1))), config)


def run_logged(cmd, log, what, cwd=tc.ROOT):
    code = tc.run_with_progress(cmd, log, "[recompile] " + what, cwd=cwd)
    if code != 0:
        print(tc.tail(log))
        tc.fail(f"{what} failed, {tc.describe_exit(code)} (full log: {tc.show(log)})",
                tc.exit_failure(code) or "recompiler_failed", log)


def recompile(iso, env=None, verbose=False, game="sa", out_dir=None):
    with local_codepack.codepack_lock(generated_root(game, out_dir), tc.BUILD):
        return _convert_sa_sources(iso, env, verbose, game, out_dir)


def _convert_sa_sources(iso, env=None, verbose=False, game="sa", out_dir=None):
    env = env or tc.build_env()
    if game != "sa":
        tc.fail("unknown game %s (only sa is supported)" % game)
    iso = tc.find_iso(iso)
    out_dir = generated_root(game, out_dir)
    identity = local_codepack.conversion_disc(out_dir, iso, game)
    os.makedirs(os.path.dirname(ELF), exist_ok=True)

    step("extracting %s from %s" % (ELF_NAME, os.path.basename(iso)), "disc")
    if subprocess.run(tc.PY + [tc.tool("sa_disc.py"), "extract", iso, ELF_NAME, ELF], cwd=tc.ROOT).returncode != 0:
        tc.fail("could not extract %s from %s" % (ELF_NAME, iso), "wrong_disc")

    # Always (re)build the recompiler: it compiles in the runtime's stub list (ps2_call_list.h), so a stale
    # binary silently ignores new stubs.
    tc.configure(env, defines=cmake_game_defines(tc.BUILD_DIR, game, out_dir))
    step("building the recompiler", "recompiler")
    if not tc.cmake_build(env, "ps2_recomp", "build_recomp.log", verbose):
        tc.fail("recompiler build failed", "recompiler_failed", os.path.join(tc.BUILD, "build_recomp.log"))
    if not tc.cmake_build(env, "ps2_analyzer", "build_analyzer.log", verbose):
        tc.fail("analyzer build failed", "recompiler_failed", os.path.join(tc.BUILD, "build_analyzer.log"))

    # Generate into a scratch dir, then copy only changed files so rebuilds stay incremental.
    step("translating MIPS to C++", "translate")
    fresh = os.path.join(tc.BUILD, "generated_fresh_sa")
    shutil.rmtree(fresh, ignore_errors=True)
    with open(os.path.join(tc.ROOT, "game", "sa", "sa.toml"), encoding="utf-8") as f:
        config = f.read()
    config = toml_paths(config, ELF, fresh)
    fresh_toml = os.path.join(tc.BUILD, "sa_fresh.toml")
    with open(fresh_toml, "w", encoding="utf-8") as f:
        f.write(config)
    log = os.path.join(tc.BUILD, "recomp_sa.log")
    run_logged([tc.RECOMP_EXE, for_recompiler(fresh_toml)], log, "recompiler", cwd=tc.BUILD)
    with open(log, encoding="utf-8", errors="replace") as f:
        for line in f:
            if "Warnings:" in line:
                print("  " + line.strip())
    default_tables = "ptrs,stream,cargen,img,objdat,carcols,darkel"
    if os.environ.get("SA_RENDERLISTS_WIDE", "1") != "0":
        default_tables += ",vislist,lodlist,invlist,scratchlod"
    if os.environ.get("SA_LOADEDVEH_WIDE", "1") != "0":
        default_tables += ",loadedveh"
    if os.environ.get("SA_CARGRP_WIDE", "1") != "0":
        default_tables += ",cargrp,cargrpcnt,pedgrp,pedgrpcnt"
    if os.environ.get("SA_CARMODS_WIDE", "1") != "0":
        default_tables += ",carmods"
    reloc_tables = os.environ.get("SA_RELOCATE_TABLES", default_tables)  # ptrs | ... | ptrs,stream,cargen,img,objdat,carcols,darkel,vislist,lodlist,invlist,scratchlod
    reloc = os.environ.get("SA_RELOCATE_IDS", "1") != "0"  # [sa] wide ids: relocate id tables in the generated code (0 = off)
    id_extra = max(0, int(os.environ.get("SA_ID_EXTRA", "5900"))) if reloc else 0
    txd_extra = max(0, int(os.environ.get("SA_TXD_EXTRA", "2390"))) if reloc else 0
    col_extra = max(0, int(os.environ.get("SA_COL_EXTRA", "145"))) if reloc else 0
    ipl_extra = max(0, int(os.environ.get("SA_IPL_EXTRA", "0"))) if reloc else 0
    shift_args = (
        (["--shift", str(id_extra)] if id_extra else [])
        + (["--shift-txd", str(txd_extra)] if txd_extra else [])
        + (["--shift-col", str(col_extra)] if col_extra else [])
        + (["--shift-ipl", str(ipl_extra)] if ipl_extra else [])
    )
    if reloc:
        step("relocating id tables (tools/relocate_tables.py; tables=%s, shifts=(%d,%d,%d,%d))" % (reloc_tables, id_extra, txd_extra, col_extra, ipl_extra))
        subprocess.run(tc.PY + [tc.tool("relocate_tables.py"), "apply", fresh, "--no-stamp", "--tables", reloc_tables] + shift_args, cwd=tc.ROOT, check=True)
    # Everything is made in scratch folders first and put in place at the end, only the files that differ: the compile after it is
    # for those alone, and a conversion that was stopped leaves the old code as it was.
    uploads = os.path.join(tc.ROOT, "game", "sa", "vu1_uploads.txt")
    fresh_vu1 = os.path.join(tc.BUILD, "generated_fresh_vu1")
    shutil.rmtree(fresh_vu1, ignore_errors=True)
    if os.path.isfile(uploads):
        step("compiling VU1 microcode", "vu1")
        os.makedirs(fresh_vu1)
        subprocess.run(tc.PY + [tc.tool("vu1_recomp.py"), ELF, os.path.join(fresh_vu1, "vu1_compiled.cpp"), uploads], cwd=tc.ROOT, check=True)

    step("compiling SA .NM overlays", "overlays")
    fresh_overlays = os.path.join(tc.BUILD, "generated_fresh_overlays")
    shutil.rmtree(fresh_overlays, ignore_errors=True)
    subprocess.run(tc.PY + [tc.tool("sa_overlays.py"), iso, fresh_overlays], cwd=tc.ROOT, check=True)
    if reloc:
        subprocess.run(tc.PY + [tc.tool("relocate_tables.py"), "apply", fresh_overlays, "--no-stamp", "--tables", reloc_tables] + shift_args, cwd=tc.ROOT, check=True)

    parts = {"ee": fresh, "vu1": fresh_vu1, "overlays": fresh_overlays}
    relocation_stamp = "relocate_tables.json"
    stamp_file = os.path.join(out_dir, relocation_stamp)
    with tempfile.TemporaryDirectory(dir=tc.BUILD) as metadata:
        if reloc:
            subprocess.run(tc.PY + [tc.tool("relocate_tables.py"), "stamp", metadata, "--tables", reloc_tables] + shift_args,
                           cwd=tc.ROOT, check=True)
        local_codepack.sync_parts(out_dir, parts, iso, identity)
        if reloc:
            shutil.copyfile(os.path.join(metadata, relocation_stamp), stamp_file)
        elif os.path.exists(stamp_file):
            os.remove(stamp_file)
    local_codepack.save_codepack(out_dir, game, inputs_hash(game), identity)
    write_stamp(game, out_dir)
    local_codepack.finish_publish(out_dir)
    step("done: " + out_dir)
    return out_dir


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("iso", nargs="?", help="your San Andreas (USA v1.03) disc image")
    ap.add_argument("-v", "--verbose", action="store_true", help="show all build output")
    ap.add_argument("--game", default="sa", choices=("sa",), help="sa (the supported game)")
    ap.add_argument("--out", help="output folder for generated code (default: generated-sa/ if present, else generated/)")
    ap.add_argument("--check", action="store_true", help="only say whether the generated code is current (exit 0) or not (1)")
    a = ap.parse_args()
    if a.check:
        why = why_recompile(a.game, generated_root(a.game, a.out), disc=tc.requested_iso(a.iso))
        print("[recompile] " + ("needed: " + why if why else "generated code is current"))
        sys.exit(1 if why else 0)
    tc.fix_future_files()  # as build.py: else Ninja re-runs CMake until it gives up
    recompile(a.iso, verbose=a.verbose, game=a.game, out_dir=a.out)


if __name__ == "__main__":
    main()
