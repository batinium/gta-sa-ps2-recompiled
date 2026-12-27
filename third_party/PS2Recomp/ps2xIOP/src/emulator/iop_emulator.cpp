#include "iop_emulator.h"
#include <cstdio>
#include <cstdlib>
#include "imports/iop_cdvd.h"
#include "core/iop_cpu.h"
#include "imports/iop_heaplib.h"
#include "imports/iop_imports.h"
#include "imports/iop_intrman.h"
#include "imports/iop_ioman.h"
#include "core/iop_kernel.h"
#include "imports/iop_loadcore.h"
#include "core/iop_memory.h"
#include "core/iop_spu2.h"
#include "services/iop_module_loader.h"
#include "services/iop_rpc.h"
#include "imports/iop_stdio.h"
#include "imports/iop_sysclib.h"
#include "imports/iop_sysmem.h"
#include "imports/iop_timrman.h"
#include "imports/iop_vblank.h"
#include "iop_emulator_const.h"

#include <algorithm>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <utility>

// [gta-recomp] PS2X_TRACE_SPU, read once (getenv in these paths showed up in profiles)
static bool traceSpuEnabled()
{
    static const bool enabled = std::getenv("PS2X_TRACE_SPU") != nullptr;
    return enabled;
}

namespace
{
    // [gta-recomp] a number from the environment, in IOP cycles (`unitCycles` for one of its units)
    uint64_t cyclesFromEnv(const char *name, uint64_t orElse, uint64_t unitCycles)
    {
        const char *e = std::getenv(name);
        char *end = nullptr;
        const uint64_t v = e ? std::strtoull(e, &end, 10) : 0u;
        return (e && end != e ? v : orElse) * unitCycles;
    }
}

namespace ps2x::iop::detail
{
    namespace
    {
        constexpr uint32_t kRamSize = IopMemory::RamSize;
        constexpr uint32_t kKernelHeapBase = IopMemory::HeapBase;
        constexpr uint32_t kKernelHeapLimit = IopMemory::HeapLimit;
        constexpr uint32_t kCallStackBase = kKernelHeapLimit;
        constexpr uint32_t kCallStackLimit = 0x001FFF00u;
        constexpr uint32_t kCallStackSize = 0x2000u;
        constexpr uint32_t kCallStackCapacity = (kCallStackLimit - kCallStackBase) / kCallStackSize;
        constexpr uint64_t kCdvdCompletionCycles = 128u;

        uint32_t physicalAddress(uint32_t address)
        {
            return IopMemory::physicalAddress(address);
        }

        int32_t sign16(uint32_t value)
        {
            return static_cast<int16_t>(value & 0xFFFFu);
        }

