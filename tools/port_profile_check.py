"""Exercise desktop discovery and generation without any game files or a checkout write."""
import contextlib
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
from unittest.mock import patch

import new_game
import port_discovery as discovery


def fixture_disc(path):
    image = bytearray(22 * 2048)
    pvd = 16 * 2048
    image[pvd:pvd+7] = b"\x01CD001\x01"

    def record(pos, sector, size, name, directory=False):
        length = (34 + len(name)) & ~1
        image[pos] = length
        struct.pack_into("<I", image, pos+2, sector)
        struct.pack_into("<I", image, pos+10, size)
        image[pos+25] = 2 if directory else 0
        image[pos+32] = len(name)
        image[pos+33:pos+33+len(name)] = name
        return pos + length

    record(pvd+156, 17, 2048, b"\0", True)
    cnf = b"BOOT2 = cdrom0:\\DISC_999.00;1\r\n"
    pos = record(17*2048, 18, len(cnf), b"SYSTEM.CNF;1")
    image[18*2048:18*2048+len(cnf)] = cnf
    elf = bytearray(512)
    struct.pack_into("<16sHHIIIIIHHHHHH", elf, 0, b"\x7fELF\x01\x01\x01", 2, 8, 1,
                     0x100000, 52, 0, 0, 52, 32, 1, 40, 0, 0)
    struct.pack_into("<8I", elf, 52, 1, 256, 0x100000, 0, 256, 256, 5, 16)
    struct.pack_into("<16I", elf, 256, 0x27bdfff0, *range(1, 14), 0x03e00008, 0x27bd0010)
    struct.pack_into("<4I", elf, 320, 0x10000001, 0, 0, 0x4a020000)
    elf[336:352] = b"fixture-only-123"
    elf[384:392] = b"RwCamera"
    record(pos, 19, len(elf), b"DISC_999.00;1")
    image[19*2048:19*2048+len(elf)] = elf
    path.write_bytes(image)


def expect_profile_error(callback, *args):
    try:
        callback(*args)
    except ValueError:
        return
    raise AssertionError("Accepted invalid profile input")


def check_profile(root):
    iso = root / "fixture.iso"
    fixture_disc(iso)
    (root/"games").mkdir()
    (root/"tools/games").mkdir(parents=True)
    args = ["new_game.py", "--id", "fixture", "--iso", str(iso), "--code", "100000:100040"]
    out = io.StringIO()
    with patch.object(sys, "argv", args+["--inspect"]), contextlib.redirect_stdout(out):
        new_game.main()
    report = json.loads(out.getvalue())
    assert report["engine_hints"] == {"RenderWare": ["RwCamera"]}
    assert report["functions"] and report["uploads"] == [[[0x100050, 0, 2]]]
    assert not any((root/"games").iterdir())
    disc, data = discovery.read_boot(iso)
    expect_profile_error(discovery.identify, bytes(512))
    for index, content in enumerate((data[336:352], bytes(16))):
        (root/f"vu1_{index}_code.bin").write_bytes(content+bytes(16368))
    hits = discovery.captured_programs(data, report["uploads"], root)
    assert hits == {"vu1_0_code.bin": [0x100050], "vu1_1_code.bin": []}
    files, profile = new_game.adapter_files("fixture", 'Test "fixture"', 47700, disc,
                                           {"code": report["code"]}, report)
    meta = profile["desktop"]
    expect_profile_error(discovery.prepare_map, iso, root, dict(meta, disc={}))
    assert not (root/disc["elf"]).exists()
    discovery.prepare_map(iso, root, meta)
    reference = (root/disc["elf"], root/"functions.csv")
    assert discovery.match_library(data, meta["code"], reference)[1]
    for ranges in ([], [[1, 16]], [[0x100000, 0x100200]], meta["code"]*2):
        expect_profile_error(discovery.discover_functions, reference[0], ranges)
    for invalid in (dict(meta, control_port=1), dict(meta, features={})):
        expect_profile_error(new_game.validate_adapter, dict(profile, desktop=invalid))
    for key in ("../out", "sa", "com1", "bad-id"):
        expect_profile_error(new_game.create_adapter, root, files, dict(profile, id=key))
    new_game.create_adapter(root, files, profile)
    assert new_game.games.load("fixture", str(root)) == profile
    expect_profile_error(new_game.create_adapter, root, files, profile)
    expect_profile_error(new_game.create_adapter, root, files, dict(profile, id="collision"))
    assert not (root/"games/collision").exists()
    assert not profile["recomplauncher"] and meta["features"]["native_geometry"] == "unavailable"
    assert all("fixture-only" not in text for text in files.values())


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        check_profile(Path(folder))
    print("Desktop discovery, function matching, VU captures and adapter isolation passed")
