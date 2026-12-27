// The Windows Python search, using empty files as stand-ins. No interpreter is run.
#include "model/python_search.h"

#include <cstdio>
#include <fstream>

namespace fs = std::filesystem;
using namespace launcher::python_search;

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const fs::path base = fs::u8path(argv[1]);
    const fs::path exe = base / "download", clone = base / "clone";
    fs::create_directories(exe / "python");
    fs::create_directories(clone / "python");
    std::ofstream(exe / "python" / "python.exe").put('x');
    std::ofstream(clone / "python" / "python.exe").put('x');
    int failed = 0;
    auto check = [&](bool ok, const char *what) {
        std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
        failed += !ok;
    };
    const auto packaged = carried(exe, {});
    check(packaged.size() == 1 && packaged[0] == exe / "python" / "python.exe", "packaged exe beside source, before source sync");
    const auto flat = carried(clone, clone);
    check(flat.size() == 1 && flat[0] == clone / "python" / "python.exe", "flat clone, no duplicate");
    const auto both = carried(exe, clone);
    check(both.size() == 2 && both[0] == exe / "python" / "python.exe" && both[1] == clone / "python" / "python.exe",
          "carried executable first, clone second");
    check(carried(base / "missing", {}).empty(), "missing Python falls through to installed candidates");
    check(storeAlias("C:\\Sandbox\\AppData\\Local\\Microsoft\\WINDOWSAPPS\\python.exe") &&
          !storeAlias("C:\\Python312\\python.exe"), "ignore Store aliases regardless of case");
    return failed ? 1 : 0;
}
