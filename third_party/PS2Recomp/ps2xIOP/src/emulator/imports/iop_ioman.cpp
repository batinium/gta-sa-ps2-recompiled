#include "iop_ioman.h"
#include "iop_imports.h"

#include "../core/iop_cpu.h"
#include "../core/iop_memory.h"
#include "../services/iop_rpc.h"

#include "ps2x/iop/ps2_path.h"
#include <algorithm>

namespace ps2x::iop::detail
{
    IopIoman::IopIoman(IopHost &host, IopMemory &memory) noexcept
        : m_host(host), m_memory(memory)
    {
    }

    // [gta-recomp] Close outstanding files on shutdown as well as IOP reboot.
    IopIoman::~IopIoman()
    {
        reset();
    }

    void IopIoman::reset()
    {
        for (auto &file : m_files)
        {
            if (file.handle)
                m_host.closeHostFile(file.handle);
            file = {};
        }
        m_devices.clear();
    }

    bool IopIoman::dispatchImport(const IopImportCall &call, const IopImportRegistry &imports,
                                      IopCpuState &cpu, IopGuestExecutor &executor)
    {
        const auto ordinal = call.ordinal;
        if (ordinal != 20 && ordinal != 21 && imports.resolve(call.library, ordinal, call.version))
            return false;
        constexpr size_t kMaxDevices = 16u;
        const uint32_t a0 = cpu.gpr[4];
        const auto setV0 = [&](uint32_t value)
        {
            cpu.gpr[2] = value;
        };

        switch (ordinal)
        {
        // [gta-recomp] IRX streaming through the same disc mapping as the module loader.
        case 4: // open
        {
            setV0(UINT32_MAX);
            if (!a0)
                return true;
            const auto name = m_memory.readString(a0, 512);
            auto path = parsePs2Path(name);
            if (path.device != Ps2PathDevice::Cdrom)
                return false;
            if ((cpu.gpr[5] & 3u) != 1u || name.size() == 512 || path.path.empty())
                return true;
            while (path.path.starts_with("./"))
                path.path.erase(0, 2);
            for (uint32_t fd = 3; fd < m_files.size(); ++fd)
            {
                if (m_files[fd].handle)
                    continue;
                const auto mapped = m_host.translateGuestPath("cdrom0:/" + path.path);
                if (mapped.empty())
                {
                    m_host.log(LogLevel::Warning, "[IOP] missing disc file " + path.path);
                    return true;
                }
                const auto handle = m_host.openHostFile(mapped);
                if (!handle)
                    return true;
                uint64_t size = 0;
                if (!m_host.hostFileSize(handle, size) || size > UINT32_MAX)
                {
                    m_host.closeHostFile(handle);
                    return true;
                }
                m_files[fd] = {handle, static_cast<uint32_t>(size), 0};
                setV0(fd);
                return true;
            }
            return true;
        }
        case 5: // close
        case 6: // read
        case 8: // lseek
        {
            setV0(UINT32_MAX);
            if (a0 >= m_files.size() || !m_files[a0].handle)
                return true;
            auto &file = m_files[a0];
            const uint32_t arg = cpu.gpr[5], count = cpu.gpr[6];
            if (ordinal == 5)
            {
                m_host.closeHostFile(file.handle);
                file = {};
                setV0(0);
            }
            else if (ordinal == 8)
            {
                const int64_t base = count == 0 ? 0 : count == 1 ? file.offset : file.length;
                const auto next = base + static_cast<int32_t>(arg);
                if (count <= 2 && next >= 0 && next <= INT32_MAX)
                    setV0(file.offset = static_cast<uint32_t>(next));
            }
            else
            {
                const auto size = std::min(count, file.length - std::min(file.offset, file.length));
                if (!size)
                {
                    setV0(0);
                    return true;
                }
                if (!arg || size > IopMemory::RamSize || IopMemory::physicalAddress(arg) > IopMemory::RamSize - size)
                    return true;
                std::vector<uint8_t> data(size);
                size_t got = 0;
                if (m_host.readHostFile(file.handle, file.offset, data.data(), size, got) && got <= size &&
                    m_memory.writeRam(arg, data.data(), got))
                {
                    file.offset += static_cast<uint32_t>(got);
                    setV0(static_cast<uint32_t>(got));
                }
            }
            return true;
        }
        case 20: // AddDrv
        {
            if (a0 == 0u || m_devices.size() >= kMaxDevices)
            {
                setV0(0xFFFFFFFFu);
                return true;
            }

            const uint32_t nameAddress = m_memory.read32(a0);
            const uint32_t operations = m_memory.read32(a0 + 16u);
            const std::string name = m_memory.readString(nameAddress, 64u);
            if (nameAddress == 0u || operations == 0u || name.empty())
            {
                setV0(0xFFFFFFFFu);
                return true;
            }

            m_devices.push_back({a0, cpu.gpr[28], name});
            const uint32_t init = m_memory.read32(operations);
            if (init != 0u)
            {
                const int32_t result = static_cast<int32_t>(
                    executor.executeGuestFunction(init, a0, 0u, 0u, 0u, cpu.gpr[28]));
                if (result < 0)
                {
                    m_devices.pop_back();
                    setV0(0xFFFFFFFFu);
                    return true;
                }
            }

            setV0(0u);
            return true;
        }
        case 21: // DelDrv
        {
            const std::string name = m_memory.readString(a0, 64u);
            const auto device = std::find_if(
                m_devices.begin(), m_devices.end(),
                [&](const Device &candidate)
                { return candidate.name == name; });
            if (device == m_devices.end())
            {
                setV0(0xFFFFFFFFu);
                return true;
            }

            const uint32_t operations = m_memory.read32(device->address + 16u);
            const uint32_t deinit = operations != 0u ? m_memory.read32(operations + 4u) : 0u;
            if (deinit != 0u)
                (void)executor.executeGuestFunction(deinit, device->address, 0u, 0u, 0u, device->gp);
            m_devices.erase(device);
            setV0(0u);
            return true;
        }
        default:
            return false;
        }
    }
}
