#include "iop_compat_test_support.h"
#include "emulator/imports/iop_ioman.h"
#include "emulator/core/iop_cpu.h"
#include "emulator/core/iop_kernel.h"
#include "emulator/core/iop_memory.h"
#include "emulator/imports/iop_cdvd.h"
#include "emulator/imports/iop_imports.h"
#include "emulator/imports/iop_loadcore.h"
#include "emulator/imports/iop_stdio.h"
#include "emulator/imports/iop_timrman.h"
#include "emulator/services/iop_rpc.h"
#include "ps2x/iop/iop_host.h"

#include <cstdint>
#include <chrono>
#include <cstring>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <string>
#include <string_view>

namespace
{
    using namespace ps2x::iop;
    using namespace ps2x::iop::detail;

    constexpr uint32_t kExportMagic = 0x41C00000u;
    constexpr int32_t kLibraryNotFound = -213;
    constexpr int32_t kIllegalLibrary = -214;

    class NullHost : public IopHost
    {
    public:
        bool readGuest(uint32_t, void *, size_t) const override { return false; }
        bool writeGuest(uint32_t, const void *, size_t) override { return false; }
        bool zeroGuest(uint32_t, size_t) override { return false; }
        bool normalizeGuestAddress(uint32_t, uint32_t &) const override { return false; }
        uint32_t allocateIopHandle(IopHandleKind) override { return 1u; }
        uint32_t allocateGuest(uint32_t, uint32_t) override { return 0u; }
        void freeGuest(uint32_t) override {}
        void audioCommand(uint32_t, uint32_t, GuestBuffer, GuestBuffer) override {}
        std::string hostPath(HostPathKind) const override { return {}; }
        std::string translateGuestPath(std::string_view path) const override { return std::string(path); }
        uint64_t openHostFile(std::string_view) override { return 0u; }
        bool hostFileSize(uint64_t, uint64_t &) const override { return false; }
        bool readHostFile(uint64_t, uint64_t, void *, size_t, size_t &) override { return false; }
        void closeHostFile(uint64_t) override {}
        int32_t memoryCard(const MemoryCardRequest &) override { return 0; }
        bool hasGuestFunction(uint32_t) const override { return false; }
        bool invokeGuestFunction(uint64_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *) override { return false; }
        void log(LogLevel, std::string_view) override {}
    };

    class CdRootHost final : public NullHost
    {
    public:
        explicit CdRootHost(std::filesystem::path rootPath)
            : root(std::move(rootPath))
        {
        }

        std::string hostPath(HostPathKind kind) const override
        {
            return kind == HostPathKind::CdRoot ? root.string() : std::string{};
        }

    private:
        std::filesystem::path root;
    };

    class RecordingExecutor final : public IopGuestExecutor
    {
    public:
        uint32_t executeGuestFunction(uint32_t address,
                                      uint32_t a0,
                                      uint32_t a1,
                                      uint32_t,
                                      uint32_t,
                                      uint32_t gp) override
        {
            ++calls;
            lastAddress = address;
            lastArgument = a0;
            lastUser = a1; // [gta-recomp]
            lastGp = gp;
            return callbackResult;
        }

        uint32_t callbackResult = 0u;
        uint32_t calls = 0u;
        uint32_t lastAddress = 0u;
        uint32_t lastArgument = 0u;
        uint32_t lastGp = 0u;
        uint32_t lastUser = 0u;
    };

    bool expect(bool condition, std::string_view message)
    {
        if (condition)
            return true;
        std::cerr << "FAIL: " << message << '\n';
        return false;
    }

