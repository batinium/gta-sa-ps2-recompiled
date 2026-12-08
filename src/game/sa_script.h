// [sa] Host-side call of one SCM script command: native(opcode, args...) -> results.
//
// A scratch CRunningScript lives in guest stack memory; the opcode and its operands are written to it as SCM bytecode and the
// game's own CRunningScript::ProcessOneCommand runs on the game thread (the trainer's job queue), so the command behaves
// exactly as if a script had executed it. Output operands are local variables of the scratch script and are read back,
// together with the condition flag the command left. Commands that yield or jump (WAIT, GOSUB, mission start...) are refused.
// Control command: `native OPCODE ARG...`. A scripting layer on top of the host (Lua) calls script::call().
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gtasa::script
{
    struct Arg
    {
        enum Kind { Int, Float, Text, Out } kind = Int;
        int32_t i = 0;
        float f = 0;
        std::string s; // Text: a label of at most 8 characters
        static Arg integer(int32_t v) { Arg a; a.kind = Int; a.i = v; return a; }
        static Arg real(float v) { Arg a; a.kind = Float; a.f = v; return a; }
        static Arg text(std::string v) { Arg a; a.kind = Text; a.s = std::move(v); return a; }
        static Arg out() { Arg a; a.kind = Out; return a; } // an output operand (a local variable of the scratch script)
    };

    struct Value
    {
        uint32_t raw = 0; // the 32 bits of the variable: read as int32 or float as the command defines it
        int32_t asInt() const { return static_cast<int32_t>(raw); }
        float asFloat() const;
    };

    struct Result
    {
        bool ok = false;
        std::string error;           // set when !ok; also "warning" text when ok but the operand count looks wrong
        int cond = -1;               // the condition flag after the command: 0 / 1, -1 when the command did not set it
        std::vector<Value> out;      // one per Out argument, in order
        std::string warning;
    };

    using Done = std::function<void(const Result &)>; // runs on the game thread

    // Queues the command. Argument checks (blacklist, range, operand kinds against the table) fail through `done` at once.
    // false: the game thread is not available (trainer off) or its queue is full; `done` is not called then.
    bool call(uint16_t opcode, std::vector<Arg> args, Done done, bool allowRefused = false); // allowRefused: the trainer's mission start (0417) only

    // Table of the commands this layer knows: name and signature (i int, f float, s text label, c ped handle, v vehicle handle, o int out, F float out); c / v are checked against the pools.
    struct Command
    {
        uint16_t id;
        const char *name;
        const char *sig;
    };
    const Command *find(uint16_t opcode);          // null: not in the table (still callable, operands are passed as given)
    const std::vector<Command> &table();
    const char *refusal(uint16_t opcode);          // null: callable; else why not

    void install(); // control command `native` (after the trainer hook is installed)

    // [sa] A script handle ((pool slot << 8) | the slot's flag byte) still names a live entry of the CPool at *poolPtr
    // (objects +0, flags +4, size +8; addr::kPedPoolPtr, kVehPoolPtr, kObjPoolPtr). Reads guest RAM: game thread. Also CLEO's check.
    bool liveHandle(uint32_t poolPtr, uint32_t h);
}
