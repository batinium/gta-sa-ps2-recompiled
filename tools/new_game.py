#!/usr/bin/env python3
"""Create a private desktop adapter from a local PS2 disc. No game data is copied into source."""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import games
import port_discovery as discovery
from find_functions import parse_range

ROOT = Path(__file__).resolve().parents[1]
FEATURES = ("settings", "trainer", "keyboard", "prompts", "widescreen", "timing",
            "native_geometry", "vu_verification", "saves", "launcher")
STATES = {"enabled", "experimental", "partial", "unavailable"}
RESERVED = {"sa", "lcs", "vcs", "all", "core", "tools", "default", "game", "con", "aux", "prn", "nul"}


def validate_adapter(profile):
    meta = profile["desktop"]
    features = meta["features"]
    if set(features) != set(FEATURES) or any(value not in STATES for value in features.values()):
        raise ValueError("Declare one implementation state for every desktop feature")
    if not 1024 <= meta["control_port"] <= 65535:
        raise ValueError("Use an unprivileged control port")
    if not re.fullmatch(r"[A-Z0-9_][A-Z0-9_.-]{0,63}", meta["disc"]["elf"]) or not re.fullmatch(
            r"[0-9a-f]{40}", meta["disc"]["sha1"]):
        raise ValueError("Invalid disc identity")
    if profile.get("recomplauncher") and features["launcher"] == "unavailable":
        raise ValueError("An unsupported launcher cannot be enabled")


def adapter_files(key, title, port, disc, analysis, report):
    base = "games/" + key
    features = dict.fromkeys(FEATURES, "unavailable")
    features.update(settings="enabled", trainer="partial", keyboard="enabled", saves="experimental")
    meta = {"disc": disc, "control_port": port, "features": features, **analysis}
    profile = dict(id=key, name=title, product=title + " local prototype", repository="",
                   version_file=base+"/VERSION.txt", tools=base+"/tools", disc_title=title,
                   build_folder=dict(program=key, name=key+"-build", variable=key.upper()+"_BUILD_DIR",
                                     pointer="."+key+"-build-dir", settings="launcher.ini"),
                   data_folder=dict(name=key+"Recomp", variable=key.upper()+"_DATA_DIR"),
                   launcher="", launcher_command=[base+"/tools/build.py", "--help"], recomplauncher=False,
                   longest_folder=130, packages={}, phone={}, data_home=False, mods=False,
                   checks=dict(platform_dirs=[base], privacy_sources=[base+"/main.cpp"]),
                   privacy=base+"/README.md", desktop=meta)
    validate_adapter(profile)
    values = dict(id=key, title=json.dumps(title, ensure_ascii=False), env=key.upper(), port=str(port), **disc)
    template = (ROOT/"tools/port_templates/desktop.cpp.in").read_text()
    main = re.sub(r"@([a-z0-9]+)@", lambda m: values[m[1]], template)
    config = f'''[general]
input = "{disc['elf']}"
output = "ee"
ghidra_output = "functions.csv"
single_file_output = false
output_worker_threads = 2
register_split = 0
patch_syscalls = false
patch_cop0 = true
patch_cache = true
stubs = []
'''
    desc = f"""# {title}

Private desktop adapter for {disc['elf']}. Only local files are read. No network service is configured.
Keep the disc, extracted executable, generated code, saves and capture files out of version control.

Review the code boundaries and SDK functions first. The map and engine markers are candidates.
Use `python3 tools/build.py --game {key} --recompile PATH_TO_DISC --opt lto` after review.
Set `{key.upper()}_DATA_DIR` to an isolated directory and `{key.upper()}_ISO` to your disc.
F2 provides shared settings. F5 exposes host tools. Add game actions only after verifying their hooks.
Launcher inclusion is off until separately validated. The feature flags describe wiring, not test results.

## Verification

Record the build, scene, platform, result and evidence for each check.
"""
    desc += "".join(f"\n- [ ] {feature} ({state})" for feature, state in features.items())
    desc += "\n- [ ] Boot, loading and controllable gameplay\n- [ ] Original, 60, 120 and uncapped movement, collisions and audio\n- [ ] 4:3, 16:9 and ultrawide framing, HUD and movies\n- [ ] Save, quit and reload on an isolated card\n"
    files = {"main.cpp": main, "VERSION.txt": "0.0.0\n", "README.md": desc, key+".toml": config,
             "tools/build.py": '''from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
from desktop_port import build_desktop_port

if __name__ == "__main__":
    build_desktop_port(__file__)
''',
             "game.cmake": '''set(PORT_MAIN "${CMAKE_CURRENT_LIST_DIR}/main.cpp")
include("${CMAKE_SOURCE_DIR}/src/core/desktop.cmake")
'''}
    lines = ["# Inline VIF MPG candidates. Review before enabling whole-program or native paths."]
    for group in report["uploads"]:
        lines.extend("%08x %04x %d" % tuple(row) for row in group)
    files["vu1_uploads.txt"] = "\n".join(lines)+"\n"
    return files, profile


