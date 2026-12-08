"""Writes a synthetic texture pack for the memory check (docs/MODS.md "Textures"): N copies of one 4096x4096 PNG (about 230 KB
each, it decodes to 64 MB), the first two named after real textures (backalley1_lae, vehiclegeneric256), the rest synth_NNNN.
    python3 tools/texmod_synth_pack.py SCRATCH/mods/synth-4k-pack 1000
Put the folder in a scratch mods folder, never in the real one. (macOS: copies are APFS clones, `cp -c`.)"""
import zlib, struct, sys, os, subprocess
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pngio import png_chunk as chunk  # noqa: E402  one PNG chunk (tools/pngio.py)
out = sys.argv[1]; n = int(sys.argv[2]); size = 4096
os.makedirs(out, exist_ok=True)
row0 = b"\x00" + bytes((x * 7 + c * 40) & 255 for x in range(size) for c in range(3))
rowN = b"\x02" + bytes(size * 3)
comp = zlib.compressobj(1)
data = comp.compress(row0) + b"".join(comp.compress(rowN) for _ in range(size - 1)) + comp.flush()
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)) + chunk(b"IDAT", data) + chunk(b"IEND", b"")
base = os.path.join(out, "synth_0000.png")
open(base, "wb").write(png)
known = ["backalley1_lae", "vehiclegeneric256"]
for i in range(1, n):
    name = known[i - 1] if i - 1 < len(known) else "synth_%04d" % i
    subprocess.run(["cp", "-c", base, os.path.join(out, name + ".png")], check=True)
print(len(png), "bytes per png")
