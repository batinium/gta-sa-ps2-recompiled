#ifndef PS2RECOMP_FUNCTION_TABLE_EMITTER_H
#define PS2RECOMP_FUNCTION_TABLE_EMITTER_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace ps2recomp
{
    struct Function;
    class CodeGenerator;

    // [sa] The registration as files: main is register_functions.cpp (the table and the entry point), parts are
    // register_functions_partNN.cpp (empty: nothing was split, everything is in main).
    struct FunctionRegistrationFiles
    {
        std::string main;
        std::vector<std::string> parts;
    };

    // size of one part when the number of parts is left to the emitter
    constexpr size_t kRegisterPartBytes = 2000000;

    class FunctionTableEmitter
    {
    public:
        explicit FunctionTableEmitter(CodeGenerator &codeGenerator);

        // one file, as upstream
        std::string emit(const std::vector<Function> &functions, const std::map<uint32_t, std::string> &stubs);
        // splitCount: 1 one file, N that many parts, 0 about kRegisterPartBytes each (one file when it is smaller)
        FunctionRegistrationFiles emitFiles(const std::vector<Function> &functions, const std::map<uint32_t, std::string> &stubs,
                                            uint32_t splitCount);

    private:
        CodeGenerator &m_codeGenerator;
    };
}

#endif // PS2RECOMP_FUNCTION_TABLE_EMITTER_H
