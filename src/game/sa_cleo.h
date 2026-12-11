// [sa] CLEO scripts (docs/CLEO.md): compiled `.cs` files in enabled mods run as extra script threads, once per game frame,
// on the game thread (the trainer's frame hook and guest job queue).
//
// The bytecode is the game's own SCM encoding. Each thread is kept on the host (instruction offset, local variables, timers,
// GOSUB stack, condition state); a command of the game is run by the game's own CRunningScript::ProcessOneCommand on a
// scratch copy of the thread with the instruction copied next to it (as `native` does, sa_script.h), then the copy is read
// back. CLEO's own commands (0A8E+) and the thread control CLEO adds (end of thread, CLEO calls, shared variables, text,
// keys, files in the mod folder) run on the host. Only commands in the table (sa_cleo_opcodes.inc) run: anything else stops
// that thread with a log line naming the mod, file and opcode. Handles, model ids, local-variable indices, jump targets
// and the operand length the game read are checked; writes to the game's global variables are refused unless the mod
// allows them; each thread has an instruction budget per frame.
// Control command: `cleo list | reload [MOD] | stop MOD[/FILE] | log [N] | shared`. SA_CLEO=0 = not installed (the scanner
// then reports .cs files as before: not loaded).
#pragma once

#include <string>
#include <vector>

namespace gtasa::cleo
{
    bool enabled();  // SA_CLEO is not "0"
    void install();  // after the trainer's hook is installed (frame callback, guest job queue) and mods::install

    // Scripts started on request (.csi) for the CLEO tab. Any thread.
    struct MenuItem
    {
        std::string mod, rel, title; // title: the file name without extension, '_' and '.' as spaces
        bool running = false;
    };
    std::vector<MenuItem> menuItems();
    void requestStart(const std::string &mod, const std::string &rel); // runs on the game thread at its next frame
    void requestStop(const std::string &mod, const std::string &rel);

    // [sa] for the unified menu's CLEO tab: reload all scripts, stop all running ones, "mod/file" (lower case) of every running thread
    void requestReload();
    void requestStopAll();
    std::vector<std::string> runningScripts();
    // [sa] "mod/file: reason" (mod / file lower case) of every script stopped by an error, for the Mods tab. Any thread.
    std::vector<std::string> stoppedScripts();
    bool menuEnabled(); // the trainer menu's CLEO tab is on (SA_CLEO_MENU is not 0)

}
