#!/usr/bin/env python3
"""Put a save from a PS2 save file (SharkPort / X-Port: .sps, .xps) on the game's memory card. Standard library only.

    python tools/import_save.py FILE [--data DIR] [--force]    FILE's save folder into <data>/mc0/<folder>/
    python tools/import_save.py FILE --list                    what is in FILE, nothing written

<data> is the game's data folder (SA_DATA_DIR, else the default one: see tools/backup.py). The save must be from the
same game (North America, SLUS-20946: the folder is BASLUS-20946...). A folder that is already on the card is kept unless
--force is given (then it is backed up first: python tools/backup.py create). Close the game first.
"""
import argparse
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import backup  # noqa: E402


def parse_sharkport(data):
    """(folder name, [(file name, bytes)]) of a SharkPort / X-Port save."""
    pos = 0

    def u32():
        nonlocal pos
        v = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        return v

    def text():
        nonlocal pos
        n = u32()
        v = data[pos:pos + n]
        pos += n
        return v

    if text() != b"SharkPortSave":
        raise ValueError("not a SharkPort / X-Port save")
    u32()
    text(), text(), text()  # title, date, notes
    u32()  # size of what follows
    folder, files = None, []
    while pos + 2 <= len(data):
        header_len = struct.unpack_from("<H", data, pos)[0]  # counts its own two bytes
        if header_len < 70 or pos + header_len > len(data):
            break
        header = data[pos + 2:pos + header_len]
        pos += header_len
        name = header[:64].split(b"\0")[0].decode("latin-1")
        size = struct.unpack_from("<I", header, 64)[0]
        if folder is None:  # the first entry is the folder (its size field counts the entries)
            folder = name
            continue
        if pos + size > len(data):
            raise ValueError("%s is cut short" % name)
        files.append((name, data[pos:pos + size]))
        pos += size
    if not folder:
        raise ValueError("no save folder in the file")
    return folder, files


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file")
    ap.add_argument("--data", help="the game's data folder (default: where the game keeps it)")
    ap.add_argument("--force", action="store_true", help="replace a save folder that is already on the card")
    ap.add_argument("--even-if-running", action="store_true", help="write although a game is running (its data folder must be another one)")
    ap.add_argument("--list", action="store_true", help="only list what the file holds")
    args = ap.parse_args()

    with open(args.file, "rb") as f:
        folder, files = parse_sharkport(f.read())
    print("%s: %d files" % (folder, len(files)))
    for name, content in files:
        print("  %-28s %8d bytes" % (name, len(content)))
    if args.list:
        return 0
    if not folder.startswith(backup.CARD_PREFIX):
        print("This is not a San Andreas (SLUS-20946) save: the folder is %s." % folder, file=sys.stderr)
        return 1
    if backup.game_running() and not args.even_if_running:
        print("The game is running: close it first.", file=sys.stderr)
        return 1

    card = os.path.join(args.data or backup.data_dir(), "mc0")
    target = os.path.join(card, folder)
    if os.path.exists(target):
        if not args.force:
            print("%s is already on the card; --force replaces it (back it up first)." % target, file=sys.stderr)
            return 1
        for entry in os.listdir(target):
            os.remove(os.path.join(target, entry))
    os.makedirs(target, exist_ok=True)
    now = time.time()
    for i, (name, content) in enumerate(files):  # file order = creation order on the card
        path = os.path.join(target, name)
        with open(path, "wb") as f:
            f.write(content)
        t = now - (len(files) - i)
        os.utime(path, (t, t))
    print("Saved in %s" % target)
    return 0


if __name__ == "__main__":
    sys.exit(main())
