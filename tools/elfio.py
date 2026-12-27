#!/usr/bin/env python3
"""ELF32 little-endian readers for the game's ELF (SLUS_209.46, MIPS): the loadable segments and the section headers.
ONE copy here (was load_elf in cleo_arity.py / eedis.py and sections in find_functions.py / find_missing_functions.py).
Standard library only; nothing here runs on import."""
import struct


def elf_segments(path, zero_bss=False):
    """[(vaddr, bytes)] of the ELF's PT_LOAD segments, in header order. zero_bss: each segment padded with zeros up to
    its memory size (the .bss the loader clears), else only its file bytes."""
    with open(path, "rb") as f:
        d = f.read()
    phoff, = struct.unpack_from("<I", d, 0x1C)
    phnum, = struct.unpack_from("<H", d, 0x2C)
    segs = []
    for i in range(phnum):
        typ, off, vaddr, _, filesz, memsz, _, _ = struct.unpack_from("<8I", d, phoff + i * 32)
        if typ == 1:
            segs.append((vaddr, d[off:off + filesz] + (b"\0" * (memsz - filesz) if zero_bss else b"")))
    return segs


def elf_sections(d):
    """[(name as bytes, header)] of every section of the ELF bytes `d`, in order; header = the 10 words of Elf32_Shdr
    (name, type, flags, addr, offset, size, link, info, addralign, entsize)."""
    shoff = struct.unpack_from("<I", d, 0x20)[0]
    shnum, shstrndx = struct.unpack_from("<HH", d, 0x30)
    if not shnum or not shstrndx:
        return []
    secs = [struct.unpack_from("<10I", d, shoff + i * 40) for i in range(shnum)]
    base = secs[shstrndx][4]
    return [(d[base + s[0]:d.index(b"\0", base + s[0])], s) for s in secs]
