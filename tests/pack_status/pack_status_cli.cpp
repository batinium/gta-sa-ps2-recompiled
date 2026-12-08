// The launcher's game pack code (launcher/model/pack_status.h) as a command line, for tools/pack_status_check.py:
//   pack_status_cli inspect PACK_DIR [deep]        what is installed
//   pack_status_cli verify FILE                    a .sapack, checked and not installed
//   pack_status_cli import FILE PACK_DIR           the portable importer
//   pack_status_cli import-fd FILE PACK_DIR        the same through a descriptor the way a picker hands one over
// The expected interface id is SA_PACK_ABI from the environment; prints one line of JSON.
#include "model/pack_status.h"

#include "core/i18n.h"

#include <cstdio>
#include <cstring>
#include <string>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

// the launcher's languages are built in by CMake; this driver has none (the English text is the key)
namespace i18n
{
    const EmbeddedLang kEmbedded[] = {{""}};
    const int kEmbeddedCount = 0;
}

namespace
{
    std::string esc(const std::string &s)
    {
        std::string o;
        for (char c : s)
            o += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
        return o;
    }

    void print(const launcher::pack::Status &s, bool ok)
    {
        using launcher::pack::State;
        const char *state = s.state == State::None ? "none" : s.state == State::Ready ? "ready" : s.state == State::Old ? "old" : "bad";
        std::printf("{\"ok\": %s, \"state\": \"%s\", \"code\": \"%s\", \"size\": %llu, \"verified\": %s, \"source\": \"%s\", "
                    "\"line\": \"%s\", \"help\": \"%s\", \"reason\": \"%s\"}\n",
                    ok ? "true" : "false", state, s.code.c_str(), static_cast<unsigned long long>(s.size), s.verified ? "true" : "false",
                    esc(s.source).c_str(), esc(launcher::pack::line(s)).c_str(), esc(launcher::pack::help(s)).c_str(),
                    esc(launcher::pack::reason(s)).c_str());
    }
}

int main(int argc, char **argv)
{
    namespace pk = launcher::pack;
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: pack_status_cli inspect|verify|import|import-fd ...\n");
        return 2;
    }
    const std::string cmd = argv[1];
    if (cmd == "inspect")
    {
        const bool deep = argc > 3 && std::strcmp(argv[3], "deep") == 0;
        const pk::Status s = pk::inspect(argv[2], pk::expected(), deep);
        print(s, s.ready());
        return 0;
    }
    if (cmd == "verify" || cmd == "import" || cmd == "import-fd")
    {
        pk::PackSource source;
        source.path = argv[2];
        source.name = argv[2];
#ifndef _WIN32
        if (cmd == "import-fd")
            source.fd = ::open(argv[2], O_RDONLY);
#endif
        if (cmd == "verify")
        {
            const pk::Status s = pk::verifyArchive(source, pk::expected());
            print(s, s.ready());
            return 0;
        }
        if (argc < 4)
            return 2;
        const pk::ImportResult r = pk::importer().importPack(source, argv[3], pk::expected());
#ifndef _WIN32
        if (source.fd >= 0)
            ::close(source.fd);
#endif
        print(r.status, r.ok);
        return 0;
    }
    return 2;
}
