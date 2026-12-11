// save_convert_cli inspect|pc2ps2|ps22pc FILE : one line of JSON-like text on stdout, exit 0 when the save was converted
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "model/save_convert.h"

using namespace launcher::saveconvert;

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    std::ifstream f(argv[2], std::ios::binary);
    std::vector<uint8_t> in((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const std::string cmd = argv[1];
    if (cmd == "inspect")
    {
        const Info i = inspectSave(in);
        std::printf("{\"kind\":%d,\"version\":%u,\"title\":\"%s\",\"checksumOk\":%d,\"blocks\":%d,\"globalSpace\":%u}\n", static_cast<int>(i.kind),
                    i.version, i.title.c_str(), i.checksumOk ? 1 : 0, i.blocks, i.globalSpace);
        return 0;
    }
    std::vector<uint8_t> out;
    Report r;
    const bool ok = cmd == "pc2ps2" ? pcToPs2(in, out, r) : ps2ToPc(in, out, r);
    std::printf("{\"ok\":%d,\"out\":%zu,\"kept\":%zu,\"dropped\":%zu,\"message\":\"%s\"}\n", ok ? 1 : 0, out.size(), r.kept.size(), r.dropped.size(),
                r.message.c_str());
    return ok ? 0 : 1;
}
