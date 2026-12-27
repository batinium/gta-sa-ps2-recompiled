#pragma once

#include <array>
#include <cstdint>
#include "ps2x/iop/iop_host.h"
#include <string>
#include <vector>

namespace ps2x::iop::detail
{
    struct IopCpuState;
    struct IopImportCall;
    class IopImportRegistry;
    class IopGuestExecutor;
    class IopMemory;

    class IopIoman
    {
    public:
        // [gta-recomp] Read-only handles belong to the IOP instance.
        IopIoman(IopHost &host, IopMemory &memory) noexcept;
        ~IopIoman();
        IopIoman(const IopIoman &) = delete;
        IopIoman &operator=(const IopIoman &) = delete;

        void reset();
        [[nodiscard]] bool dispatchImport(const IopImportCall &call, const IopImportRegistry &imports,
                                      IopCpuState &cpu, IopGuestExecutor &executor);

    private:
        struct Device
        {
            uint32_t address = 0u;
            uint32_t gp = 0u;
            std::string name;
        };

        struct DiscFile
        {
            uint64_t handle = 0;
            uint32_t length = 0;
            uint32_t offset = 0;
        };

        std::array<DiscFile, 32> m_files{};
        IopHost &m_host;
        IopMemory &m_memory;
        std::vector<Device> m_devices;
    };
}
