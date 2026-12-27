#pragma once

#include <functional>
#include <string>

#include <cstdint>

namespace ps2x::iop::detail
{
    struct IopCpuState;
    class IopMemory;

    std::string formatGuest(const IopMemory &memory, const std::string &format, const std::function<uint32_t()> &nextArg); // [gta-recomp]
    // [sa] The text of a printf(format, ...) whose format is in $a0: the values are in $a1 to $a3, then on the caller's stack from sp + 16
    std::string formatGuestCall(const IopMemory &memory, const IopCpuState &cpu);

    class IopSysclib
    {
    public:
        explicit IopSysclib(IopMemory &memory) noexcept;

        [[nodiscard]] bool dispatchImport(uint16_t ordinal, IopCpuState &cpu);

    private:
        IopMemory &m_memory;
    };
}
