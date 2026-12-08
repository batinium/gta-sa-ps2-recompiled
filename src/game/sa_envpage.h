// [sa] F2 > Overrides: the environment switches in env.txt (src/platform/env_file.h, docs/ENV_OVERRIDES.md), one row each for the
// switches that matter to players (memory, texture arena, mod drawing, menu). A row's "Default" removes the line from the file;
// other lines of the file stay as they are. Changes apply at the next start.
#pragma once

#include <filesystem>

namespace gtasa::envpage
{
    // After platform::applyEnvFile, with the file's path. Registers the page's rows (transient: they live in env.txt, not sa.ini).
    void registerSettings(const std::filesystem::path &envFile);
}
