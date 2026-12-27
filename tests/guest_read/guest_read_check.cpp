// File reads into watched guest RAM (runtime/ps2_guest_read.h, game/sa_pardraw_mem.h) without a game: tools/guest_read_check.py
#include "game/sa_pardraw_mem.h"
#include "runtime/ps2_guest_read.h"
#include "runtime/ps2_memory.h" // PS2_FIO_O_RDONLY
#include "runtime/ps2_rom_device.h"
#include "runtime/ps2_vfs.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace
{
    using gtasa::pardraw::kPage;
    constexpr size_t kRam = 8u << 20, kFile = 202752u, kAt = 0x25123u; // a save's size; a buffer that starts inside a page
    int g_failed = 0;
    void check(bool ok, const std::string &what)
    {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        g_failed += ok ? 0 : 1;
    }

    size_t systemRead(const std::string &path, void *to, size_t n)
    {
#if defined(_WIN32)
        const int fd = _open(path.c_str(), _O_RDONLY | _O_BINARY);
        const int got = _read(fd, to, static_cast<unsigned>(n));
        _close(fd);
#else
        const int fd = ::open(path.c_str(), O_RDONLY);
        const ssize_t got = ::read(fd, to, n);
        ::close(fd);
#endif
        return got < 0 ? 0u : static_cast<size_t>(got);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const std::string path = (std::filesystem::path(argv[1]) / "read.bin").string();
    std::vector<uint8_t> want(kFile);
    for (size_t i = 0; i < kFile; ++i)
        want[i] = static_cast<uint8_t>(i * 31u + (i >> 8) + 1u);
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(want.data()), static_cast<std::streamsize>(kFile));

    using Read = std::function<size_t(void *, size_t)>;
    const Read straight[] = {
        [&](void *to, size_t n) { std::FILE *f = std::fopen(path.c_str(), "rb"); const size_t got = std::fread(to, 1, n, f); std::fclose(f); return got; },
        [&](void *to, size_t n) { std::ifstream in(path, std::ios::binary); in.read(static_cast<char *>(to), static_cast<std::streamsize>(n)); return static_cast<size_t>(in.gcount()); },
        [&](void *to, size_t n) { return systemRead(path, to, n); }};
    const char *const straightNames[] = {"fread", "ifstream::read", "read"};
    PS2Vfs vfs;
    const PS2RomDevice rom;
    PS2VfsMounts mounts;
    mounts.hostRoot = argv[1];
    const Read safe[] = {
        [&](void *to, size_t n) { std::FILE *f = std::fopen(path.c_str(), "rb"); const size_t got = ps2_guest_read::file(to, n, f); std::fclose(f); return got; },
        [&](void *to, size_t n) { std::ifstream in(path, std::ios::binary); return ps2_guest_read::stream(to, n, in); },
        [&](void *to, size_t n) { const int32_t f = vfs.open("host0:read.bin", PS2_FIO_O_RDONLY, mounts, rom); const int64_t got = vfs.read(f, to, n); (void)vfs.close(f); return static_cast<size_t>(got); }};
    const char *const safeNames[] = {"ps2_guest_read::file", "ps2_guest_read::stream", "PS2Vfs::read"};

    // nothing watched: straight to the destination, in one call (every game but San Andreas, and that one with the option off)
    {
        std::vector<uint8_t> own(kFile);
        int calls = 0;
        void *seen = nullptr;
        ps2_guest_read::into(own.data(), kFile, [&](void *to, size_t n) { ++calls, seen = to; return n; });
        check(calls == 1 && seen == own.data(), "nothing watched: one read, straight to the destination");
    }

    uint8_t *ram = gtasa::pardraw::allocatePlain(kRam);
    if (!ram)
        return std::printf("FAIL no memory\n"), 1;
    static gtasa::pardraw::PageTracker track;
    check(track.start(ram, kRam), "the pages are watched");
    std::vector<uint32_t> pages;
    track.collect(pages); // the first one protects everything
    const uint32_t allPages = track.closedIn(ram, kRam);
    auto fresh = [&] { // zeroes, and every page protected again
        std::memset(ram, 0, kRam / 8u);
        for (int i = 0; i < 5000 && track.closedIn(ram, kRam) != allPages; ++i)
            track.collect(pages);
    };
    auto asWanted = [&](size_t at, size_t from, size_t n) { // the bytes, and none beside them
        return std::memcmp(ram + at, want.data() + from, n) == 0 && ram[at - 1u] == 0 && ram[at + n] == 0;
    };
    auto reported = [&](size_t at, size_t n) { // the drawing hears of every page: else it goes on with old data
        track.collect(pages);
        for (size_t p = at / kPage; p <= (at + n - 1u) / kPage; ++p)
            if (!std::binary_search(pages.begin(), pages.end(), static_cast<uint32_t>(p)))
                return false;
        return true;
    };

    for (int i = 0; i < 3; ++i)
    {
        fresh();
        const size_t got = straight[i](ram + kAt, 51200u);
        const std::string what = std::string("the fault itself: ") + straightNames[i] + " into protected pages gives " + std::to_string(got) + " of 51200 bytes";
        if (i == 1) // fails on Windows; the C++ library of a Mac reads through a buffer of its own
            std::printf("     %s\n", what.c_str());
        else
            check(got < 51200u, what);
    }
    for (int i = 0; i < 3; ++i)
    {
        const std::string name = safeNames[i];
        for (const size_t n : {size_t{51200}, size_t{65536}, size_t{65537}, kFile})
        {
            fresh();
            const bool closed = track.closedIn(ram + kAt, n) != 0u, ok = safe[i](ram + kAt, n) == n && asWanted(kAt, 0, n);
            check(closed && ok && reported(kAt, n), name + ": " + std::to_string(n) + " bytes, all there, every page counts as written");
        }
        fresh();
        std::memset(ram + kAt, 0, 0x4000), std::memset(ram + kAt + 0x9000, 0, 0x4000); // only pages in the middle are protected
        check(safe[i](ram + kAt, 51200u) == 51200u && asWanted(kAt, 0, 51200u), name + ": some pages open, some protected");
        fresh();
        check(safe[i](ram + kAt, kFile + 70000u) == kFile && asWanted(kAt, 0, kFile), name + ": a file that ends early gives what it has and touches nothing behind it");
    }
    {
        fresh();
        std::FILE *f = std::fopen((path + ".w").c_str(), "wb"); // cannot be read
        const size_t got = ps2_guest_read::file(ram + kAt, 51200u, f);
        check(got == 0u && std::ferror(f) != 0 && ram[kAt] == 0, "a read that fails stays a failed read (fread)");
        std::fclose(f);
        std::ifstream missing(path + ".none", std::ios::binary);
        check(ps2_guest_read::stream(ram + kAt, 512u, missing) == 0u && !missing, "a read that fails stays a failed read (stream)");
        std::ifstream shortOne(path, std::ios::binary);
        check(ps2_guest_read::stream(ram + kAt, kFile + 1u, shortOne) == kFile && shortOne.eof() && shortOne.fail(), "the state of a stream that ended early");
    }
    {
        int calls = 0;
        ps2_guest_read::into(ram + kRam - 100u, 200u, [&](void *to, size_t) { calls += to == ram + kRam - 100u; return size_t{0}; });
        check(calls == 1, "a size that runs out of the memory goes the old way: no copy behind the end");
    }
    std::printf("%s\n", g_failed ? "FAILED" : "all passed");
    return g_failed ? 1 : 0;
}