    // [gta-recomp] A command callback belongs to the registering IOP module.
    bool testSifCommandDelivery()
    {
        NullHost host;
        IopMemory memory;
        IopKernel kernel(memory);
        IopRpcBridge rpc(host, memory, kernel);
        RecordingExecutor executor;
        IopCpuState cpu{};
        cpu.gpr[4] = 0;
        cpu.gpr[5] = memory.allocate(16);
        cpu.gpr[6] = 0x9900;
        cpu.gpr[28] = 0x18000;
        if (!rpc.dispatchSifCmdImport(10, cpu))
            return false;
        SifTransfer packet{SifTransferKind::Command, SifTransferPhase::AfterCopy, 0, memory.allocate(48), 48};
        memory.write32(packet.destinationAddress, 48);
        memory.write32(packet.destinationAddress + 8, 0);
        rpc.onSifTransfer(packet, executor);
        if (!expect(executor.calls == 1 && executor.lastAddress == cpu.gpr[5] &&
                    executor.lastArgument == packet.destinationAddress && executor.lastUser == cpu.gpr[6] &&
                    executor.lastGp == cpu.gpr[28], "SIF handler receives packet, registration argument and gp"))
            return false;
        packet.size = 16;
        rpc.onSifTransfer(packet, executor);
        packet.size = 48;
        packet.phase = SifTransferPhase::BeforeCopy;
        rpc.onSifTransfer(packet, executor);
        packet.phase = SifTransferPhase::AfterCopy;
        rpc.removeServersInRange(cpu.gpr[5], 4);
        rpc.onSifTransfer(packet, executor);
        if (!rpc.dispatchSifCmdImport(10, cpu) || !rpc.dispatchSifCmdImport(11, cpu))
            return false;
        rpc.onSifTransfer(packet, executor);
        return expect(executor.calls == 1, "ignore malformed, premature and unregistered commands");
    }

    bool testLoadcoreRebootLibraryMode()
    {
        IopMemory memory;
        IopImportRegistry imports(memory);
        IopLoadcore loadcore(memory, imports);

        IopCpuState cpu{};
        cpu.gpr[4] = 0u;
        cpu.gpr[5] = 2u;
        if (!expect(loadcore.dispatchImport(27u, cpu), "loadcore:27 was not handled") ||
            !expect(static_cast<int32_t>(cpu.gpr[2]) == kIllegalLibrary,
                    "loadcore:27 did not reject a null export table"))
            return false;

        constexpr uint32_t table = 0x1000u;
        memory.write32(table, kExportMagic);
        memory.write16(table + 8u, 0x0101u);
        memory.write16(table + 10u, 0x1234u);
        const char name[8] = {'t', 'e', 's', 't', 'l', 'i', 'b', '\0'};
        (void)memory.writeRam(table + 12u, name, sizeof(name));
        memory.write32(table + 20u, 0u);

        cpu = {};
        cpu.gpr[4] = table;
        cpu.gpr[5] = 2u;
        if (!expect(loadcore.dispatchImport(27u, cpu), "loadcore:27 rejected a valid export table") ||
            !expect(cpu.gpr[2] == 0u, "loadcore:27 returned an error for a valid export table") ||
            !expect(memory.read16(table + 10u) == 0x1232u,
                    "loadcore:27 did not replace only export mode bits 1 and 2"))
            return false;

        constexpr uint32_t invalidTable = 0x1100u;
        memory.write32(invalidTable, 0xDEADBEEFu);
        cpu = {};
        cpu.gpr[4] = invalidTable;
        cpu.gpr[5] = 6u;
        if (!expect(loadcore.dispatchImport(27u, cpu), "loadcore:27 did not consume an invalid-table call") ||
            !expect(static_cast<int32_t>(cpu.gpr[2]) == kLibraryNotFound,
                    "loadcore:27 returned the wrong invalid-table error"))
            return false;

        if (!expect(imports.registerExportTable(table), "test export table did not register"))
            return false;
        memory.write32(table, 0u);
        cpu = {};
        cpu.gpr[4] = table;
        cpu.gpr[5] = 6u;
        return expect(loadcore.dispatchImport(27u, cpu), "loadcore:27 rejected a registered table") &&
               expect(cpu.gpr[2] == 0u, "loadcore:27 returned an error for a registered table") &&
               expect(memory.read16(table + 10u) == 0x1236u,
                      "loadcore:27 did not update a registered table's mode");
    }

    bool pollEvent(IopKernel &kernel, int eventId, uint32_t bits, uint32_t resultAddress, int32_t expected)
    {
        IopCpuState cpu{};
        cpu.gpr[4] = static_cast<uint32_t>(eventId);
        cpu.gpr[5] = bits;
        cpu.gpr[6] = 0u; // WEF_AND
        cpu.gpr[7] = resultAddress;
        return expect(kernel.dispatchEventImport(11u, cpu), "PollEventFlag was not handled") &&
               expect(static_cast<int32_t>(cpu.gpr[2]) == expected, "PollEventFlag returned an unexpected result");
    }

