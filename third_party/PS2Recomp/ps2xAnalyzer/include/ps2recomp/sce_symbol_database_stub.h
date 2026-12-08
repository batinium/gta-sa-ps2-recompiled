#ifndef PS2RECOMP_SCE_SYMBOL_DATABASE_STUB_H
#define PS2RECOMP_SCE_SYMBOL_DATABASE_STUB_H

// [sa] Stand-in for the Sony symbol table, which is not bundled (PS2X_WITH_SCE_SYMBOLS=OFF).
// Same names as the real data header; the chunk lists are empty and the scanner reports kNotBundled.

#include <string_view>

namespace ps2recomp::sce_symbol_database
{
    inline constexpr bool kBundled = false;
    inline constexpr const char *kNotBundled =
        "symbol database not bundled; generate your own from your own SDK (see docs/ANALYZER_SYMBOLS.md)";
    inline constexpr std::string_view kSymbolsJsonChunks[] = {std::string_view{}};
    inline constexpr std::string_view kTreeJsonChunks[] = {std::string_view{}};
}

#endif // PS2RECOMP_SCE_SYMBOL_DATABASE_STUB_H
