#include "iop_sysmem.h"
#include "iop_sysclib.h"

#include <cstdio>
#include <cstdlib>
#include <string>

#include "../core/iop_cpu.h"
#include "../core/iop_memory.h"
#include "ps2x/iop/iop_host.h"

#include <string>

namespace ps2x::iop::detail
{
    IopSysmem::IopSysmem(IopHost &host, IopMemory &memory) noexcept
        : m_host(host), m_memory(memory)
    {
    }

    bool IopSysmem::dispatchImport(uint16_t ordinal, IopCpuState &cpu)
    {
        const uint32_t a0 = cpu.gpr[4];
        const uint32_t a1 = cpu.gpr[5];
        const uint32_t a2 = cpu.gpr[6];
        const auto setV0 = [&](uint32_t value)
        {
            cpu.gpr[2] = value;
        };

        switch (ordinal)
        {
        case 4: // AllocSysMemory
        {
            const uint32_t address = a0 == 2u
                                         ? m_memory.allocate(a1, 16u, a2)
                                         : m_memory.allocate(a1, 16u);
            if (address == 0u) // [gta-recomp] diagnose IOP heap exhaustion
            {
                m_host.log(LogLevel::Warning, "[IOP] AllocSysMemory(mode=" + std::to_string(a0) + ", size=0x" +
                                                  [](uint32_t v) { char b[16]; std::snprintf(b, sizeof(b), "%x", v); return std::string(b); }(a1) +
                                                  ") failed, max free=0x" +
                                                  [](uint32_t v) { char b[16]; std::snprintf(b, sizeof(b), "%x", v); return std::string(b); }(m_memory.maxFreeMemory()));
            }
            static const bool trace = std::getenv("PS2X_TRACE_IOP_HEAP") != nullptr; // [sa]
            if (trace)
                std::fprintf(stderr, "[iop-heap] %x at %x: %u free, largest %u\n", a1, address, m_memory.totalFreeMemory(), m_memory.maxFreeMemory());
            setV0(address);
            return true;
        }
        case 5: // FreeSysMemory
            setV0(m_memory.freeAllocation(a0) ? 0u : 0xFFFFFFFFu);
            return true;
        case 6: // QueryMemSize
            setV0(IopMemory::RamSize);
            return true;
        case 7: // QueryMaxFreeMemSize
            setV0(m_memory.maxFreeMemory());
            return true;
        case 8: // QueryTotalFreeMemSize
            setV0(m_memory.totalFreeMemory());
            return true;
        case 9: // QueryBlockTopAddress
            if (const auto block = m_memory.allocationContaining(a0))
                setV0(block->address);
            else
                setV0(0u);
            return true;
        case 10: // QueryBlockSize
            if (const auto block = m_memory.allocationContaining(a0))
                setV0(block->size);
            else
                setV0(0xFFFFFFFFu);
            return true;
        case 14: // Kprintf
        {
            const std::string format = formatGuestCall(m_memory, cpu); // [sa]
            m_host.log(LogLevel::Info, std::string("[IOP Kprintf] ") + format);
            setV0(static_cast<uint32_t>(format.size()));
            return true;
        }
        case 15:
            setV0(0u);
            return true;
        default:
            return false;
        }
    }
}