    bool testCdvdSpecialControl()
    {
        NullHost host;
        IopMemory memory;
        IopKernel kernel(memory);
        kernel.reset();
        IopCdvd cdvd(host, memory, kernel);
        cdvd.reset();

        constexpr uint32_t param = 0x2000u;
        constexpr uint32_t eventResult = 0x2010u;
        IopCpuState cpu{};
        cpu.gpr[4] = static_cast<uint32_t>(-11); // sceCdSC: return cdvdman interrupt event flag
        cpu.gpr[5] = param;
        if (!expect(cdvd.dispatchImport(50u, cpu), "cdvdman:50 was not handled") ||
            !expect(static_cast<int32_t>(cpu.gpr[2]) > 0, "sceCdSC(-11) did not return a valid event flag"))
            return false;
        const int eventId = static_cast<int>(cpu.gpr[2]);

        if (!pollEvent(kernel, eventId, 0x29u, eventResult, 0) ||
            !expect(memory.read32(eventResult) == 0x29u, "cdvdman event flag did not start with bits 0x29"))
            return false;

        IopCpuState clear{};
        clear.gpr[4] = static_cast<uint32_t>(eventId);
        clear.gpr[5] = ~0x29u;
        if (!expect(kernel.dispatchEventImport(8u, clear), "ClearEventFlag was not handled") ||
            !pollEvent(kernel, eventId, 0x29u, eventResult, -418))
            return false;

        cpu = {};
        cpu.gpr[4] = 0x12345u;
        if (!expect(cdvd.dispatchImport(7u, cpu), "sceCdSeek was not handled") ||
            !pollEvent(kernel, eventId, 0x29u, eventResult, 0))
            return false;

        memory.write8(param, 0x30u);
        cpu = {};
        cpu.gpr[4] = static_cast<uint32_t>(-2);
        cpu.gpr[5] = param;
        if (!expect(cdvd.dispatchImport(50u, cpu), "sceCdSC(-2) was not handled") ||
            !expect(cpu.gpr[2] == 0x30u, "sceCdSC(-2) did not store the low-byte error"))
            return false;

        memory.write32(param, 0u);
        cpu = {};
        cpu.gpr[4] = static_cast<uint32_t>(-1);
        cpu.gpr[5] = param;
        if (!expect(cdvd.dispatchImport(50u, cpu), "sceCdSC(-1) was not handled") ||
            !expect(cpu.gpr[2] == 0u, "sceCdSC(-1) returned the wrong initial stream state") ||
            !expect(memory.read32(param) == 0x30u, "sceCdSC(-1) did not publish the last error"))
            return false;

        cpu = {};
        cpu.gpr[4] = 2u;
        cpu.gpr[5] = param;
        if (!expect(cdvd.dispatchImport(50u, cpu), "sceCdSC(2) was not handled") ||
            !expect(cpu.gpr[2] == 2u, "sceCdSC(2) did not update the stream state"))
            return false;

        cpu = {};
        cpu.gpr[4] = static_cast<uint32_t>(-1);
        cpu.gpr[5] = param;
        return expect(cdvd.dispatchImport(50u, cpu), "second sceCdSC(-1) was not handled") &&
               expect(cpu.gpr[2] == 2u, "sceCdSC(-1) did not preserve the stream state");
    }

    bool testCdvdSearchFile()
    {
        const auto suffix = std::to_string(
            static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count()));
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() / ("ps2x-iop-cdvd-search-" + suffix);
        const std::filesystem::path movieDirectory = root / "MOVIE";
        const std::filesystem::path moviePath = movieDirectory / "OPENING.PSS";
        std::error_code error;
        std::filesystem::create_directories(movieDirectory, error);
        if (!expect(!error, "could not create the temporary CD root"))
            return false;
        {
            std::ofstream movie(moviePath, std::ios::binary);
            movie.write("PSS!", 4);
        }

        CdRootHost host(root);
        IopMemory memory;
        IopKernel kernel(memory);
        kernel.reset();
        IopCdvd cdvd(host, memory, kernel);
        cdvd.reset();

        constexpr uint32_t resultAddress = 0x2400u;
        constexpr uint32_t pathAddress = 0x2480u;
        const char path[] = "cdrom0:\\movie\\opening.pss;1";
        (void)memory.writeRam(pathAddress, path, sizeof(path));

        IopCpuState cpu{};
        cpu.gpr[4] = resultAddress;
        cpu.gpr[5] = pathAddress;
        const bool handled = cdvd.dispatchImport(10u, cpu);
        const bool passed =
            expect(handled, "cdvdman:10 was not handled") &&
            expect(cpu.gpr[2] == 1u, "sceCdSearchFile did not find a case-insensitive ISO path") &&
            expect(memory.read32(resultAddress) >= 20u, "sceCdSearchFile returned an invalid LSN") &&
            expect(memory.read32(resultAddress + 4u) == 4u, "sceCdSearchFile returned the wrong size") &&
            expect(memory.readString(resultAddress + 8u, 16u) == "OPENING.PSS",
                   "sceCdSearchFile returned the wrong file name");

