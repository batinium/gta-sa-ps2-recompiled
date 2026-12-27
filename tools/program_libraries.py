"""The libraries that lie beside a Windows program of ours and that it does not start without, read out of its import table (and out of
theirs). Windows builds link everything else in; the macOS program uses only the system's libraries and the Linux one the computer's own
or none, so there the answer is always empty. Standard library only."""
import os
import struct

# what a build puts beside the program and the game uses: FFmpeg's (third_party/PS2Recomp/ps2xRuntime/CMakeLists.txt, the pinned archive;
# the build copies more of it than the game needs) ...
IMPORTED = ("avcodec-61.dll", "avutil-59.dll", "swresample-5.dll", "swscale-8.dll", "zlib1.dll", "jxl.dll", "jxl_cms.dll", "jxl_threads.dll",
            "brotlicommon.dll", "brotlidec.dll", "brotlienc.dll", "libsharpyuv.dll", "libwebp.dll", "libwebpmux.dll")
# ... and NVIDIA's for DLSS (src/rhi/CMakeLists.txt SA_STREAMLINE_DLLS): opened by name while the game runs, so in no table
OPENED = ("sl.interposer.dll", "sl.common.dll", "sl.dlss.dll", "nvngx_dlss.dll", "sl.dlss_g.dll", "nvngx_dlssg.dll", "sl.reflex.dll",
          "sl.pcl.dll", "NvLowLatencyVk.dll")
KNOWN = IMPORTED + OPENED


def imports(path):
    """The names in a Windows program's import tables (the normal and the delayed one); [] for a file that is no Windows program."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:2] != b"MZ":
        return []
    names = []
    try:
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        count, size = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
        optional = pe + 24
        tables = optional + (112 if struct.unpack_from("<H", data, optional)[0] == 0x20B else 96)
        sections = [struct.unpack_from("<4I", data, optional + size + 40 * i + 8) for i in range(count)]

        def at(address):
            for length, start, raw, place in sections:
                if start <= address < start + max(length, raw):
                    return address - start + place
            raise ValueError("an address outside the file")

        for table, step, name_at in ((1, 20, 12), (13, 32, 4)):
            address = struct.unpack_from("<I", data, tables + 8 * table)[0]
            entry = at(address) if address else None
            while entry is not None:
                name = struct.unpack_from("<I", data, entry + name_at)[0]
                if not name:
                    break
                start = at(name)
                names.append(data[start:data.index(b"\0", start)].decode("ascii"))
                entry += step
    except (struct.error, ValueError) as e:
        raise ValueError("%s: its import table can't be read (%s)" % (os.path.basename(path), e)) from None
    return names


def asked_for(program, beside):
    """Which of `beside` (name -> path of the files next to the program) the program needs, directly or through another one: sorted names."""
    known = {name.lower(): name for name in beside}
    found, todo = set(), [program]
    while todo:
        for name in imports(todo.pop()):
            name = known.get(name.lower())
            if name and name not in found:
                found.add(name)
                todo.append(beside[name])
    return sorted(found)
