// Game processes checkpoint their own time. The launcher only reads it.
#pragma once

#include <filesystem>

namespace core::playtime
{
    void countIn(const std::filesystem::path &dataDir, const char *gameId, bool readOnly);
    void shutdown(); // checkpoint the final interval and join the writer
}
