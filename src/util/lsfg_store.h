// The player's own Lossless.dll (Lossless Scaling) for frame generation (docs/ANDROID.md "Using Lossless Scaling or similar
// apps"): where the game keeps its copy, what is known about it, how it is put there and taken away. Nothing of the DLL is
// shipped or linked: the player picks a file, it is copied into <the sa.ini's folder>/lsfg/Lossless.dll (on Android the app's
// private files/, which the game can always read) and the shaders are read from it at run time. Header-only standard C++, so
// the game (src/game/sa_lsfg.cpp) and the launcher (launcher/model) share one implementation.
//
//   lsfg/Lossless.dll        the copy
//   lsfg/Lossless.dll.info   two lines: the original file's name, the copy's SHA-1
#pragma once

#include "file_io.h"
#include "sha1.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace sa_lsfg_store
{
    namespace fs = std::filesystem;

    inline fs::path lsfgFolder(const fs::path &settingsDir) { return settingsDir / "lsfg"; }
    inline fs::path dllPath(const fs::path &settingsDir) { return lsfgFolder(settingsDir) / "Lossless.dll"; }
    inline fs::path infoPath(const fs::path &settingsDir) { return lsfgFolder(settingsDir) / "Lossless.dll.info"; }

    struct Info
    {
        bool present = false;
        bool looksLikeDll = false; // starts with "MZ" (the full check, the shaders, is the game's: lsfg_dll_validate)
        uint64_t size = 0;
        std::string name; // the original file's name
        std::string sha1; // of the copy
    };

    inline Info lsfgInfo(const fs::path &settingsDir)
    {
        Info i;
        std::error_code ec;
        const fs::path dll = dllPath(settingsDir);
        if (!fs::is_regular_file(dll, ec))
            return i;
        i.present = true;
        i.size = static_cast<uint64_t>(fs::file_size(dll, ec));
        char head[2] = {};
        if (std::ifstream in(dll, std::ios::binary); in.read(head, 2))
            i.looksLikeDll = head[0] == 'M' && head[1] == 'Z';
        const std::string meta = sa_util::readFile(infoPath(settingsDir));
        const size_t nl = meta.find('\n');
        i.name = meta.substr(0, nl);
        if (nl != std::string::npos)
            i.sha1 = meta.substr(nl + 1, meta.find('\n', nl + 1) - nl - 1);
        if (i.name.empty())
            i.name = "Lossless.dll";
        return i;
    }

    // The last part of a path or a content:// address, as the file's name ("primary:Documents/x/Lossless.dll" -> "Lossless.dll")
    inline std::string lsfgNameOf(const std::string &pathOrUri)
    {
        std::string s = pathOrUri;
        const size_t cut = s.find_last_of("/:\\");
        if (cut != std::string::npos)
            s = s.substr(cut + 1);
        for (size_t at; (at = s.find("%2F")) != std::string::npos;) // an encoded slash of a document address
            s = s.substr(at + 3);
        return s.empty() ? "Lossless.dll" : s;
    }

    // Puts `bytes` (the picked file's whole content) into place. "" when done, else why not (plain words)
    inline std::string install(const fs::path &settingsDir, const std::string &bytes, const std::string &originalName)
    {
        if (bytes.size() < (256u << 10))
            return "That file is too small to be Lossless.dll.";
        if (bytes.size() > (64u << 20))
            return "That file is too big to be Lossless.dll.";
        if (bytes[0] != 'M' || bytes[1] != 'Z')
            return "That is not a Windows DLL (Lossless.dll comes with Lossless Scaling).";
        if (!sa_util::writeFile(dllPath(settingsDir), bytes.data(), bytes.size()))
            return "Could not save the copy. Is the app's folder full or read-only?";
        const std::string meta = originalName + "\n" + gtasa::sha1Hex(bytes.data(), bytes.size()) + "\n";
        sa_util::writeFile(infoPath(settingsDir), meta.data(), meta.size());
        return {};
    }

    inline void removeCopy(const fs::path &settingsDir)
    {
        std::error_code ec;
        fs::remove(dllPath(settingsDir), ec);
        fs::remove(infoPath(settingsDir), ec);
    }

    // "7.2 MB"
    inline std::string lsfgMegabytes(uint64_t n)
    {
        char b[32];
        std::snprintf(b, sizeof b, "%.1f MB", static_cast<double>(n) / (1024.0 * 1024.0));
        return b;
    }
}