def create_adapter(root, files, profile):
    key = profile["id"]
    if (not re.fullmatch(r"[a-z][a-z0-9_]{1,30}", key) or key in RESERVED or
            re.fullmatch(r"(com|lpt)[0-9]", key)):
        raise ValueError("Invalid or reserved game id")
    folder = root/"games"/key
    manifest = root/"tools/games"/(key+".json")
    if manifest.exists() or manifest.is_symlink() or folder.exists() or folder.is_symlink():
        raise ValueError("Refusing to replace an existing profile")
    for other in games.ids(str(root)):
        desc = games.load(other, str(root))
        if desc.get("desktop", {}).get("control_port") == profile["desktop"]["control_port"]:
            raise ValueError("Control port already in use by "+other)
    folder.mkdir()
    try:
        for rel, text in files.items():
            path = folder/rel
            path.parent.mkdir(exist_ok=True, parents=True)
            path.write_text(text, encoding="utf-8")
        with manifest.open("x", encoding="utf-8") as out:
            json.dump(profile, out, indent=2, ensure_ascii=False)
            out.write("\n")
    except BaseException:
        shutil.rmtree(folder)
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--id", required=True)
    parser.add_argument("--iso", required=True, type=Path)
    parser.add_argument("--title")
    parser.add_argument("--control-port", type=int, help="Default is the first free desktop profile port from 47700")
    parser.add_argument("--inspect", action="store_true", help="Print the discovery report without changing source")
    parser.add_argument("--code", type=parse_range, action="append", help="Reviewed executable range START:END in hex")
    parser.add_argument("--data", type=parse_range, action="append", default=[])
    parser.add_argument("--seeds", type=parse_range, action="append", default=[])
    parser.add_argument("--reference", nargs=2, type=Path, metavar=("ELF", "CSV"))
    parser.add_argument("--vu-dumps", type=Path)
    args = parser.parse_args()
    try:
        disc, data = discovery.read_boot(args.iso)
        report = discovery.identify(data)
        report["disc"] = disc
        analysis = dict(code=args.code or report["code"], data=args.data, seeds=args.seeds)
        if analysis["code"]:
            report["functions"], report["matches"] = discovery.match_library(
                data, analysis["code"], args.reference, args.data, args.seeds)
        else:
            report["review"] = "No named text section. Supply reviewed --code ranges to enable conversion."
        if args.vu_dumps:
            report["captures"] = discovery.captured_programs(data, report["uploads"], args.vu_dumps)
        if args.inspect:
            print(json.dumps(dict(report, **analysis), indent=2))
            return
        title = args.title or args.id.replace("_", " ").title()
        if not title.strip() or not title.isprintable():
            raise ValueError("Use a printable game title")
        occupied = {games.load(key).get("desktop", {}).get("control_port") for key in games.ids()}
        port = args.control_port
        if port is None:
            port = next((n for n in range(47700, 65536) if n not in occupied), 0)
        files, profile = adapter_files(args.id, title, port, disc, analysis, report)
        create_adapter(ROOT, files, profile)
        print("Created private profile", args.id, disc["elf"], report["engine_hints"])
        if "review" in report:
            print(report["review"], "Fill desktop.code in the profile before conversion.")
    except (OSError, ValueError, IndexError, KeyError, struct.error) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
