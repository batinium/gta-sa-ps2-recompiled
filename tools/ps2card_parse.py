#!/usr/bin/env python3
"""A small, strict reader of a PS2 memory card image (raw 8 MB or with spare bytes) and of a .psu file, written from the
file system layout mymc documents and kept apart from launcher/model/saves_native.cpp on purpose: tools/saves_native_check.py
reads the card image the launcher writes with THIS code, so the C++ writer is not only checked by the C++ reader.

    python3 tools/ps2card_parse.py FILE.ps2|FILE.psu      lists the files (path, size)

Checks beyond reading (it raises CardError): the superblock fields, the indirect FAT and FAT lead to clusters inside the card,
every chain ends and never meets another, the clusters in use are exactly those the directories reach, the "." entries agree
with their folder, directory lengths fit their entries.
"""
import struct
import sys


class CardError(Exception):
    pass


def parse_card(img):
    """-> {"names": {path: bytes}, "dirs": [path], "info": {...}} for a raw (8 MB) or ECC (8.65 MB) image."""
    if img[:28] != b"Sony PS2 Memory Card Format ":
        raise CardError("no superblock magic")
    (page, ppc, ppb, _), (clusters, alloc_off, alloc_end, root, bb1, bb2) = struct.unpack_from("<4H", img, 0x28), struct.unpack_from("<6I", img, 0x30)
    if page not in (512, 1024) or ppc < 1 or ppb < 1:
        raise CardError("bad geometry %r" % ((page, ppc, ppb),))
    pages = clusters * ppc
    stride = page + 16 if len(img) == pages * (page + 16) else page if len(img) == pages * page else 0
    if not stride:
        raise CardError("image size %d does not fit %d pages of %d" % (len(img), pages, page))
    cs = page * ppc

    def cluster(n):
        if not 0 <= n < clusters:
            raise CardError("cluster %d outside the card" % n)
        return b"".join(img[(n * ppc + p) * stride:(n * ppc + p) * stride + page] for p in range(ppc))

    if alloc_off + alloc_end > clusters:
        raise CardError("allocatable area runs past the card")
    if bb1 >= clusters // (ppb // ppc) or bb2 >= clusters // (ppb // ppc):
        raise CardError("backup blocks outside the card")
    ifc = struct.unpack_from("<32I", img, 0x50)
    per = cs // 4
    fat_clusters = []
    for i in range(0, 32):
        if ifc[i] == 0xFFFFFFFF:
            continue
        for e in struct.unpack("<%dI" % per, cluster(ifc[i])):
            if e != 0xFFFFFFFF:
                fat_clusters.append(e)
    fat = []
    for fc in fat_clusters:
        fat += struct.unpack("<%dI" % per, cluster(fc))
    if len(fat) < alloc_end:
        raise CardError("the FAT has %d entries, %d needed" % (len(fat), alloc_end))
    seen = {}

    def chain(first, owner):
        out, n = [], first
        while True:
            if not 0 <= n < alloc_end:
                raise CardError("%s: cluster %d outside the allocatable area" % (owner, n))
            if n in seen:
                raise CardError("%s: cluster %d is also used by %s" % (owner, n, seen[n]))
            seen[n] = owner
            out.append(n)
            e = fat[n]
            if e == 0xFFFFFFFF:
                return out
            if not e & 0x80000000:
                raise CardError("%s: chain runs into free cluster %d" % (owner, n))
            n = e & 0x7FFFFFFF
            if len(out) > alloc_end:
                raise CardError("%s: chain loops" % owner)

    def read(first, length, owner):
        cl = chain(first, owner)
        data = b"".join(cluster(alloc_off + n) for n in cl)
        if len(cl) != max(1, -(-length // cs)):
            raise CardError("%s: %d clusters for %d bytes" % (owner, len(cl), length))
        return data[:length]

    def entry(raw):
        mode, length = struct.unpack_from("<H2xI", raw, 0)
        cl, idx = struct.unpack_from("<II", raw, 0x10)
        name = raw[0x40:0x60].split(b"\0")[0].decode("latin-1")
        return mode, length, cl, idx, name

    names, dirs = {}, []

    def walk(first, count, path, parent_cluster):
        raw = read(first, count * 512, "dir " + (path or "/"))
        ents = [entry(raw[i * 512:(i + 1) * 512]) for i in range(count)]
        if ents[0][4] != "." or ents[1][4] != "..":
            raise CardError("%s: first entries are not . and .." % (path or "/"))
        if ents[0][1] != count:
            raise CardError("%s: '.' says %d entries, the folder has %d" % (path or "/", ents[0][1], count))
        for i, (mode, length, cl, idx, name) in enumerate(ents[2:], 2):
            if not mode & 0x8000:
                continue
            p = path + "/" + name
            if mode & 0x20:
                dirs.append(p)
                dot = entry(cluster(alloc_off + cl)[:512])  # the folder's own '.' entry: its length is the count too
                if length != dot[1]:
                    raise CardError("%s: its entry says %d entries, its '.' says %d" % (p, length, dot[1]))
                walk(cl, length, p, first)
            elif mode & 0x10:
                names[p] = read(cl, length, "file " + p)
            else:
                raise CardError("%s: neither file nor folder (mode 0x%X)" % (p, mode))

    # the root's '.' entry gives the count
    head = entry(cluster(alloc_off + root)[:512])
    walk(root, head[1], "", 0)
    free_ok = all((fat[n] == 0x7FFFFFFF) == (n not in seen) for n in range(alloc_end))
    if not free_ok:
        raise CardError("the FAT marks clusters in use that no folder reaches (or the other way round)")
    return {"names": names, "dirs": dirs, "info": {"page": page, "clusters": clusters, "alloc_off": alloc_off, "alloc_end": alloc_end, "ecc": stride != page}}


def parse_psu(data):
    """-> (folder, [(name, bytes)]) of an EMS / PSU file."""
    def entry(at):
        if at + 512 > len(data):
            raise CardError("psu ends inside an entry")
        mode, length = struct.unpack_from("<H2xI", data, at)
        return mode, length, data[at + 0x40:at + 0x60].split(b"\0")[0].decode("latin-1")

    mode, count, folder = entry(0)
    if not mode & 0x20 or not mode & 0x8000:
        raise CardError("first entry is not a folder")
    pos, files = 512, []
    for _ in range(count):
        mode, length, name = entry(pos)
        pos += 512
        if mode & 0x10:
            blob = data[pos:pos + length]
            if len(blob) != length:
                raise CardError("%s is cut off" % name)
            files.append((name, blob))
            pos += (length + 1023) // 1024 * 1024
        elif not mode & 0x20:
            raise CardError("entry %s is neither file nor folder" % name)
    if pos < len(data) and any(data[pos:]):
        raise CardError("bytes after the last entry")
    return folder, files


if __name__ == "__main__":
    raw = open(sys.argv[1], "rb").read()
    if sys.argv[1].lower().endswith(".psu"):
        folder, files = parse_psu(raw)
        print(folder + "/")
        for n, b in files:
            print("  %-34s %d" % (n, len(b)))
    else:
        card = parse_card(raw)
        for p, b in sorted(card["names"].items()):
            print("%-60s %d" % (p, len(b)))
        print(card["info"])
