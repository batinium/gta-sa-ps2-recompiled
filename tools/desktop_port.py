"""Build a private desktop adapter. Run through tools/build.py --game ID."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import games
import slots
import freshness


def desktop_inputs(folder, prepare=None):
    """Use the same conversion and native inputs for builds and strict live checks."""
    root = folder.parents[1]
    name = folder.name
    source = folder.relative_to(root).as_posix()
    inputs = [f"{source}/{path}" for path in ("vu1_uploads.txt", name + ".toml", "tools/build.py")]
    if prepare:
        inputs.append(f"{source}/{Path(sys.modules[prepare.__module__].__file__).name}")
    inputs += ["tools/desktop_port.py", "tools/port_discovery.py", "tools/vif_uploads.py", "tools/sa_disc.py",
               "tools/elfio.py", "tools/find_functions.py", "tools/vu1_recomp.py",
               "third_party/PS2Recomp/ps2xRecomp", "third_party/PS2Recomp/ps2xRuntime/include",
               "tools/recompile.py", "tools/sync_generated.py", f"tools/games/{name}.json"]
    native = ["tools/new_game.py", source, "CMakeLists.txt", "src", "third_party", "tools/toolchain.py"] + inputs
    return inputs, native


def build_desktop_port(script, prepare=None):
    """The adapter may supply a revision-specific mapper instead of the generic function finder."""
    folder = Path(script).resolve().parents[1]
    root = folder.parents[1]
    name = folder.name
    profile = games.load(name, str(root))
    from new_game import validate_adapter
    validate_adapter(profile)
    disc = profile["desktop"]["disc"]
    output = root / "build" / name
    tc = games.load_toolchain(str(folder / "tools"), str(output))
    import recompile
    import sync_generated

    source = folder.relative_to(root).as_posix()
    inputs, native = desktop_inputs(folder, prepare)
    parser = argparse.ArgumentParser(description=profile["product"])
    parser.add_argument("--recompile", metavar="ISO")
    parser.add_argument("--converter-only", action="store_true")
    parser.add_argument("--opt", choices=("none", "lto"),
                        help="Link-time optimization, retained in this build folder. New builds default to none.")
    args = parser.parse_args()
    slots.acquire("build")
    output.mkdir(parents=True, exist_ok=True)
    env = tc.build_env()
    lto = {"none": "OFF", "lto": "THIN"}.get(args.opt) or tc.cached_value(tc.BUILD_DIR, "PS2X_LTO") or "OFF"
    defines = {"SA_GAME": name, "SA_GENERATED_DIR": (output / "ee").as_posix(), "PS2X_LTO": lto}
    conversion = freshness.tree_hash(str(root), inputs)
    if args.recompile or args.converter_only:
        tc.configure(env, defines=defines)
        if not tc.cmake_build(env, "ps2_recomp", "converter.log"):
            sys.exit(1)
        if args.converter_only:
            return
        if prepare:
            prepare(args.recompile, str(output))
        else:
            from port_discovery import prepare_map
            prepare_map(args.recompile, output, profile["desktop"])
        with tempfile.TemporaryDirectory(dir=output) as stage, tempfile.TemporaryDirectory(dir=output) as vu_dir:
            config = recompile.toml_paths((folder / (name + ".toml")).read_text(), str(output / disc["elf"]), stage)
            # The map lives beside the config in the ignored build folder.
            config = config.replace(recompile.for_recompiler(str(root / "functions.csv")), "functions.csv")
            (output / (name + ".toml")).write_text(config)
            recompile.run_logged([tc.RECOMP_EXE, name + ".toml"], str(output / "translate.log"), name, cwd=str(output))
            if not (Path(stage) / "register_functions.cpp").is_file():
                sys.exit("No guest registration unit produced")
            vu = Path(vu_dir)
            subprocess.run([sys.executable, root / "tools/vu1_recomp.py", output / disc["elf"],
                            vu / "vu1_compiled.cpp", folder / "vu1_uploads.txt"], cwd=root, check=True)
            if not (vu / "vu1_compiled.cpp").is_file():
                sys.exit("No VU registration unit produced")
            if conversion != freshness.tree_hash(str(root), inputs):
                sys.exit("Converter inputs changed. Run conversion again.")
            (output / "recompile_stamp.json").unlink(missing_ok=True)
            sync_generated.main(vu, output / "vu1")
            sync_generated.main(stage, str(output / "ee"))
            stamp = {"inputs": conversion, "game": name, "revision": 0, "files": recompile.generated_files(output)}
            (output / "recompile_stamp.json").write_text(json.dumps(stamp, indent=2))
    reason = recompile.why_recompile(name, str(output), source=source, inputs=conversion, made_with=0)
    if reason:
        parser.error(reason + ". Use --recompile ISO")
    before = freshness.tree_hash(str(root), native)
    tc.configure(env, force=bool(args.recompile), defines=defines)
    if not tc.cmake_build(env, "ps2EntryRunner", "build.log"):
        sys.exit(1)
    if before != freshness.tree_hash(str(root), native):
        sys.exit("Inputs changed during build. Run the incremental build before testing.")
    freshness.record_stamp(str(output / "build_info.json"), name, str(root), inputs_hash=before)
