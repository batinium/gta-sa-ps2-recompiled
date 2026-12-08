// [sa] printf into a std::string: THE fmt (cleanup stage 3; was a file-local `std::string fmt(const char *f, ...)` in
// about 20 files). Cap is the size of the char buffer the copy had: longer text is cut to Cap - 1 characters exactly as
// before (1024 in most files; the debug overlay 400, the report 2048, the device report / rig 512).
// Header only, standard library only.
#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <string>

namespace sa_str
{
    // printf into a std::string of at most Cap - 1 characters
    template <size_t Cap = 1024>
    __attribute__((format(printf, 1, 2))) std::string fmt(const char *f, ...)
    {
        char b[Cap];
        va_list ap;
        va_start(ap, f);
        std::vsnprintf(b, sizeof(b), f, ap);
        va_end(ap);
        return b;
    }
}
