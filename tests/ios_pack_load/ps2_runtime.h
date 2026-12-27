// Synthetic runtime interface for the host loader check. No game code is linked.
#pragma once

#include <cstdint>

struct PS2Runtime
{
    using RecompiledFunction = void (*)();
};

void ps2xAttachGameTable(PS2Runtime::RecompiledFunction *table, uint32_t base, uint32_t end, uint32_t slots);
