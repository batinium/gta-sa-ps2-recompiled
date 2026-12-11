#!/usr/bin/env python3
"""Block dumper for GTA San Andreas save files, PC (GTASAsf*.b) and PS2 (USA v1.03, `1  Title.b`).

    python3 tools/save_probe.py SAVE.b                 header, checksum, the 28 blocks (offset, size, first bytes)
    python3 tools/save_probe.py PC.b PS2.b             both, side by side: size difference and, for equal sizes, bytes that differ
    python3 tools/save_probe.py SAVE.b --block 18      hexdump of one block

What the files are (checked on a PC v1.0 save and a PS2 USA save, both 202,752 bytes):
  * The file is the game's work buffer, padded to 202,752 bytes: 28 blocks, each starting with the 5 bytes "BLOCK"
    (an empty block is just the tag), then the checksum, the sum of every byte before it, in the last 4 bytes. What lies
    between the end of block 27 and the checksum is stale buffer content (earlier blocks repeated); it is not read.
  * Block 0 starts with the version word (PC 1.0 US 0x35DA8175, PS2 USA 0x641DDC4C) and the last mission passed (100 bytes).
  * Block 1 starts with the size of the main script's global variable space, which is also the jump in main.scm's first
    instruction (PC 43808, PS2 43768), then those bytes.
Block boundaries are found by the tag, so a block whose data happens to contain "BLOCK" would split: the first 28 tags are used
and the sizes are only trusted when the count is 28 (it is for both files above). Standard library only, no game data inside.
"""
import struct
import sys

SIZE = 202752
VERSIONS = {0x35DA8175: "PC v1.0 (US)", 0x641DDC4C: "PS2 USA v1.03 (SLUS-20946)"}
N_BLOCKS = 28
# what the sizes / contents tell; "?" = a guess from the content, not verified in the game
NAMES = {0: "header + simple variables", 1: "scripts (globals + threads)", 10: "zones? (SAN_AND... names)", 18: "streaming flags (1 byte per model/txd/col/ipl entry)"}


def parse_save(data):
    """-> dict(version, checksum_ok, blocks=[(index, offset, size)], title). Raises ValueError for a file that is not a save."""
    if len(data) != SIZE or data[:5] != b"BLOCK":
        raise ValueError("not a save: %d bytes, starts with %r" % (len(data), data[:5]))
    tags = []
    i = 0
    while len(tags) < N_BLOCKS + 1:
        i = data.find(b"BLOCK", i)
        if i < 0:
            break
        tags.append(i)
        i += 5
    if len(tags) < N_BLOCKS:
        raise ValueError("only %d BLOCK tags (a game save has %d)" % (len(tags), N_BLOCKS))
    ends = tags[1:N_BLOCKS] + [tags[N_BLOCKS] if len(tags) > N_BLOCKS else len(data) - 4]
    blocks = [(k, tags[k], ends[k] - tags[k]) for k in range(N_BLOCKS)]
    version = struct.unpack_from("<I", data, 5)[0]
    stored = struct.unpack_from("<I", data, len(data) - 4)[0]
    title = data[9:109].split(b"\0")[0].decode("latin-1")
    return {"version": version, "kind": VERSIONS.get(version, "unknown release"), "title": title,
            "checksum_ok": stored == (sum(data[:-4]) & 0xFFFFFFFF), "blocks": blocks, "stale_from": ends[-1]}


def global_space(data, info):
    """size of the main script's global variable space (block 1's first dword)"""
    off = info["blocks"][1][1] + 5
    return struct.unpack_from("<I", data, off)[0]


def hexdump(b, base=0):
    for i in range(0, len(b), 16):
        row = b[i:i + 16]
        print("%08x  %-47s  %s" % (base + i, " ".join("%02x" % x for x in row), "".join(chr(x) if 32 <= x < 127 else "." for x in row)))


def describe_save(path, data, info):
    print("%s: %s, version word 0x%08X, checksum %s, last mission %r" % (path, info["kind"], info["version"],
                                                                         "ok" if info["checksum_ok"] else "BAD", info["title"]))
    print("  global variable space %d bytes; stale buffer from offset %d (%d bytes)" % (global_space(data, info), info["stale_from"],
                                                                                          len(data) - 4 - info["stale_from"]))
    for k, off, size in info["blocks"]:
        print("  block %2d  offset %6d  size %6d  %s  %s" % (k, off, size, data[off + 5:off + 5 + 12].hex(), NAMES.get(k, "")))


def compare_saves(a, ia, b, ib):
    print("block   PC size  PS2 size  delta   differing bytes (equal sizes only)")
    for (k, oa, sa), (_, ob, sb) in zip(ia["blocks"], ib["blocks"]):
        diff = ""
        if sa == sb:
            diff = str(sum(1 for x, y in zip(a[oa:oa + sa], b[ob:ob + sb]) if x != y))
        print("%5d  %8d  %8d  %6d  %s" % (k, sa, sb, sb - sa, diff))


def main(argv):
    args = [x for x in argv if not x.startswith("--")]
    block = None
    if "--block" in argv:
        block = int(argv[argv.index("--block") + 1])
        args.remove(argv[argv.index("--block") + 1])
    if not args or len(args) > 2:
        print(__doc__)
        return 2
    saves = []
    for p in args:
        data = open(p, "rb").read()
        try:
            saves.append((p, data, parse_save(data)))
        except ValueError as e:
            print("%s: %s" % (p, e))
            return 1
    for p, data, info in saves:
        describe_save(p, data, info)
        if block is not None:
            _, off, size = info["blocks"][block]
            hexdump(data[off:off + size], off)
    if len(saves) == 2:
        compare_saves(saves[0][1], saves[0][2], saves[1][1], saves[1][2])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
