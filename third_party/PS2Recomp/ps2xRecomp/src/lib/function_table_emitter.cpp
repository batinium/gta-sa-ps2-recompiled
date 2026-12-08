#include "ps2recomp/Emitters/function_table_emitter.h"
#include "ps2recomp/code_generator.h"
#include "ps2recomp/ps2_recompiler.h"
#include "ps2recomp/recompiler_reporter.h"
#include "ps2recomp/types.h"

#include <algorithm>
#include <iomanip>
#include <cstdint>
#include <sstream>
#include <stdexcept>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ps2recomp
{
    FunctionTableEmitter::FunctionTableEmitter(CodeGenerator &codeGenerator)
        : m_codeGenerator(codeGenerator)
    {
    }

    std::string FunctionTableEmitter::emit(const std::vector<Function> &functions, const std::map<uint32_t, std::string> &stubs)
    {
        FunctionRegistrationFiles files = emitFiles(functions, stubs, 1u);
        return std::move(files.main);
    }

    FunctionRegistrationFiles FunctionTableEmitter::emitFiles(const std::vector<Function> &functions,
                                                              const std::map<uint32_t, std::string> &stubs,
                                                              uint32_t splitCount)
    {
        (void)stubs;

        CodeGenerator &cg = m_codeGenerator;
        std::vector<std::pair<uint32_t, std::string>> entries;
        std::unordered_set<uint32_t> registeredAddresses;

        auto addEntry = [&](uint32_t address, const std::string &name)
        {
            if (name.empty())
            {
                return;
            }
            if ((address & 3u) != 0u)
            {
                std::ostringstream oss;
                oss << "Unaligned function table entry for " << name << " at 0x" << std::hex << address;

                if (cg.m_reporter)
                {
                    cg.m_reporter->errorAt("function-table", name, address, oss.str());
                }

                throw std::runtime_error(oss.str());
            }
            if (!registeredAddresses.insert(address).second)
            {
                return;
            }
            entries.emplace_back(address, name);
        };

        std::vector<std::pair<uint32_t, std::string>> normalFunctions;
        std::vector<std::pair<uint32_t, std::string>> stubFunctions;
        std::vector<std::pair<uint32_t, std::string>> systemCallFunctions;
        std::vector<std::pair<uint32_t, std::string>> libraryFunctions;

        for (const auto &function : functions)
        {
            if (!function.isRecompiled && !function.isStub && !function.isSkipped)
                continue;

            std::string generatedName = cg.getFunctionName(function.start);

            if (function.isSkipped)
            {
                libraryFunctions.emplace_back(function.start, generatedName);
            }
            else if (function.isStub)
            {
                const auto target = PS2Recompiler::resolveStubTarget(function.name);
                if (target == StubTarget::Syscall)
                {
                    systemCallFunctions.emplace_back(function.start, generatedName);
                }
                else
                {
                    stubFunctions.emplace_back(function.start, generatedName);
                }
            }
            else
            {
                normalFunctions.emplace_back(function.start, generatedName);
            }
        }

        if (cg.m_bootstrapInfo.valid)
        {
            std::string entryTarget = cg.m_bootstrapInfo.entryName;
            if (entryTarget.empty())
            {
                entryTarget = cg.getFunctionName(cg.m_bootstrapInfo.entry);
            }
            if (entryTarget.empty())
            {
                throw std::runtime_error("No entry function name available for registration.");
            }
            addEntry(cg.m_bootstrapInfo.entry, entryTarget);
        }

        for (const auto &[address, name] : normalFunctions)
        {
            addEntry(address, name);
        }

        for (const auto &[ownerStart, targets] : cg.m_resumeEntryTargetsByOwner)
        {
            const std::string ownerName = cg.getFunctionName(ownerStart);
            if (ownerName.empty())
            {
                continue;
            }

            for (uint32_t target : targets)
            {
                addEntry(target, ownerName);
            }
        }

        for (const auto &[address, name] : stubFunctions)
        {
            addEntry(address, name);
        }
        for (const auto &[address, name] : systemCallFunctions)
        {
            addEntry(address, name);
        }
        for (const auto &[address, name] : libraryFunctions)
        {
            addEntry(address, name);
        }

        std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b)
                  { return a.first < b.first; });

        uint32_t tableBase = 0u;
        uint32_t tableEnd = 0u;
        uint32_t slotCount = 0u;
        if (!entries.empty())
        {
            tableBase = entries.front().first & ~3u;
            tableEnd = (entries.back().first + 4u + 3u) & ~3u;
            slotCount = (tableEnd - tableBase) >> 2;
        }

        // [sa] One registration line per entry. The file is split into parts (register_functions_partNN.cpp, one
        // void ps2RegisterFunctionsPartNN() each) so that the parts compile in parallel: the unsplit file of the
        // game (33 MB, 430k lines) took one core alone at the end of every build. Parts are contiguous runs of the
        // address-sorted entries, cut by size so that they are about the same.
        // One statement per entry in a single file (upstream's); in parts a constant table of {slot, function} that a
        // loop copies into the table: as code, the 25k stores of a part took the optimiser 9 s each, where the whole
        // 430k-statement constructor of the single file was folded away in 4 s; as data there is nothing to optimise.
        std::vector<std::string> lines;
        std::vector<std::string> dataLines;
        lines.reserve(entries.size());
        size_t totalBytes = 0;
        for (const auto &[address, name] : entries)
        {
            const uint32_t slot = (address - tableBase) >> 2;
            std::stringstream line;
            line << "        g_ps2RecompiledFunctionTable[" << std::dec << slot << "] = " << name
                 << "; // 0x" << std::hex << address << std::dec << "\n";
            lines.push_back(line.str());
            std::stringstream data;
            data << "    {" << std::dec << slot << "u, " << name << "}, // 0x" << std::hex << address << std::dec << "\n";
            dataLines.push_back(data.str());
            totalBytes += dataLines.back().size();
        }

        size_t parts = 1;
        if (splitCount == 0u)
        {
            parts = (totalBytes + kRegisterPartBytes - 1) / kRegisterPartBytes;
        }
        else
        {
            parts = splitCount;
        }
        parts = std::max<size_t>(1, std::min(parts, std::max<size_t>(1, lines.size())));

        const std::string includes =
            "#include \"ps2_runtime.h\"\n"
            "#include <ps2_recompiled_functions.h>\n"
            "#include \"ps2_stubs.h\"\n"
            "#include <ps2_recompiled_stubs.h>\n"
            "#include \"ps2_syscalls.h\"\n\n";

        FunctionRegistrationFiles files;
        std::stringstream ss;
        ss << includes;

        ss << "extern const uint32_t g_ps2RecompiledFunctionTableBase = 0x" << std::hex << tableBase << "u;\n";
        ss << "extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0x" << std::hex << tableEnd << "u;\n";
        ss << "extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = " << std::dec << slotCount << "u;\n";
        ss << "PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[" << std::dec << (slotCount == 0u ? 1u : slotCount) << "u] = {};\n\n";

        if (parts <= 1)
        {
            ss << "namespace {\n";
            ss << "struct GeneratedFunctionTableInitializer {\n";
            ss << "    GeneratedFunctionTableInitializer() {\n";
            for (const std::string &line : lines)
            {
                ss << line;
            }
            ss << "    }\n";
            ss << "};\n";
            ss << "static const GeneratedFunctionTableInitializer g_generatedFunctionTableInitializer;\n";
            ss << "}\n";
            files.main = ss.str();
            return files;
        }

        // cut by size: part i ends where the running size passes (i + 1) / parts of the total
        std::vector<std::pair<size_t, size_t>> ranges; // [begin, end) entries of each part
        size_t begin = 0;
        size_t accumulated = 0;
        for (size_t i = 0; i < lines.size() && ranges.size() + 1 < parts; ++i)
        {
            accumulated += dataLines[i].size();
            if (accumulated * parts >= totalBytes * (ranges.size() + 1))
            {
                ranges.emplace_back(begin, i + 1);
                begin = i + 1;
            }
        }
        ranges.emplace_back(begin, lines.size());

        for (size_t i = 0; i < ranges.size(); ++i)
        {
            ss << "void ps2RegisterFunctionsPart" << std::setw(2) << std::setfill('0') << std::dec << i << "();\n";
        }
        ss << "\nnamespace {\n";
        ss << "struct GeneratedFunctionTableInitializer {\n";
        ss << "    GeneratedFunctionTableInitializer() {\n";
        for (size_t i = 0; i < ranges.size(); ++i)
        {
            ss << "        ps2RegisterFunctionsPart" << std::setw(2) << std::setfill('0') << std::dec << i << "();\n";
        }
        ss << "    }\n";
        ss << "};\n";
        ss << "static const GeneratedFunctionTableInitializer g_generatedFunctionTableInitializer;\n";
        ss << "}\n";
        files.main = ss.str();

        for (size_t i = 0; i < ranges.size(); ++i)
        {
            std::stringstream ps;
            ps << "// Part " << (i + 1) << " of " << ranges.size() << " of the function table registration (register_functions.cpp).\n";
            ps << includes;
            ps << "namespace {\n";
            ps << "struct Entry { uint32_t slot; PS2Runtime::RecompiledFunction function; };\n";
            ps << "const Entry kEntries[] = {\n";
            for (size_t k = ranges[i].first; k < ranges[i].second; ++k)
            {
                ps << dataLines[k];
            }
            ps << "};\n";
            ps << "}\n\n";
            ps << "void ps2RegisterFunctionsPart" << std::setw(2) << std::setfill('0') << std::dec << i << "() {\n";
            ps << "    for (const Entry &entry : kEntries) {\n";
            ps << "        g_ps2RecompiledFunctionTable[entry.slot] = entry.function;\n";
            ps << "    }\n";
            ps << "}\n";
            files.parts.push_back(ps.str());
        }
        return files;
    }
}
