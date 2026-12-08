// The launcher's native saves code (launcher/model/saves_native.h) as a command line, for tools/saves_native_check.py:
//   saves_native_cli DATA_DIR COMMAND [ARGS...]   prints the answer's JSON on one line; a failure prints {"error": ..., "message": ...}
#include "model/saves_native.h"

#include <cstdio>
#include <string>
#include <vector>

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: saves_native_cli DATA_DIR COMMAND [ARGS...]\n");
        return 2;
    }
    std::vector<std::string> args(argv + 2, argv + argc);
    const auto out = launcher::savesnative::run(std::filesystem::path(argv[1]), args);
    if (!out.ok)
    {
        std::printf("{\"error\": \"%s\", \"message\": \"%s\"}\n", out.errorCode.c_str(), out.errorMessage.c_str());
        return 1;
    }
    std::printf("%s\n", out.json.c_str());
    return 0;
}
