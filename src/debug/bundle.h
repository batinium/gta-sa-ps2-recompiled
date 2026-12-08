// [sa] The debug bundle (docs/DEBUGGING.md): one scrubbed .zip of a capture folder (screenshots, state.txt, the log's end,
// device.json) for a tester to share. Made in C++ because phones have no Python; the texts go through src/debug/scrub.h, the
// same rules as tools/bugreport.py, and the zip has the same never-in-it list (the disc, programs, saves, caches).
// Nothing is uploaded: the bundle is a file the tester sends (src/platform/share.h opens the share sheet).
//
// Standard library only: tools/tests/bundle_test.cpp builds scrub.cpp and bundle.cpp alone.
#pragma once

#include "debug/scrub.h"
#include "util/crc32.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sa_debug
{
    // Raw deflate of `size` bytes into `out`; false: store the entry instead (the game passes platform::deflateRaw).
    using DeflateFn = bool (*)(const uint8_t *data, size_t size, std::vector<uint8_t> &out);

    struct Item
    {
        enum Kind
        {
            Text,   // scrubbed; a long one is cut from the front
            Ini,    // sa.ini: the iso= line dropped, scrubbed
            Binary, // a picture: stored as it is, left out first when the bundle is too big
        };
        std::string name; // the name inside the zip
        std::string path; // the file on disk
        Kind kind = Text;
    };

    struct Options
    {
        ScrubRules rules;
        size_t maxBytes = 64u << 20; // the zip's content: pictures go first, then the texts are cut from the front
        size_t textTail = 2u << 20;  // one text file keeps at most this much of its end
        DeflateFn deflate = nullptr;
        std::string title = "GTA San Andreas Recompiled - debug bundle";
        std::string intro; // lines under the title in MANIFEST.txt (the launcher's problem report: the summary); empty for the game's own
    };

    struct Result
    {
        bool ok = false;
        std::string error;
        std::vector<std::pair<std::string, size_t>> files; // name, bytes (before compression), as in the zip
        std::vector<std::string> notes;                    // what was cut or left out, and why
        size_t zipBytes = 0;
    };

    // The files of a capture folder (one level and the frames in it), named `prefix` + their name. .txt / .log / .json /
    // .csv / .md are Text, .ini Ini, .png Binary; anything else is left out.
    std::vector<Item> itemsFromFolder(const std::string &dir, const std::string &prefix = "");

    // Reads, scrubs and writes `zipPath` (through a .part file renamed when done). A MANIFEST.txt comes first.
    Result makeBundle(const std::string &zipPath, const std::vector<Item> &items, const Options &options);

    // The zip format itself (stored or deflated entries, CRC-32), for the test and for makeBundle.
    struct Entry
    {
        std::string name;
        std::vector<uint8_t> data;
        bool store = false; // a picture
    };
    bool writeZip(const std::string &path, const std::vector<Entry> &entries, DeflateFn deflate, std::string &error);
    using sa_util::crc32; // the CRC-32 of the entries: util/crc32.h (the one copy)

    // a byte count as "12.3 MB" (the bundle's notes, the debug capture popup)
    std::string megabytesText(size_t bytes);
}
