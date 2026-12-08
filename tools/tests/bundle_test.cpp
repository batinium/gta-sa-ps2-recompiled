// The debug bundle's C++ (src/debug/scrub.cpp, bundle.cpp) driven by tools/debug_bundle_check.py, which holds it to
// tools/bugreport.py's scrubber. Standalone (no game, no platform layer):
//   clang++ -std=c++20 -O1 -I src tools/tests/bundle_test.cpp src/debug/scrub.cpp src/debug/bundle.cpp -lz -o <out>/bundle_test
//   bundle_test scrub HOME USER ISO < in > out     the text scrubbed
//   bundle_test ini HOME USER ISO < in > out       sa.ini scrubbed (the iso= lines dropped)
//   bundle_test allowed < names                    1 or 0 a line
//   bundle_test zip FOLDER OUT.zip HOME USER ISO [MAX_MB]   the folder's files as a bundle; prints the result
#include "debug/bundle.h"

#include <zlib.h>

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

static bool deflateRaw(const uint8_t *data, size_t size, std::vector<uint8_t> &out)
{
    z_stream z{};
    if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return false;
    out.resize(deflateBound(&z, static_cast<uLong>(size)));
    z.next_in = const_cast<Bytef *>(data);
    z.avail_in = static_cast<uInt>(size);
    z.next_out = out.data();
    z.avail_out = static_cast<uInt>(out.size());
    const int r = deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return r == Z_STREAM_END;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    const std::string mode = argv[1];
    auto rules = [&](int at) {
        sa_debug::ScrubRules r;
        r.homes = sa_debug::homeSpellings(argc > at ? argv[at] : "");
        r.user = argc > at + 1 ? argv[at + 1] : "";
        if (argc > at + 2 && *argv[at + 2])
            r.isoPaths = {argv[at + 2]};
        return r;
    };
    if (mode == "scrub" || mode == "ini")
    {
        const std::string in((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
        const std::string out = mode == "scrub" ? sa_debug::scrub(in, rules(2)) : sa_debug::scrubIni(in, rules(2));
        std::fwrite(out.data(), 1, out.size(), stdout);
        return 0;
    }
    if (mode == "allowed")
    {
        for (std::string line; std::getline(std::cin, line);)
            std::printf("%d\n", sa_debug::allowedName(line) ? 1 : 0);
        return 0;
    }
    if (mode == "zip" && argc >= 4)
    {
        sa_debug::Options opt;
        opt.rules = rules(4);
        opt.deflate = deflateRaw;
        if (argc > 7)
            opt.maxBytes = static_cast<size_t>(std::atof(argv[7]) * 1048576.0);
        const sa_debug::Result r = sa_debug::makeBundle(argv[3], sa_debug::itemsFromFolder(argv[2]), opt);
        std::printf("%s %zu\n", r.ok ? "ok" : ("error " + r.error).c_str(), r.zipBytes);
        for (const std::string &n : r.notes)
            std::printf("note %s\n", n.c_str());
        return r.ok ? 0 : 1;
    }
    return 2;
}