        std::filesystem::remove_all(root, error);
        return passed;
    }

    bool testTimrmanPeriodicCallback()
    {
        IopTimrman timrman;
        timrman.reset();
        IopCpuState cpu{};

        cpu.gpr[4] = 1u; // SYSCLK
        cpu.gpr[5] = 32u;
        cpu.gpr[6] = 1u;
        if (!expect(timrman.dispatchImport(4u, cpu, 100u), "AllocHardTimer was not handled") ||
            !expect(static_cast<int32_t>(cpu.gpr[2]) > 0, "AllocHardTimer did not allocate a 32-bit timer"))
            return false;
        const uint32_t timerId = cpu.gpr[2];

        cpu = {};
        cpu.gpr[4] = timerId;
        cpu.gpr[5] = 100u;
        cpu.gpr[6] = 0x12340u;
        cpu.gpr[7] = 0x45670u;
        cpu.gpr[28] = 0x89AB0u;
        if (!expect(timrman.dispatchImport(20u, cpu, 100u), "SetTimerHandler was not handled") ||
            !expect(cpu.gpr[2] == 0u, "SetTimerHandler failed"))
            return false;

        cpu = {};
        cpu.gpr[4] = timerId;
        cpu.gpr[5] = 1u;
        cpu.gpr[6] = 0u;
        cpu.gpr[7] = 1u;
        if (!expect(timrman.dispatchImport(22u, cpu, 100u), "SetupHardTimer was not handled") ||
            !expect(cpu.gpr[2] == 0u, "SetupHardTimer failed"))
            return false;

        cpu = {};
        cpu.gpr[4] = timerId;
        if (!expect(timrman.dispatchImport(23u, cpu, 100u), "StartHardTimer was not handled") ||
            !expect(cpu.gpr[2] == 0u, "StartHardTimer failed") ||
            !expect(timrman.nextEventCycle(1000u) == 200u, "timer compare was scheduled at the wrong cycle"))
            return false;

        RecordingExecutor executor;
        executor.callbackResult = 100u;
        timrman.serviceDue(199u, executor);
        if (!expect(executor.calls == 0u, "timer callback ran too early"))
            return false;
        timrman.serviceDue(200u, executor);
        return expect(executor.calls == 1u, "timer callback did not run") &&
               expect(executor.lastAddress == 0x12340u, "timer called the wrong handler") &&
               expect(executor.lastArgument == 0x45670u, "timer passed the wrong common argument") &&
               expect(executor.lastGp == 0x89AB0u, "timer callback lost the registering module GP") &&
               expect(timrman.nextEventCycle(1000u) == 300u, "timer callback return did not rearm compare");
    }

    // [sa] A thread whose slice is interrupted by another's (an interrupt or handler in the middle of it) is the running one again after it
    bool testNestedSlice()
    {
        IopMemory memory;
        IopKernel kernel(memory);
        kernel.reset();
        constexpr uint32_t descriptor = 0x2400u;
        const auto start = [&](uint32_t priority)
        {
            const uint32_t words[5] = {0x02000000u, 0u, 0x3000u, 0x400u, priority};
            (void)memory.writeRam(descriptor, words, sizeof(words));
            IopCpuState cpu{};
            cpu.gpr[4] = descriptor;
            (void)kernel.dispatchThreadImport(4u, cpu, 0u);
            cpu.gpr[4] = cpu.gpr[2];
            (void)kernel.dispatchThreadImport(6u, cpu, 0u);
        };
        start(40u);
        IopThread *outer = kernel.beginNextReady(0u);
        start(20u);
        IopThread *inner = kernel.beginNextReady(0u);
        if (!expect(outer != nullptr && inner != nullptr && inner != outer, "the second thread got no slice inside the first one's"))
            return false;
        kernel.endTimeslice(*inner, 0xFFFFFFFCu);
        if (!expect(kernel.isThreadCpu(outer->cpu), "after the inner slice the outer thread is not the running one"))
            return false;
        kernel.endTimeslice(*outer, 0xFFFFFFFCu);
        return expect(!kernel.isThreadCpu(outer->cpu) && !kernel.isThreadCpu(inner->cpu), "a thread still counts as running after all slices");
    }

    class LogHost final : public NullHost
    {
    public:
        void log(LogLevel, std::string_view text) override { last = text; }
        std::string last;
    };

    // [gta-recomp] A stream may seek relative to the end and read a partial final block.
    bool testDiscStream()
    {
        iop_test::Host host;
        host.file = {1, 2, 3, 4};
        IopMemory memory;
        RecordingExecutor executor;
        IopIoman io(host, memory);
        IopImportRegistry imports(memory);
        IopCpuState cpu{};
        const auto call = [&](uint16_t op, uint32_t fd, uint32_t arg, uint32_t count) {
            cpu.gpr[4] = fd;
            cpu.gpr[5] = arg;
            cpu.gpr[6] = count;
            return io.dispatchImport({"ioman", op, 0x104}, imports, cpu, executor) ? static_cast<int32_t>(cpu.gpr[2]) : -2;
        };
        const char name[] = "cdrom0:/TEST.BIN;1";
        (void)memory.writeRam(0x2000, name, sizeof(name));
        constexpr uint32_t table = 0x1000;
        memory.write32(table, kExportMagic);
        memory.write16(table + 8, 0x104);
        (void)memory.writeRam(table + 12, "ioman", 6);
        for (uint32_t i = 0; i <= 8; ++i)
            memory.write32(table + 20 + 4 * i, 0x3000 + 4 * i);
        if (!expect(imports.registerExportTable(table) && call(4, 0x2000, 1, 0) == -2 &&
                    call(6, 3, 0x2200, 1) == -2 && call(8, 3, 0, 0) == -2 && call(5, 3, 0, 0) == -2 &&
                    imports.releaseExportTable(table), "guest file exports take priority"))
            return false;
        const int fd = call(4, 0x2000, 1, 0);
        const char other[] = "mc0:/SAVE";
        (void)memory.writeRam(0x2100, other, sizeof(other));
        return expect(call(4, 0x2100, 1, 0) == -2, "leave memory cards to their driver") &&
               expect(fd >= 3 && call(4, 0x2000, 2, 0) == -1, "disc access mode") &&
               expect(call(8, fd, -2, 2) == 2 && call(8, fd, -3, 1) == -1, "signed seek") &&
               expect(call(6, fd, IopMemory::RamSize - 1, 8) == -1, "destination bounds") &&
               expect(call(6, fd, 0x2200, 8) == 2 && memory.read16(0x2200) == 0x0403, "partial read") &&
               expect(call(6, fd, 0x2200, 8) == 0 && call(5, fd, 0, 0) == 0, "EOF and close") &&
               expect(call(6, fd, 0x2200, 8) == -1, "closed descriptor");
    }

    // [sa] printf's line in the log has its values: three from registers, the rest from the caller's stack
    bool testPrintfValues()
    {
        IopMemory memory;
        LogHost host;
        IopStdio stdio(host, memory);
        constexpr uint32_t format = 0x2000u, name = 0x2100u, stack = 0x3000u, fourth = 42u, fifth = 7u;
        const char formatText[] = "%s in %d of %x: %d%% %d\n", nameText[] = "Step_Snow";
        (void)memory.writeRam(format, formatText, sizeof(formatText));
        (void)memory.writeRam(name, nameText, sizeof(nameText));
        (void)memory.writeRam(stack + 16u, &fourth, sizeof(fourth));
        (void)memory.writeRam(stack + 20u, &fifth, sizeof(fifth));
        IopCpuState cpu{};
        cpu.gpr[4] = format;
        cpu.gpr[5] = name;
        cpu.gpr[6] = static_cast<uint32_t>(-3);
        cpu.gpr[7] = 0xABu;
        cpu.gpr[29] = stack;
        return expect(stdio.dispatchImport(4u, cpu), "printf was not handled") &&
               expect(host.last == "[IOP printf] Step_Snow in -3 of ab: 42% 7\n", "printf's values are wrong in the log") &&
               expect(cpu.gpr[2] == host.last.size() - 13u, "printf returned the wrong length");
    }
}

int main()
{
    if (!testDiscStream() || !testSifCommandDelivery() || !testLoadcoreRebootLibraryMode() || !testCdvdSpecialControl() || !testCdvdSearchFile() ||
        !testTimrmanPeriodicCallback() || !testNestedSlice() || !testPrintfValues())
        return 1;
    std::cout << "ps2xIOP import tests passed\n";
    return 0;
}
