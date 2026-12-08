// [sa] Debug-only guest function call counter (SA_FNTRACE=<address list file>), see sa_fntrace.cpp.
#pragma once

class PS2Runtime;

namespace gtasa::fntrace
{
    // Main thread, after the ELF is loaded: wraps the listed functions when SA_FNTRACE is set, otherwise does nothing.
    void install(PS2Runtime &runtime);
}
