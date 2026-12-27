"""Find inline DMA packets containing VIF MPG microprograms in a load segment."""
import struct

MPG = 0x4A
PADDING = (0x00, 0x10, 0x11)  # NOP, FLUSHE, FLUSH


def command(word):
    return word >> 24 & 0x7F


def uploads(memory, base):
    word = lambda at: struct.unpack_from("<I", memory, at)[0]
    found = []
    for tag in range(0, len(memory) - 32, 16):
        first, address, _, code = struct.unpack_from("<4I", memory, tag)
        # RET or NEXT or CNT with a sane size and an MPG code in the tag's upper half
        if command(code) != MPG or first & 0x0FFF0000 or not first & 0xFFFF or address:
            continue
        at, end = tag + 16, tag + 16 + 16 * (first & 0xFFFF)
        if end > len(memory):
            continue
        program = []
        while command(code) == MPG:
            pairs = (code >> 16 & 0xFF) or 256
            program.append((base + at, (code & 0xFFFF) * 8, pairs))
            at += 8 * pairs
            while at < end and command(word(at)) in PADDING:
                at += 4
            if at >= end:
                break
            code = word(at)
            at += 4
        if at >= end:  # the packet is made of whole programs: not data that happens to look like one
            found.append(program)
    return found
