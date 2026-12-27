#!/usr/bin/env python3
"""A tiny assembler for CLEO script bytecode (.cs), for tests of the CLEO layer.

    python3 tools/cleo_asm.py SOURCE.txt OUT.cs
    python3 tools/cleo_asm.py --tone OUT.wav        a 2 s 440 Hz test sound (tests/cleo/audio.txt)

One instruction per line: a hex opcode (prefix `!` for the negated condition form) and its operands.
  12  -5  0x1F        integer (stored as int8 / int16 / int32, whichever fits)
  1.5f  2.0           float
  @3                  local variable 3          $12   global variable at byte offset 12
  @3s  @3v            string in local variables: 8 bytes from variable 3 on, 16 bytes
  @name               jump target (label defined on its own line as `:name`); stored as -offset (CLEO style)
  @+name              the same as a positive offset (the form of Sanny Builder's file headers)
  'LABEL'             8-byte text label          "text"  text of variable length
  END                 the 00 byte that ends a list of values (CLEO_CALL / CLEO_RETURN / formatted text)
`;` starts a comment.
"""
import re
import struct
import sys


def operand(tok, labels, fixups, out):
    if tok == "END":
        out.append(0)
        return
    if tok.startswith("'") and tok.endswith("'"):
        s = tok[1:-1].encode()[:8]
        out.append(0x09)
        out.extend(s.ljust(8, b"\0"))
        return
    if tok.startswith('"') and tok.endswith('"'):
        s = tok[1:-1].encode()
        out.append(0x0E)
        out.append(len(s))
        out.extend(s)
        return
    if tok.startswith("@"):
        name = tok[1:]
        if name.isdigit():
            out.append(0x03)
            out.extend(struct.pack("<H", int(name)))
        elif re.fullmatch(r"\d+[sv]", name):
            out.append(0x0B if name[-1] == "s" else 0x11)
            out.extend(struct.pack("<H", int(name[:-1])))
        else:
            out.append(0x01)
            fixups.append((len(out), name))  # @+name: a positive offset (Sanny Builder header style)
            out.extend(b"\0\0\0\0")
        return
    if tok.startswith("$"):
        out.append(0x02)
        out.extend(struct.pack("<H", int(tok[1:], 0)))
        return
    if re.fullmatch(r"-?\d+\.\d*f?|-?\d+f", tok):
        out.append(0x06)
        out.extend(struct.pack("<f", float(tok.rstrip("f"))))
        return
    v = int(tok, 0)
    if -128 <= v <= 127:
        out.append(0x04)
        out.extend(struct.pack("<b", v))
    elif -32768 <= v <= 32767:
        out.append(0x05)
        out.extend(struct.pack("<h", v))
    else:
        out.append(0x01)
        out.extend(struct.pack("<i", v))


def tokens(line):
    return re.findall(r"'[^']*'|\"[^\"]*\"|\S+", line)


def assemble(src, base=0):
    """base: added to the positive offsets (@+name), for a script put at that place of ScriptSpace (tools/rhythm_check.py)"""
    out = bytearray()
    labels, fixups = {}, []
    for n, raw in enumerate(src.splitlines(), 1):
        line = raw.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith(":"):
            labels[line[1:].strip()] = len(out)
            continue
        t = tokens(line)
        op = t[0]
        neg = op.startswith("!")
        code = int(op.lstrip("!"), 16) | (0x8000 if neg else 0)
        out.extend(struct.pack("<H", code))
        for tok in t[1:]:
            try:
                operand(tok, labels, fixups, out)
            except ValueError:
                sys.exit("line %d: bad operand %r" % (n, tok))
    for pos, name in fixups:
        if name.lstrip("+") not in labels:
            sys.exit("undefined label " + name)
        if name.startswith("+"):
            struct.pack_into("<i", out, pos, base + labels[name[1:]])
        else:
            struct.pack_into("<i", out, pos, -labels[name])
    return bytes(out)


def tone(path, seconds=2.0, hz=440.0, rate=44100):
    """a test sound: a sine wave as 16-bit mono wav (for tests/cleo/audio.txt)"""
    import math
    import wave
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(b"".join(struct.pack("<h", int(12000 * math.sin(2 * math.pi * hz * i / rate))) for i in range(int(seconds * rate))))


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--tone":
        tone(sys.argv[2])
        return
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    data = assemble(open(sys.argv[1], encoding="utf-8").read())
    with open(sys.argv[2], "wb") as f:
        f.write(data)
    print("%s: %d bytes" % (sys.argv[2], len(data)))


if __name__ == "__main__":
    main()
