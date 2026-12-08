#!/usr/bin/env python3
"""[sa] Recompile GTA: San Andreas's 8 Metrowerks 'MWo3' .NM code overlays into C++.

Called by tools/recompile.py --game sa (or directly):
    python3 tools/sa_overlays.py <SA iso> <out_dir/overlays>
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_config  # noqa: E402
import toolchain as tc  # noqa: E402
import tomlread  # noqa: E402
from sa_disc import IsoImage  # noqa: E402

OVERLAYS = [
    ("mpeg", "MPEG.NM", 1),
    ("credits", "CREDITS.NM", 2),
    ("init", "INIT.NM", 3),
    ("clothes", "CLOTHES.NM", 4),
    ("jpeg", "JPEG.NM", 5),
    ("fileload", "FILELOAD.NM", 6),
    ("mc", "MC.NM", 7),
    ("cutscene", "CUTSCENE.NM", 8),
]

# [sa] Library functions of the overlays that run as runtime stubs, by address (names as the SDK spells them). These
# came from the analyzer's SDK symbol table until it left the repository (commit 093790b5, docs/ANALYZER_SYMBOLS.md):
# since then mpeg.nm compiled its own libmpeg / IPU code, which needs an IPU the runtime does not emulate, and every
# boot movie stalled with no picture for ever (MOVIEHANG). The list is the one
# the analyzer gave for this disc (build of 2026-11-29); stubs the analyzer finds are added to it. SA_OVERLAY_PINNED_STUBS=0:
# only the analyzer's.
PINNED_STUBS = {
    "mpeg": [
        "sceGifPkCloseGifTag@0x0088DB30",
        "sceGifPkAddGsAD@0x0088DBD8",
        "sceSdRemoteInit@0x0088DC00",
        "sceSdRemote@0x0088DD58",
        "sceIpuStopDMA@0x0088E1D0",
        "sceIpuRestartDMA@0x0088E2B8",
        "sceIpuSync@0x0088E408",
        "sceIpuInit@0x0088E4E8",
        "sceMpegCreate@0x008935B8",
        "sceMpegInit@0x00894160",
        "sceMpegAddBs@0x00894218",
        "sceMpegGetPicture@0x00894258",
        "sceMpegReset@0x008942F8",
        "sceMpegGetDecodeMode@0x008943B0",
        "sceMpegAddCallback@0x008943D0",
        "sceMpegClearRefBuff@0x00894588",
        "_sceMpegFlush@0x00895228",
        "sceMpegDemuxPssRing@0x00898450",
        "sceMpegAddStrCallback@0x00898850",
    ],
}


def overlay_stubs(stem, found):
    """The stubs of one overlay: the pinned ones (PINNED_STUBS), then those the analyzer `found` at other addresses."""
    pinned = PINNED_STUBS.get(stem, []) if os.environ.get("SA_OVERLAY_PINNED_STUBS", "1") != "0" else []
    addrs = {s.partition("@")[2].lower() for s in pinned}
    return pinned + [s for s in found if s.partition("@")[2].lower() not in addrs]


def make_overlay_elf(raw, elf_path):
    magic, oid, base, tsz, dsz, bsz, c0, c1 = struct.unpack_from("<8I", raw, 0)
    if magic != 0x336F574D:
        raise ValueError("bad MWo3 magic 0x%08x in %s" % (magic, elf_path))
    text_va = base + 0x40
    data_va = text_va + tsz
    data_end = data_va + dsz
    text = raw[0x40:0x40 + tsz]
    data = raw[0x40 + tsz:0x40 + tsz + dsz]

    # Static ctor thunks in some .nm overlays (clothes.nm, cutscene.nm) sit inside the
    # data blob immediately before [c0, c1); mark [ctor_lo, c0) executable so both
    # find_functions and ps2_recomp discover and recompile them.
    ctor_lo = None
    if c1 > c0 and data_va <= c0 and c1 <= data_end:
        ptrs = struct.unpack_from("<%dI" % ((c1 - c0) // 4), data, c0 - data_va)
        in_data = [p for p in ptrs if data_va <= p < c0 and (p & 3) == 0]
        if in_data:
            ctor_lo = min(in_data)

    off_text = 0x100
    off_data = off_text + tsz
    shstr = b"\x00.shstrtab\x00.text\x00.data\x00.ctors.text\x00.ctors\x00"
    off_shstr = off_data + dsz
    off_shdr = (off_shstr + len(shstr) + 3) & ~3

    def sh_name_off(name):
        return shstr.index(b"\x00" + name.encode("ascii") + b"\x00") + 1

    secs = [
        (0, 0, 0, 0, 0, 0, 1, 0),
        (sh_name_off(".shstrtab"), 3, 0, 0, off_shstr, len(shstr), 1, 0),
        (sh_name_off(".text"), 1, 6, text_va, off_text, tsz, 16, 0),
    ]
    if ctor_lo is None:
        secs.append((sh_name_off(".data"), 1, 3, data_va, off_data, dsz, 16, 0))
    else:
        secs.append((sh_name_off(".data"), 1, 3, data_va, off_data, ctor_lo - data_va, 16, 0))
        secs.append((sh_name_off(".ctors.text"), 1, 6, ctor_lo, off_data + (ctor_lo - data_va), c0 - ctor_lo, 4, 0))
        secs.append((sh_name_off(".ctors"), 1, 3, c0, off_data + (c0 - data_va), data_end - c0, 4, 0))

    ehdr = struct.pack(
        "<16sHHIIIIIHHHHHH",
        b"\x7fELF\x01\x01\x01" + b"\x00" * 9,
        2, 8, 1, text_va, 52, off_shdr, 0x20924000, 52, 32, 1, 40, len(secs), 1,
    )
    phdr = struct.pack("<8I", 1, off_text, text_va, text_va, tsz + dsz, tsz + dsz + bsz, 7, 16)
    shdrs = b"".join(struct.pack("<10I", n, ty, fl, ad, of, sz, 0, 0, al, es) for n, ty, fl, ad, of, sz, al, es in secs)
    buf = bytearray(off_shdr + len(shdrs))
    buf[0:52] = ehdr
    buf[52:84] = phdr
    buf[off_text:off_text + tsz] = text
    buf[off_data:off_data + dsz] = data
    buf[off_shstr:off_shstr + len(shstr)] = shstr
    buf[off_shdr:off_shdr + len(shdrs)] = shdrs
    with open(elf_path, "wb") as f:
        f.write(buf)
    return oid, base, tsz, dsz, bsz, c0, c1, ctor_lo


def transform_overlay_cpp(stem, out_dir, dest_cpp):
    funcs_h = open(os.path.join(out_dir, "ps2_recompiled_functions.h"), encoding="utf-8").read()
    stubs_h = open(os.path.join(out_dir, "ps2_recompiled_stubs.h"), encoding="utf-8").read()
    funcs_cpp = open(os.path.join(out_dir, "ps2_recompiled_functions.cpp"), encoding="utf-8").read()
    reg_cpp = open(os.path.join(out_dir, "register_functions.cpp"), encoding="utf-8").read()
    # a large registration is split into register_functions_partNN.cpp (the entries are in the parts)
    for part in sorted(f for f in os.listdir(out_dir) if re.fullmatch(r"register_functions_part\d+\.cpp", f)):
        reg_cpp += open(os.path.join(out_dir, part), encoding="utf-8").read()

    # Strip header guard & top includes from ps2_recompiled_functions.h / stubs.h
    def strip_preamble(text):
        lines = []
        for line in text.splitlines():
            s = line.strip()
            if s.startswith(("#pragma once", "#ifndef ", "#define PS2_RECOMPILED", "#include ", "#endif")) \
                    or s in ("struct R5900Context;", "class PS2Runtime;"):
                continue
            lines.append(line)
        return "\n".join(lines)

    body_lines = []
    skip_ifdef_debug = False
    for line in funcs_cpp.splitlines():
        s = line.strip()
        if s.startswith("#include "):
            continue
        if s == "#ifdef _DEBUG":
            skip_ifdef_debug = True
            continue
        if skip_ifdef_debug:
            if s == "#endif":
                skip_ifdef_debug = False
            continue
        body_lines.append(line)

    base_m = re.search(r"g_ps2RecompiledFunctionTableBase\s*=\s*(0x[0-9a-fA-F]+u?)", reg_cpp)
    end_m = re.search(r"g_ps2RecompiledFunctionTableEnd\s*=\s*(0x[0-9a-fA-F]+u?)", reg_cpp)
    cnt_m = re.search(r"g_ps2RecompiledFunctionTableSlotCount\s*=\s*(\d+u?)", reg_cpp)
    base_lit, end_lit, cnt_lit = base_m.group(1), end_m.group(1), cnt_m.group(1)

    assigns = []
    for m in re.finditer(r"g_ps2RecompiledFunctionTable\[(\d+)\]\s*=\s*(\w+);", reg_cpp):
        assigns.append("            t[%s] = &%s;" % (m.group(1), m.group(2)))

    out = [
        "// Generated by tools/sa_overlays.py - do not edit.",
        "#include <stdexcept>",
        '#include "ps2_runtime_macros.h"',
        '#include "ps2_runtime.h"',
        '#include "ps2_syscalls.h"',
        '#include "ps2_stubs.h"',
        "",
        "namespace sa_ovl_%s {" % stem,
        strip_preamble(stubs_h),
        strip_preamble(funcs_h),
        "\n".join(body_lines),
        "",
        "constexpr uint32_t kBase = %s;" % base_lit,
        "constexpr uint32_t kEnd = %s;" % end_lit,
        "constexpr uint32_t kSlotCount = %s;" % cnt_lit,
        "",
        "const PS2Runtime::RecompiledFunction *table() {",
        "    static const auto t = [] {",
        "        std::array<PS2Runtime::RecompiledFunction, kSlotCount> t{};",
    ]
    out.extend(assigns)
    out.extend([
        "        return t;",
        "    }();",
        "    return t.data();",
        "}",
        "",
        "PS2Runtime::RecompiledFunction lookup(uint32_t address) {",
        "    if ((address & 3u) != 0u || address < kBase || address >= kEnd)",
        "        return nullptr;",
        "    const uint32_t slot = (address - kBase) >> 2;",
        "    return slot < kSlotCount ? table()[slot] : nullptr;",
        "}",
        "} // namespace sa_ovl_%s" % stem,
        "",
        "PS2Runtime::RecompiledFunction saOverlayLookup_%s(uint32_t address) {" % stem,
        "    return sa_ovl_%s::lookup(address);" % stem,
        "}",
        "",
    ])
    with open(dest_cpp, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out))


def write_registry(dest_dir):
    lines = [
        "// Generated by tools/sa_overlays.py - do not edit.",
        '#include "runtime/ps2_overlay_table.h"',
        "",
        "#include <atomic>",
        "#include <cctype>",
        "#include <cstdio>",
        "#include <cstring>",
        "",
    ]
    for stem, _, _ in OVERLAYS:
        lines.append("PS2Runtime::RecompiledFunction saOverlayLookup_%s(uint32_t address);" % stem)
    lines.extend([
        "",
        "namespace {",
        "    std::atomic<int> g_activeId{0};",
        "",
        "    PS2Runtime::RecompiledFunction lookup(uint32_t address) {",
        "        switch (g_activeId.load(std::memory_order_acquire)) {",
    ])
    for stem, _, oid in OVERLAYS:
        lines.append("        case %d: return saOverlayLookup_%s(address);" % (oid, stem))
    lines.extend([
        "        default: return nullptr;",
        "        }",
        "    }",
        "} // namespace",
        "",
        "namespace sa_overlays {",
        "    void install() {",
        "        ps2_overlay::setLookup(&lookup);",
        "    }",
        "",
        "    void setActiveId(int id) {",
        "        g_activeId.store(id, std::memory_order_release);",
        "    }",
        "",
        "    bool setActiveByName(const char *name) {",
        "        if (!name)",
        "            return false;",
        "        char lower[64] = {};",
        "        for (size_t i = 0; i + 1 < sizeof(lower) && name[i]; ++i)",
        "            lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));",
    ])
    for stem, nm, oid in OVERLAYS:
        lines.append('        if (std::strstr(lower, "%s")) { setActiveId(%d); return true; }' % (nm.lower(), oid))
    lines.extend([
        '        std::fprintf(stderr, "[sa-overlay] unknown overlay %s\\n", name);',
        "        return false;",
        "    }",
        "} // namespace sa_overlays",
        "",
    ])
    with open(os.path.join(dest_dir, "sa_overlay_registry.cpp"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))


def build_overlays(iso_path, out_dir, recomp_exe=None, analyzer_exe=None):
    recomp_exe = recomp_exe or tc.RECOMP_EXE
    analyzer_exe = analyzer_exe or tc.exe(os.path.join(tc.BUILD_DIR, "third_party", "PS2Recomp", "ps2xAnalyzer", "ps2_analyzer"))
    work = os.path.join(tc.BUILD, "overlays_recomp")
    os.makedirs(work, exist_ok=True)
    os.makedirs(out_dir, exist_ok=True)

    img = IsoImage(iso_path)
    todo = make_config.todo_handlers()

    for stem, nm_name, expected_id in OVERLAYS:
        rec = img.find(nm_name)
        if not rec:
            raise RuntimeError("%s not found in %s" % (nm_name, iso_path))
        raw = img.read_file(rec)
        elf_path = os.path.join(work, f"{stem}.elf")
        oid, base, tsz, dsz, _, c0, c1, ctor_lo = make_overlay_elf(raw, elf_path)
        assert oid == expected_id, f"{nm_name} id {oid} != {expected_id}"

        csv_path = os.path.join(work, f"{stem}_funcs.csv")
        cmd = tc.PY + [tc.tool("find_functions.py"), elf_path, csv_path]
        if ctor_lo is not None:
            text_va = base + 0x40
            data_va = text_va + tsz
            cmd += [
                "--code", f"0x{text_va:x}:0x{data_va:x}",
                "--code", f"0x{ctor_lo:x}:0x{c0:x}",
                "--data", f"0x{data_va:x}:0x{ctor_lo:x}",
                "--data", f"0x{c0:x}:0x{data_va + dsz:x}",
            ]
        if c1 > c0:
            cmd += ["--seeds", f"0x{c0:x}:0x{c1:x}"]
        subprocess.run(cmd, cwd=tc.ROOT, check=True)

        analyzer_toml = os.path.join(work, f"{stem}_analyzer.toml")
        # the native tools get names relative to the work folder (plain ASCII): on Windows they open files with narrow
        # (ANSI code page) paths, and a data home under C:\\Users\\Jürgen would not load (recompile.for_recompiler)
        subprocess.run([analyzer_exe, os.path.basename(elf_path), os.path.basename(analyzer_toml)], cwd=work, check=True,
                       stdout=subprocess.DEVNULL)

        a = tomlread.load(analyzer_toml)
        stubs = [s for s in overlay_stubs(stem, a["general"].get("stubs", []))
                 if s.partition("@")[0] not in todo and s.partition("@")[0].lstrip("_") not in todo]
        entry_points = a["general"].get("entry_points", [])

        gen_tmp = os.path.join(work, f"{stem}_out")
        shutil.rmtree(gen_tmp, ignore_errors=True)
        recomp_toml = os.path.join(work, f"{stem}_recomp.toml")
        lines = [
            "[general]",
            f'input = "{os.path.basename(elf_path)}"',
            f'output = "{os.path.basename(gen_tmp)}"',
            f'ghidra_output = "{os.path.basename(csv_path)}"',
            "single_file_output = true",
            "output_worker_threads = 1",
            "patch_syscalls = false",
            "patch_cop0 = true",
            "patch_cache = true",
            "stubs = [",
        ] + [f'  "{s}",' for s in stubs] + ["]", "entry_points = ["] + [f'  "{e}",' for e in entry_points] + ["]", "skip = []"]
        with open(recomp_toml, "w", encoding="utf-8") as f:
            f.write("\n".join(lines))

        subprocess.run([recomp_exe, os.path.basename(recomp_toml)], cwd=work, check=True, stdout=subprocess.DEVNULL)
        transform_overlay_cpp(stem, gen_tmp, os.path.join(out_dir, f"ovl_{stem}.cpp"))
        print(f"[sa-overlay] {nm_name} (id {oid}): {len(stubs)} stubs -> ovl_{stem}.cpp")

    write_registry(out_dir)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("iso")
    ap.add_argument("out_dir")
    a = ap.parse_args()
    build_overlays(a.iso, a.out_dir)