        bool iequals(std::string_view lhs, std::string_view rhs)
        {
            if (lhs.size() != rhs.size())
                return false;
            for (size_t i = 0; i < lhs.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(lhs[i])) !=
                    std::tolower(static_cast<unsigned char>(rhs[i])))
                    return false;
            }
            return true;
        }

    }

    class IopEmulator::Impl final : public IopGuestExecutor
    {
    public:
        using CpuState = IopCpuState;

        struct Module
        {
            int id = 0;
            std::string path;
            std::string name;
            uint32_t base = 0;
            uint32_t size = 0;
            uint32_t entry = 0;
            uint32_t gp = 0;
            bool resident = false;
        };

        struct GuestCallback
        {
            uint32_t function = 0;
            uint32_t gp = 0;
        };

        struct ScheduledGuestCallback
        {
            uint32_t function = 0u;
            uint32_t gp = 0u;
            uint32_t argument = 0u;
        };

        struct CallFrame // [gta-recomp] a function run from outside the threads (RPC handler, callback): what waitInCallContext counts
        {
            uint32_t address = 0u, a0 = 0u;
            CallFrame *outer = nullptr;
            uint64_t waited = 0u;
            uint32_t rounds = 0u;
        };

        explicit Impl(IopHost &hostRef)
            : host(hostRef),
              sysmem(host, memory),
              kernel(memory),
              cdvd(host, memory, kernel),
              vblank(kernel),
              rpc(host, memory, kernel),
              sysclib(memory),
              stdio(host, memory),
              heaplib(memory),
              intrman(memory),
              timrman(),
              ioman(host, memory), // [gta-recomp] read-only disc files
              cpuCore(memory),
              imports(memory),
              loadcore(memory, imports)
        {
            memory.setSpu2(&spu2); // [gta-recomp]
            kernel.setCallContextWait([this](uint64_t wakeCycle) { waitInCallContext(wakeCycle); });
            spu2.setSampleSink([this](const int16_t *stereo, uint32_t frames) { host.audioSamples(stereo, frames); });
            reset();
        }

        void reset()
        {
            memory.reset();
            spu2.reset();
            kernel.reset();
            modules.clear();
            imports.reset();
            rpc.reset();
            cdvd.reset();
            intrman.reset();
            timrman.reset();
            ioman.reset();
            pendingDmaInterrupts.clear();
            pendingGuestCallbacks.clear();
            nextModuleId = 1;
            moduleCursor = kModuleLoadBase;
            totalCycles = 0;
            totalInstructions = 0;
            eeCycleCarry = 0;
            activeCpu = nullptr;
            lastError.clear();
            servicingDmaInterrupts = false;
            servicingGuestCallbacks = false;
            callDepth = 0u;
            callFrame = nullptr;
            suspension = {};
            secrMcCommandHandler = {};
            secrMcDevIdHandler = {};
            checkKelfPathCallback = {};
        }

        uint8_t read8(uint32_t address) const
        {
            return memory.read8(address);
        }

        uint16_t read16(uint32_t address) const
        {
            return memory.read16(address);
        }

        uint32_t read32(uint32_t address) const
        {
            return memory.read32(address);
        }

        void write8(uint32_t address, uint8_t value)
        {
            memory.write8(address, value);
            schedulePendingDma();
        }

        void write16(uint32_t address, uint16_t value)
        {
            memory.write16(address, value);
            schedulePendingDma();
        }

        void write32(uint32_t address, uint32_t value)
        {
            memory.write32(address, value);
            schedulePendingDma();
        }

        void schedulePendingDma()
        {
            if (const auto dma = memory.takeDmaStart())
                pendingDmaInterrupts[dma->irq] = totalCycles + dma->delayCycles;
        }

        bool readRam(uint32_t address, void *destination, size_t size) const
        {
            return memory.readRam(address, destination, size);
        }

        bool writeRam(uint32_t address, const void *source, size_t size)
        {
            return memory.writeRam(address, source, size);
        }

        bool zeroRam(uint32_t address, size_t size)
        {
            return memory.zeroRam(address, size);
        }

        bool isHardwareAddress(uint32_t phys) const
        {
            return memory.isHardwareAddress(phys);
        }

        uint32_t allocate(uint32_t size, uint32_t alignment = 16u, std::optional<uint32_t> fixed = std::nullopt)
        {
            return memory.allocate(size, alignment, fixed);
        }

        bool freeAllocation(uint32_t address)
        {
            return memory.freeAllocation(address);
        }

        void log(LogLevel level, std::string_view text)
        {
            host.log(level, text);
        }

        bool interruptTaken(const CpuState &cpu) const
        {
            return (cpu.cop0[12] & 3u) == 1u && memory.interruptControl() != 0u && (memory.interruptStatus() & memory.interruptMask()) != 0u;
        }

        bool checkInterrupt(CpuState &cpu)
        {
            if (!interruptTaken(cpu))
                return false;
            cpu.cop0[13] |= 0x400u;
            cpuCore.raiseException(cpu, 0u, cpu.pc, false);
            return true;
        }

        enum class ImportDisposition
        {
            Handled,
            JumpToGuest,
            Missing,
        };

        ImportDisposition dispatchImport(const IopImportCall &call, CpuState &cpu)
        {
            const uint32_t a0 = cpu.gpr[4];
            auto setV0 = [&](uint32_t value)
            {
                cpu.gpr[2] = value;
            };

            if (iequals(call.library, "sysmem") && sysmem.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;

            if (iequals(call.library, "cdvdman") && cdvd.dispatchImport(call.ordinal, cpu))
            {
                if (const auto callback = cdvd.takeCompletionCallback())
                {
                    pendingGuestCallbacks.emplace(
                        totalCycles + kCdvdCompletionCycles,
                        ScheduledGuestCallback{
                            callback->address,
                            callback->gp,
                            callback->reason,
                        });
                }
                return ImportDisposition::Handled;
            }

            if (iequals(call.library, "loadcore") && loadcore.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;

            if (iequals(call.library, "thbase") || iequals(call.library, "threadman"))
            {
                const bool handled = kernel.dispatchThreadImport(call.ordinal, cpu, totalCycles);
                if (handled)
                    yieldFromCall(cpu);
                return handled ? ImportDisposition::Handled : ImportDisposition::Missing;
            }
            if (iequals(call.library, "thsemap"))
            {
                const bool handled = kernel.dispatchSemaphoreImport(call.ordinal, cpu, totalCycles); // [sa]
                if (handled)
                    yieldFromCall(cpu);
                return handled ? ImportDisposition::Handled : ImportDisposition::Missing;
            }
            if (iequals(call.library, "thevent"))
            {
                const bool handled = kernel.dispatchEventImport(call.ordinal, cpu, totalCycles); // [sa]
                if (handled)
                    yieldFromCall(cpu);
                return handled ? ImportDisposition::Handled : ImportDisposition::Missing;
            }
            if (iequals(call.library, "sifcmd"))
            {
                return rpc.dispatchSifCmdImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "intrman") && intrman.dispatchImport(call.ordinal, cpu, *this))
            {
                if (call.ordinal == 17u || call.ordinal == 8u) // CpuSuspendIntr, CpuDisableIntr
                    suspendInterrupts(cpu);
                else if (call.ordinal == 18u || call.ordinal == 9u) // CpuResumeIntr, CpuEnableIntr
                    resumeInterrupts(cpu, call.ordinal == 9u);
                return ImportDisposition::Handled;
            }
            if (iequals(call.library, "secrman"))
            {
                switch (call.ordinal)
                {
                case 4: // SecrSetMcCommandHandler
                    secrMcCommandHandler = {a0, cpu.gpr[28]};
                    setV0(0);
                    return ImportDisposition::Handled;
                case 5: // SecrSetMcDevIDHandler
                    secrMcDevIdHandler = {a0, cpu.gpr[28]};
                    setV0(0);
                    return ImportDisposition::Handled;
                default:
                    break;
                }
            }
            if (iequals(call.library, "modload") && call.ordinal == 13u)
            {
                checkKelfPathCallback = {a0, cpu.gpr[28]};
                setV0(0);
                return ImportDisposition::Handled;
            }
            // [gta-recomp] Preserve AddDrv/DelDrv handling. Disc streams are a fallback
            // only when no guest file driver exports the requested operation.
            if (iequals(call.library, "ioman") && ioman.dispatchImport(call, imports, cpu, *this))
                return ImportDisposition::Handled;
            if (iequals(call.library, "sifman"))
            {
                return rpc.dispatchSifManImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "vblank") && vblank.dispatchImport(call.ordinal, cpu, totalCycles))
                return ImportDisposition::Handled;
            if (iequals(call.library, "timrman") && timrman.dispatchImport(call.ordinal, cpu, totalCycles))
                return ImportDisposition::Handled;
            if (iequals(call.library, "dmacman"))
            {
                setV0(0);
                return ImportDisposition::Handled;
            }
            if (iequals(call.library, "stdio") && stdio.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;
            if (iequals(call.library, "sysclib"))
            {
                return sysclib.dispatchImport(call.ordinal, cpu)
                           ? ImportDisposition::Handled
                           : ImportDisposition::Missing;
            }
            if (iequals(call.library, "heaplib") && heaplib.dispatchImport(call.ordinal, cpu))
                return ImportDisposition::Handled;

            const uint32_t target = imports.resolve(call.library, call.ordinal, call.version);
            if (target != 0u)
            {
                cpu.pc = target;
                cpu.branchPending = false;
                return ImportDisposition::JumpToGuest;
            }

            std::ostringstream out;
            out << "[IOP] unhandled import " << call.library << ':' << call.ordinal
                << " version=0x" << std::hex << call.version << " pc=0x" << cpu.pc;
            log(LogLevel::Warning, out.str());
            setV0(0);
            return ImportDisposition::Missing;
        }

        bool step(CpuState &cpu)
        {
            if (cpu.stopped)
                return false;
            if (cpu.pc == kThreadReturnSentinel || cpu.pc == kCallReturnSentinel)
            {
                cpu.stopped = true;
                return false;
            }
            if (physicalAddress(cpu.pc) >= kRamSize)
            {
                std::ostringstream out;
                out << "[IOP] execution outside RAM pc=0x" << std::hex << cpu.pc;
                log(LogLevel::Error, out.str());
                cpu.stopped = true;
                return false;
            }
            if (checkInterrupt(cpu))
                return true;

            if (const auto import = imports.decode(cpu.pc))
            {
                const ImportDisposition disposition = dispatchImport(*import, cpu);
                ++totalInstructions;
                ++totalCycles;
                if (disposition == ImportDisposition::JumpToGuest)
                    return true;
                cpu.pc = cpu.gpr[31];
                cpu.branchPending = false;
                return !cpu.stopped;
            }

            const bool running = cpuCore.executeInstruction(cpu);
            schedulePendingDma();
            ++totalInstructions;
            ++totalCycles;
            return running;
        }

        // [sa] PS2X_IOP_PLAIN: unset / 1 = instructions that only touch registers and RAM run in one go (IopCpuCore::runPlain), up to the
        // next thing that is due; 0 = one by one, as before; verify = both ways, compared (registers, and what each store left)
        enum class PlainMode
        {
            Off,
            On,
            Verify,
        };
        const PlainMode plainMode = [] {
            const char *e = std::getenv("PS2X_IOP_PLAIN");
            return !e || !*e ? PlainMode::On : *e == '0' ? PlainMode::Off : *e == 'v' ? PlainMode::Verify : PlainMode::On;
        }();

        // [gta-recomp] Between CpuSuspendIntr and CpuResumeIntr nothing comes in between on the console: no interrupt, no other thread. Here
        // a finished transfer's handler ran at any instruction, also between the read and the write of a register that libsd changes so
        // (0x1F90019A: the reverb's bit beside the transfer's mode bits). The write then brought the mode bits of the finished transfer
        // back, libsd refused every later one on that core, and Bully's sound driver waited for ever. Now the thread or call that
        // suspended them goes on until it resumes them, ends or waits, at most kLongestSuspend instructions. Code that runs inside it
        // all the same has a state of its own (runCpu): an interrupt's handler suspends and resumes too.
        // PS2X_IOP_SUSPEND=0: as before.
        static constexpr uint64_t kLongestSuspend = 20'000u;
        void suspendInterrupts(const CpuState &cpu)
        {
            static const bool on = [] { const char *e = std::getenv("PS2X_IOP_SUSPEND"); return !(e && *e == '0'); }();
            if (!on)
                return;
            if (suspension.by != &cpu)
                suspension = {&cpu, 0u, totalInstructions};
            ++suspension.depth;
        }
        void resumeInterrupts(const CpuState &cpu, bool all)
        {
            if (suspension.by == &cpu && (all || --suspension.depth == 0u))
                suspension = {};
        }
        [[nodiscard]] bool interruptsSuspended(const CpuState &cpu)
        {
            if (suspension.by != &cpu)
                return false;
            if (!cpu.stopped && !cpu.yielded && totalInstructions - suspension.at < kLongestSuspend)
                return true;
            suspension = {};
            return false;
        }

        // The loop of runCpu looks at what is pending after every instruction: the cycle up to which that finds nothing
        [[nodiscard]] uint64_t nothingDueBefore() const
        {
            uint64_t due = UINT64_MAX;
            if (!servicingDmaInterrupts)
                for (const auto &[irq, cycle] : pendingDmaInterrupts)
                    due = std::min(due, cycle);
            if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty())
                due = std::min(due, pendingGuestCallbacks.begin()->first);
            return due;
        }

        // Leaves the instruction at which something may be due, and whatever is not plain, to step()
        void runPlain(CpuState &cpu, uint64_t budget)
        {
            if (interruptTaken(cpu))
                return;
            const uint64_t due = nothingDueBefore();
            if (due <= totalCycles + 1u)
                return;
            const uint32_t limit = static_cast<uint32_t>(std::min<uint64_t>(std::min(budget, due - totalCycles - 1u), 1u << 20));
            uint32_t done = 0u;
            if (plainMode == PlainMode::Verify)
                done = runPlainBothWays(cpu, limit);
            else
                done = cpuCore.runPlain(cpu, limit);
            totalInstructions += done;
            totalCycles += done;
        }

        uint32_t runPlainBothWays(CpuState &cpu, uint32_t limit)
        {
            static uint64_t runs = 0, instructions = 0, differ = 0;
            std::vector<IopCpuCore::OldBytes> stores;
            CpuState plain = cpu;
            const uint32_t done = cpuCore.runPlain(plain, limit, &stores);
            std::vector<uint32_t> left(stores.size());
            for (size_t i = 0; i < stores.size(); ++i)
                left[i] = memory.read32(stores[i].address);
            for (size_t i = stores.size(); i-- > 0;)
                memory.write32(stores[i].address, stores[i].value);
            for (uint32_t i = 0; i < done; ++i)
                (void)cpuCore.executeInstruction(cpu);
            bool same = cpu.gpr == plain.gpr && cpu.hi == plain.hi && cpu.lo == plain.lo && cpu.pc == plain.pc && cpu.cop0 == plain.cop0 &&
                        cpu.pendingLoad == plain.pendingLoad && cpu.branchPending == plain.branchPending && cpu.branchTarget == plain.branchTarget &&
                        cpu.stopped == plain.stopped && cpu.yielded == plain.yielded && cpu.exception == plain.exception &&
                        (!cpu.pendingLoad || (cpu.pendingLoadReg == plain.pendingLoadReg && cpu.pendingLoadValue == plain.pendingLoadValue));
            for (size_t i = 0; i < stores.size(); ++i)
                same = same && memory.read32(stores[i].address) == left[i];
            if (!same && ++differ <= 10u)
                std::fprintf(stderr, "[iop] plain run differs: %u instructions up to 0x%08x (0x%08x)\n", done, cpu.pc, plain.pc);
            instructions += done;
            if ((++runs & 0x3FFFFu) == 0u)
                std::fprintf(stderr, "[iop] plain runs: %llu compared, %llu instructions, %llu differ\n", static_cast<unsigned long long>(runs),
                             static_cast<unsigned long long>(instructions), static_cast<unsigned long long>(differ));
            return done;
        }

        // [sa] The budget is for this code's own instructions. What other threads and interrupts do while it waits is not counted:
        // an RPC handler that waited beside a busy thread was cut off in the middle, and its caller got a wrong answer.
        // PS2X_IOP_BUDGET_ALL=1: counted as well, as before.
        uint32_t runCpu(CpuState &cpu, uint32_t instructionBudget)
        {
            static const bool countAll = [] {
                const char *e = std::getenv("PS2X_IOP_BUDGET_ALL");
                return e && *e == '1';
            }();
            CpuState *previous = activeCpu;
            activeCpu = &cpu;
            const uint64_t start = totalInstructions, outerNested = nestedInstructions;
            const Suspension outerSuspension = std::exchange(suspension, Suspension{});
            nestedInstructions = 0;
            const auto spent = [&] { return totalInstructions - start - (countAll ? 0u : nestedInstructions); };
            while (!cpu.stopped && !cpu.yielded && (spent() < instructionBudget || interruptsSuspended(cpu)))
            {
                if (interruptsSuspended(cpu)) // short, and nothing may come in between
                {
                    if (!step(cpu))
                        break;
                    continue;
                }
                if (plainMode != PlainMode::Off)
                    runPlain(cpu, static_cast<uint32_t>(instructionBudget - spent()));
                if (spent() >= instructionBudget)
                    break;
                if (!step(cpu))
                    break;
                if (interruptsSuspended(cpu)) // that was CpuSuspendIntr
                    continue;
                if (!servicingDmaInterrupts && !pendingDmaInterrupts.empty())
                    servicePendingDmaInterrupts();
                if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty())
                    servicePendingGuestCallbacks();
            }
            activeCpu = previous;
            const uint64_t all = totalInstructions - start;
            suspension = outerSuspension; // this code ended or waits: the console switches with the interrupts on
            suspension.at += all;
            nestedInstructions = outerNested + all;
            return static_cast<uint32_t>(all);
        }

        uint32_t callFunction(uint32_t address,
                              uint32_t a0,
                              uint32_t a1,
                              uint32_t a2,
                              uint32_t a3,
                              uint32_t gp,
                              uint32_t budget = kMaxCallInstructions)
        {
            struct CallDepthGuard
            {
                uint32_t &depth;
                ~CallDepthGuard() { --depth; }
            };

            const uint32_t depth = callDepth++;
            const CallDepthGuard depthGuard{callDepth};
            CpuState cpu{};
            cpu.pc = address;
            cpu.gpr[4] = a0;
            cpu.gpr[5] = a1;
            cpu.gpr[6] = a2;
            cpu.gpr[7] = a3;
            cpu.gpr[28] = gp;
            if (depth < kCallStackCapacity)
            {
                const uint32_t stackTop = kCallStackLimit - depth * kCallStackSize;
                cpu.gpr[29] = stackTop - 32u;
            }
            else if (activeCpu && activeCpu->gpr[29] > kCallStackBase + kStackGuardBytes)
            {
                // Extremely deep re-entrancy borrows unused space below the
                // suspended caller's live frame. Stack growth remains away
                // from the caller, so its saved registers stay intact.
                cpu.gpr[29] = (activeCpu->gpr[29] - kStackGuardBytes) & ~15u;
            }
            else
            {
                cpu.gpr[29] = kCallStackBase - 32u;
            }
            cpu.gpr[31] = kCallReturnSentinel;
            CallFrame frame{address, a0, callFrame};
            callFrame = &frame;
            struct FrameGuard
            {
                CallFrame *&slot;
                CallFrame *before;
                ~FrameGuard() { slot = before; }
            } frameGuard{callFrame, frame.outer};
            runCpu(cpu, budget);
            if (cpu.pc != kCallReturnSentinel && traceSpuEnabled()) // [gta-recomp] budget ran out or the callee blocked
                std::fprintf(stderr, "[iop] call 0x%x did not return: pc=0x%x ra=0x%x stopped=%d yielded=%d budget=%u\n", address, cpu.pc,
                             cpu.gpr[31], cpu.stopped ? 1 : 0, cpu.yielded ? 1 : 0, budget);
            return cpu.gpr[2];
        }

        uint32_t executeGuestFunction(uint32_t address,
                                      uint32_t a0,
                                      uint32_t a1,
                                      uint32_t a2,
                                      uint32_t a3,
                                      uint32_t gp) override
        {
            ++rpcCallDepth; // [gta-recomp] RPC handlers / module entry points: see yieldFromCall
            struct Guard
            {
                uint32_t &depth;
                ~Guard() { --depth; }
            } guard{rpcCallDepth};
            return callFunction(address, a0, a1, a2, a3, gp);
        }

        // [gta-recomp] An RPC handler (run as a nested call, not on its server thread) just woke a thread or
        // signalled a semaphore / event flag: on the IOP the woken thread would now get CPU time while the server
        // thread waits, so run the ready threads until they block before the handler continues. (CDSTREAM posts a
        // read to its worker and then polls the channel; without this the worker never runs and the handler spins.)
        // [sa] PS2X_IOP_YIELD_URGENT=1: only threads at least as urgent as the one that serves the handler, as on the console,
        // for a game with a thread that never blocks (it used up the handler's instructions). Not the default: on the console
        // the others run as soon as the handler ends, which costs no time here, and San Andreas' sound threads got none.
        void yieldFromCall(IopCpuState &cpu)
        {
            if (rpcCallDepth == 0u || callYieldDepth >= 2u || kernel.isThreadCpu(cpu) || interruptsSuspended(cpu))
                return;
            static const bool urgentOnly = [] {
                const char *e = std::getenv("PS2X_IOP_YIELD_URGENT");
                return e && *e == '1';
            }();
            const uint32_t lowestPriority = urgentOnly ? rpc.handlerPriority() : UINT32_MAX;
            ++callYieldDepth;
            try
            {
                const uint64_t limit = totalCycles + 2'000'000u;
                while (totalCycles < limit)
                {
                    servicePendingDmaInterrupts();
                    servicePendingGuestCallbacks();
                    timrman.serviceDue(totalCycles, *this);
                    IopThread *next = kernel.beginNextReady(totalCycles, lowestPriority);
                    if (!next)
                        break;
                    const uint64_t before = totalCycles;
                    runCpu(next->cpu, kDefaultSlice);
                    kernel.endTimeslice(*next, kThreadReturnSentinel);
                    if (totalCycles == before)
                        ++totalCycles;
                }
            }
            catch (...)
            {
                --callYieldDepth;
                throw;
            }
            --callYieldDepth;
        }

        uint32_t executeGuestFunctionWithBudget(uint32_t address,
                                                uint32_t a0,
                                                uint32_t a1,
                                                uint32_t a2,
                                                uint32_t a3,
                                                uint32_t gp,
                                                uint32_t instructionBudget) override
        {
            return callFunction(address, a0, a1, a2, a3, gp, instructionBudget);
        }

        // Not that good to use exception handling for control flow but will do for now
        void servicePendingDmaInterrupts()
        {
            if (servicingDmaInterrupts || pendingDmaInterrupts.empty())
                return;

            servicingDmaInterrupts = true;

            std::vector<int> completed;
            for (auto it = pendingDmaInterrupts.begin(); it != pendingDmaInterrupts.end();)
            {
                if (it->second > totalCycles)
                {
                    ++it;
                    continue;
                }
                completed.push_back(it->first);
                it = pendingDmaInterrupts.erase(it);
            }
            try
            {
                for (const int irq : completed)
                {
                    const bool handled = intrman.dispatchInterrupt(irq, *this);
                    static const bool trace = std::getenv("PS2X_TRACE_IOP_DMA") != nullptr; // [gta-recomp]
                    static int traced = 0;
                    if (trace && traced++ < 200)
                        std::fprintf(stderr, "[iop-dma] irq 0x%x done at cycle %llu handled=%d\n", irq,
                                     static_cast<unsigned long long>(totalCycles), handled ? 1 : 0);
                }
            }
            catch (...)
            {
                servicingDmaInterrupts = false;
                throw;
            }
            servicingDmaInterrupts = false;
        }

        void servicePendingGuestCallbacks()
        {
            if (servicingGuestCallbacks || pendingGuestCallbacks.empty())
                return;

            std::vector<ScheduledGuestCallback> callbacks;
            for (auto it = pendingGuestCallbacks.begin(); it != pendingGuestCallbacks.end();)
            {
                if (it->first > totalCycles)
                    break;
                callbacks.push_back(it->second);
                it = pendingGuestCallbacks.erase(it);
            }
            if (callbacks.empty())
                return;

            servicingGuestCallbacks = true;
            try
            {
                for (const ScheduledGuestCallback &callback : callbacks)
                {
                    if (callback.function != 0u)
                    {
                        (void)callFunction(callback.function,
                                           callback.argument,
                                           0u,
                                           0u,
                                           0u,
                                           callback.gp,
                                           100000u);
                    }
                }
            }
            catch (...)
            {
                servicingGuestCallbacks = false;
                throw;
            }
            servicingGuestCallbacks = false;
        }

        // One scheduling loop: other threads, DMA completions, guest callbacks, timers and the SPU2 up to `target`.
        void scheduleUntil(uint64_t target)
        {
            while (totalCycles < target)
            {
                servicePendingDmaInterrupts();
                servicePendingGuestCallbacks();
                timrman.serviceDue(totalCycles, *this);
                spu2.advanceTo(totalCycles); // [gta-recomp] SPU2 mixing + IRQ-address interrupts
                if (spu2.takeIrq())
                    (void)intrman.dispatchInterrupt(9, *this);
                IopThread *next = kernel.beginNextReady(totalCycles);
                if (!next)
                {
                    uint64_t nextWake = kernel.nextWakeCycle(target);
                    for (const auto &[irq, completionCycle] : pendingDmaInterrupts)
                        nextWake = std::min(nextWake, completionCycle);
                    if (!pendingGuestCallbacks.empty())
                        nextWake = std::min(nextWake, pendingGuestCallbacks.begin()->first);
                    nextWake = timrman.nextEventCycle(nextWake);
                    totalCycles = std::max(totalCycles + 1u, std::min(target, nextWake));
                    continue;
                }
                const uint64_t before = totalCycles;
                runCpu(next->cpu, static_cast<uint32_t>(std::min<uint64_t>(kDefaultSlice, target - totalCycles)));
                kernel.endTimeslice(*next, kThreadReturnSentinel);
                if (totalCycles == before)
                    ++totalCycles;
            }
        }

        void runCycles(uint64_t cycles) noexcept
        {
            try
            {
                scheduleUntil(totalCycles + cycles);
            }
            catch (const std::exception &e)
            {
                // Runtime scheduling must never throw through EeScheduler::accountCycles().
                // [gta-recomp] But say it: a stopped sound processor looks like a game that waits for ever.
                if (!reportedStop)
                    log(LogLevel::Error, std::string("[IOP] scheduling stopped: ") + e.what());
                reportedStop = true;
            }
            catch (...)
            {
            }
        }

        // [gta-recomp] A delay (DelayThread / WaitVblank*) inside a nested call (an RPC handler or callback run
        // outside any thread, e.g. CDSTREAM's sound-bank load waiting for its stream thread): let the rest of the
        // IOP run until the wake cycle instead of returning at once - the waiting code then sees real progress.
        void waitInCallContext(uint64_t wakeCycle)
        {
            if (callContextWaitDepth >= 4u)
                return;
            static int traced = 0;
            if (traceSpuEnabled() && traced++ < 12)
                std::fprintf(stderr, "[iop] call-context wait from cycle %llu to %llu (depth %u)\n", (unsigned long long)totalCycles,
                             (unsigned long long)wakeCycle, callContextWaitDepth);
            // A call that waits for something nobody can bring any more (the game thread waits for this very call) moved the IOP's clock on
            // by its whole budget of instructions: 1360 s in Bully's sound driver, 33 ms a round. Such a call is named in the log
            // from PS2X_IOP_WAIT_LOG_MS on (default 1000). PS2X_IOP_CALL_WAIT_MAX_MS (default 0: no limit) also ends it there.
            static const uint64_t longest = cyclesFromEnv("PS2X_IOP_CALL_WAIT_MAX_MS", 0u, kIopClockHz / 1000u);
            static const uint64_t named = cyclesFromEnv("PS2X_IOP_WAIT_LOG_MS", 1000u, kIopClockHz / 1000u);
            CallFrame *const frame = callFrame;
            CpuState *const caller = activeCpu;
            const uint64_t before = totalCycles, waited = frame ? frame->waited : 0u;
            if (longest && frame)
                wakeCycle = std::min(wakeCycle, before + (longest > waited ? longest - waited : 1u));
            ++callContextWaitDepth;
            try
            {
                scheduleUntil(wakeCycle);
            }
            catch (...)
            {
                --callContextWaitDepth;
                throw;
            }
            --callContextWaitDepth;
            if (!frame)
                return;
            frame->waited += totalCycles - before;
            ++frame->rounds;
            const bool over = longest && frame->waited >= longest;
            if ((waited < named && frame->waited >= named) || over)
                sayLongWait(*frame, caller, over);
            if (over && caller)
                caller->stopped = true;
        }

        std::vector<std::string> threadLines() const
        {
            static const char *kStates[] = {"dormant", "ready", "running", "sleep", "delay", "sema", "evflag", "suspended", "dead"};
            std::vector<std::string> out;
            for (const auto &[id, t] : kernel.threads())
            {
                char line[200];
                const unsigned state = static_cast<unsigned>(t.state);
                std::snprintf(line, sizeof(line), "thread %d %s wait=%d bits=0x%x prio=0x%x entry=0x%05x pc=0x%05x ra=0x%05x",
                              id, state < 9 ? kStates[state] : "?", t.waitId, t.waitBits, t.priority, t.entry,
                              t.cpu.pc, t.cpu.gpr[31]);
                out.emplace_back(line);
            }
            return out;
        }

        void sayLongWait(const CallFrame &frame, const CpuState *caller, bool ended)
        {
            if (++longWaits > 40u)
                return;
            std::ostringstream out;
            out << "[IOP] the call 0x" << std::hex << frame.address << " (a0 0x" << frame.a0 << ") has waited " << std::dec
                << frame.waited * 1000u / kIopClockHz << " ms in " << frame.rounds << " rounds" << (ended ? ", ended" : "") << "; asked from 0x"
                << std::hex << (caller ? caller->gpr[31] : 0u) << std::dec << ", inside a disc callback " << servicingGuestCallbacks
                << ", inside a DMA interrupt " << servicingDmaInterrupts << ", callbacks to come " << pendingGuestCallbacks.size() << ", DMA to come "
                << pendingDmaInterrupts.size() << ", waits in waits " << callContextWaitDepth << ", current thread "
                << (kernel.currentThread() ? kernel.currentThread()->id : 0);
            log(LogLevel::Warning, out.str());
            for (const CallFrame *f = frame.outer; f; f = f->outer)
            {
                std::ostringstream o;
                o << "[IOP]   called inside 0x" << std::hex << f->address << " (a0 0x" << f->a0 << ")";
                log(LogLevel::Warning, o.str());
            }
            for (const std::string &line : threadLines())
                log(LogLevel::Warning, "[IOP]   " + line);
        }

        ModuleLoadResult loadImage(std::string path, std::span<const uint8_t> image, const void *arguments, uint32_t argumentSize)
        {
            ModuleLoadResult result{true, -1, -1};
            const IopImageLoadResult loaded = IopModuleLoader::load(image, memory, moduleCursor);
            moduleCursor = loaded.nextModuleCursor;
            imports.forgetDecoded(); // [sa]
            if (!loaded)
            {
                if (loaded.error == IopImageLoadError::InvalidElf)
                    log(LogLevel::Error, "[IOP] rejected invalid/non-MIPS IRX ELF");
                else if (loaded.error == IopImageLoadError::ArenaExhausted)
                    log(LogLevel::Error, "[IOP] module arena exhausted");
                return result;
            }
            if (!loaded.relocationsComplete)
                log(LogLevel::Warning, "[IOP] one or more IRX relocations were unsupported");

            Module module;
            module.id = nextModuleId++;
            module.path = std::move(path);
            const size_t slash = module.path.find_last_of("/\\:");
            module.name = slash == std::string::npos ? module.path : module.path.substr(slash + 1u);
            module.base = loaded.base;
            module.size = loaded.size;
            module.entry = loaded.entry;
            module.gp = loaded.gp;

            uint32_t args = 0u;
            if (arguments && argumentSize)
            {
                args = allocate(argumentSize + 1u, 16u);
                if (args)
                {
                    writeRam(args, arguments, argumentSize);
                    write8(args + argumentSize, 0u);
                }
            }
            const uint32_t startResult = callFunction(module.entry, argumentSize, args, 0u, 0u, module.gp);
            if (args)
                freeAllocation(args);
            module.resident = startResult == 0u || startResult == 2u;
            result.moduleId = module.id;
            result.startResult = static_cast<int32_t>(startResult);
            modules[module.id] = std::move(module);

            std::ostringstream out;
            out << "[IOP] loaded IRX id=" << result.moduleId
                << " entry=0x" << std::hex << modules[result.moduleId].entry
                << " base=0x" << modules[result.moduleId].base
                << " start=" << std::dec << result.startResult;
            log(LogLevel::Info, out.str());
            return result;
        }

        ModuleLoadResult loadModule(std::string_view path, const void *arguments, uint32_t argumentSize)
        {
            std::vector<uint8_t> image;
            if (!IopModuleLoader::readWholeHostFile(host, path, image))
            {
                log(LogLevel::Warning, std::string("[IOP] failed to open IRX '") + std::string(path) + "'");
                return {true, -1, -1};
            }
            return loadImage(std::string(path), image, arguments, argumentSize);
        }

        ModuleLoadResult loadModuleBuffer(uint32_t guestAddress, const void *arguments, uint32_t argumentSize)
        {
            std::vector<uint8_t> image;
            if (!IopModuleLoader::readElfFromGuest(host, guestAddress, image))
                return {true, -1, -1};
            std::ostringstream tag;
            tag << "buffer@0x" << std::hex << guestAddress;
            return loadImage(tag.str(), image, arguments, argumentSize);
        }

        bool stopModule(int32_t moduleId, int32_t *result)
        {
            auto it = modules.find(moduleId);
            if (it == modules.end())
                return false;
            // A removable IRX normally exposes a stop entry through module metadata. We do not guess it; terminate owned execution and release the image cleanly.
            kernel.terminateThreadsInRange(it->second.base, it->second.size);
            rpc.removeServersInRange(it->second.base, it->second.size);
            imports.eraseRange(it->second.base, it->second.size);
            modules.erase(it);
            kernel.cleanupDeadThreads();
            if (result)
                *result = 0;
            return true;
        }

        IopHost &host;
        IopMemory memory;
        IopSpu2 spu2; // [gta-recomp]
        CallFrame *callFrame = nullptr;
        uint32_t longWaits = 0u;
        struct Suspension // suspendInterrupts
        {
            const CpuState *by = nullptr;
            uint32_t depth = 0u;
            uint64_t at = 0u; // totalInstructions
        } suspension;
        uint32_t callContextWaitDepth = 0; // [gta-recomp]
        uint32_t rpcCallDepth = 0;         // [gta-recomp]
        uint32_t callYieldDepth = 0;       // [gta-recomp]
        bool reportedStop = false;         // [gta-recomp]
        IopSysmem sysmem;
        IopKernel kernel;
        IopCdvd cdvd;
        IopVblank vblank;
        IopRpcBridge rpc;
        IopSysclib sysclib;
        IopStdio stdio;
        IopHeaplib heaplib;
        IopIntrman intrman;
        IopTimrman timrman;
        IopIoman ioman;
        IopCpuCore cpuCore;
        IopImportRegistry imports;
        IopLoadcore loadcore;
        std::map<int, Module> modules;
        std::map<int, uint64_t> pendingDmaInterrupts;
        std::multimap<uint64_t, ScheduledGuestCallback> pendingGuestCallbacks;
        uint32_t nextModuleId = 1;
        uint32_t moduleCursor = kModuleLoadBase;
        uint64_t totalCycles = 0;
        uint64_t totalInstructions = 0;
        uint64_t nestedInstructions = 0; // [sa] of totalInstructions: by code that ran inside the running code (runCpu)
        uint64_t eeCycleCarry = 0;
        CpuState *activeCpu = nullptr;
        std::string lastError;
        bool servicingDmaInterrupts = false;
        bool servicingGuestCallbacks = false;
        uint32_t callDepth = 0u;
        GuestCallback secrMcCommandHandler;
        GuestCallback secrMcDevIdHandler;
        GuestCallback checkKelfPathCallback;
    };

    IopEmulator::IopEmulator(IopHost &host)
        : m_impl(std::make_unique<Impl>(host))
    {
    }

    IopEmulator::~IopEmulator() = default;

    void IopEmulator::reset()
    {
        m_impl->reset();
    }

    ModuleLoadResult IopEmulator::loadModule(std::string_view path, const void *arguments, uint32_t argumentSize)
    {
        return m_impl->loadModule(path, arguments, argumentSize);
    }

    ModuleLoadResult IopEmulator::loadModuleBuffer(uint32_t guestAddress, const void *arguments, uint32_t argumentSize)
    {
        return m_impl->loadModuleBuffer(guestAddress, arguments, argumentSize);
    }

    bool IopEmulator::stopModule(int32_t moduleId, int32_t *result)
    {
        return m_impl->stopModule(moduleId, result);
    }

    void IopEmulator::runEeCycles(uint64_t eeCycles) noexcept
    {
        const uint64_t total = m_impl->eeCycleCarry + eeCycles;
        const uint64_t iopCycles = total / 8u;
        m_impl->eeCycleCarry = total % 8u;
        if (iopCycles)
            m_impl->runCycles(iopCycles);
    }

    RpcResult IopEmulator::handleRpc(const RpcRequest &request)
    {
        return m_impl->rpc.handleRpc(request, *m_impl);
    }

    bool IopEmulator::hasRpcServer(uint32_t sid) const noexcept
    {
        return m_impl->rpc.hasServer(sid);
    }

    void IopEmulator::onSifTransfer(const SifTransfer &transfer)
    {
        m_impl->rpc.onSifTransfer(transfer, *m_impl); // [gta-recomp] run registered command callbacks
    }

    uint32_t IopEmulator::allocateMemory(uint32_t size, uint32_t alignment)
    {
        return m_impl->memory.allocate(size, alignment);
    }

    bool IopEmulator::freeMemory(uint32_t address)
    {
        return m_impl->memory.freeAllocation(address);
    }

    bool IopEmulator::readMemory(uint32_t address, void *destination, size_t size) const
    {
        return isMemoryRange(address, size) &&
               m_impl->memory.readRam(address, destination, size);
    }

    bool IopEmulator::writeMemory(uint32_t address, const void *source, size_t size)
    {
        return isMemoryRange(address, size) &&
               m_impl->memory.writeRam(address, source, size);
    }

    bool IopEmulator::zeroMemory(uint32_t address, size_t size)
    {
        return isMemoryRange(address, size) &&
               m_impl->memory.zeroRam(address, size);
    }

    bool IopEmulator::isMemoryRange(uint32_t address, size_t size) const
    {
        const bool physicalSegment = address < IopMemory::RamSize;
        const bool cachedSegment = address >= 0x80000000u && address < 0x80200000u;
        const bool uncachedSegment = address >= 0xA0000000u && address < 0xA0200000u;
        if (!physicalSegment && !cachedSegment && !uncachedSegment)
            return false;
        const uint32_t physical = IopMemory::physicalAddress(address);
        return physical <= IopMemory::RamSize && size <= IopMemory::RamSize - physical;
    }

    uint64_t IopEmulator::cycles() const noexcept
    {
        return m_impl->totalCycles;
    }

    uint64_t IopEmulator::instructions() const noexcept
    {
        return m_impl->totalInstructions;
    }

    uint32_t IopEmulator::loadedModuleCount() const noexcept
    {
        return static_cast<uint32_t>(m_impl->modules.size());
    }

    uint32_t IopEmulator::threadCount() const noexcept
    {
        return static_cast<uint32_t>(m_impl->kernel.threadCount());
    }

    std::vector<std::string> IopEmulator::threadDiagnostics() const
    {
        return m_impl->threadLines();
    }

    uint32_t IopEmulator::rpcServerCount() const noexcept
    {
        return static_cast<uint32_t>(m_impl->rpc.serverCount());
    }

}
