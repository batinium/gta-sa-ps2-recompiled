"""Disc and guest code discovery for private desktop profiles. Never installs inferred hooks."""
import contextlib
import hashlib
import io
from pathlib import Path
import re
import struct
import tempfile

import find_functions
import match_functions
import sa_disc
from vif_uploads import uploads


def read_boot(path):
    image = sa_disc.IsoImage(str(path))
    try:
        cnf = image.find("SYSTEM.CNF")
        if not cnf or cnf["dir"] or cnf["size"] > 65536:
            raise ValueError("Expected a PS2 SYSTEM.CNF")
        text = image.read_file(cnf).decode("ascii", "replace")
        boot = re.search(r"(?im)^\s*BOOT2\s*=\s*cdrom0:[\\/]*([a-z0-9_][a-z0-9_.-]{0,63})(?=;|\s|$)", text)
        if not boot or boot[1].endswith("."):
            raise ValueError("Expected a root-level PS2 BOOT2 executable")
        name = boot[1].upper()
        entry = image.find(name)
        if not entry or entry["dir"] or not 52 <= entry["size"] <= 64 << 20:
            raise ValueError("Missing or oversized boot ELF")
        data = image.read_file(entry)
        if len(data) != entry["size"]:
            raise ValueError("Truncated boot ELF")
        return {"elf": name, "sha1": hashlib.sha1(data).hexdigest()}, data
    finally:
        image.f.close()


def identify(data):
    if len(data) < 52 or data[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<H", data, 18)[0] != 8:
        raise ValueError("Expected a little-endian 32-bit MIPS ELF")
    entry, ph, sh = struct.unpack_from("<III", data, 24)
    stride, np, ss, ns, names = struct.unpack_from("<5H", data, 42)
    if not np or stride != 32 or ph + stride * np > len(data):
        raise ValueError("Invalid program table")
    if ns and (ss != 40 or sh + ss * ns > len(data) or names >= ns):
        raise ValueError("Invalid section table")
    segments = find_functions.load_segments(data)
    executable = []
    for i in range(np):
        kind, off, addr, _, size, mem, flags, _ = struct.unpack_from("<8I", data, ph + i * stride)
        if kind != 1 or not size:
            continue
        if size > mem or off + size > len(data) or addr + mem > 1 << 32:
            raise ValueError("Invalid load segment")
        if flags & 1:
            executable.append([addr, addr + size - size % 4])
    if entry % 4 or not any(lo <= entry < hi for lo, hi in executable):
        raise ValueError("ELF entry is outside executable segments")
    text = find_functions.sections(data).get(".text")
    code = [[text["addr"], text["addr"] + text["size"]]] if text else []
    if not any(lo <= entry < hi for lo, hi in code):
        code = []
    hints = {}
    for engine, markers in {"RenderWare": (b"//RenderWare/", b"RwEngineOpen", b"RwCamera"),
                            "Gamebryo/NetImmerse": (b"NetImmerse File Format", b"Gamebryo File Format", b"NiTriShape"),
                            "Unreal": (b"Unreal Engine", b"UnrealEd", b"Core.Object")}.items():
        found = [m.decode() for m in markers if m in data]
        if found:
            hints[engine] = found
    groups = []
    for seg in segments:
        block = data[seg["off"]:seg["off"] + seg["size"]]
        for group in uploads(block, seg["addr"]):
            if all(a + n * 8 <= seg["addr"] + len(block) and v + n * 8 <= 16384 for a, v, n in group):
                groups.append(group)
    return {"entry": entry, "engine_hints": hints, "executable": executable, "code": code, "uploads": groups}


def discover_functions(elf, code, data_ranges=(), seeds=()):
    data = Path(elf).read_bytes()
    info = identify(data)
    if not code:
        raise ValueError("Review the executable ranges and supply --code START:END before conversion")
    for i, (lo, hi) in enumerate(sorted(code)):
        if (lo % 4 or hi % 4 or lo >= hi or (i and lo < sorted(code)[i-1][1]) or
                not any(start <= lo < hi <= end for start, end in info["executable"])):
            raise ValueError("Code ranges must be aligned, non-overlapping and executable")
    if not any(lo <= info["entry"] < hi for lo, hi in code):
        raise ValueError("Code must include the entry point")
    functions = find_functions.find(elf, code, data_ranges, seeds)
    if not functions:
        raise ValueError("Empty function map")
    return functions


def prepare_map(iso, folder, profile):
    disc, data = read_boot(iso)
    if disc != profile["disc"]:
        raise ValueError("Disc revision differs from this adapter")
    elf = folder / disc["elf"]
    elf.write_bytes(data)
    functions = discover_functions(elf, profile["code"], profile.get("data"), profile.get("seeds"))
    find_functions.write(functions, folder / "functions.csv")


def match_library(data, code, reference, data_ranges=(), seeds=()):
    """Return evidence from the existing relocation-masked, call-graph-aware matcher."""
    with tempfile.TemporaryDirectory() as temp:
        elf, table = Path(temp) / "input.elf", Path(temp) / "map.csv"
        elf.write_bytes(data)
        functions = discover_functions(elf, code, data_ranges, seeds)
        if not reference:
            return len(functions), []
        with contextlib.redirect_stdout(io.StringIO()):
            find_functions.write(functions, table)
            known = match_functions.load(match_functions.Image(reference[0]), reference[1])
            new = match_functions.load(match_functions.Image(elf), table)
            pairs, how = match_functions.pair_functions(known, new)
        return len(functions), [{"name": known[a][2], "reference": a, "target": b, "basis": how[a]}
                                for a, b in sorted(pairs.items())]


def captured_programs(data, groups, folder):
    """Match native runner dumps by all uploaded bytes, allowing unrelated VU memory outside the upload."""
    segments = find_functions.load_segments(data)
    images = []
    for group in groups:
        parts = [(v, find_functions.read_range(data, segments, a, a + n * 8)) for a, v, n in group]
        images.append((group[0][0], parts))
    result = {}
    for path in sorted(Path(folder).glob("vu1_*_code.bin")):
        if path.stat().st_size != 16384:
            raise ValueError("Expected a 16 KiB VU1 image")
        resident = path.read_bytes()
        result[path.name] = [base for base, parts in images if all(resident[v:v+len(code)] == code for v, code in parts)]
    if not result:
        raise ValueError("No captured VU1 code images")
    return result
