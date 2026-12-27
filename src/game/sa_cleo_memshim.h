// [sa] CLEO PC-memory compatibility shim (SA_CLEO_MEMSHIM, default on; =0: the PC memory commands are refused as before).
//
// PC CLEO scripts read the PC executable's memory: READ_MEMORY (0A8D) / WRITE_MEMORY (0A8C) at literal PC addresses
// (CWeather 0xC81320, CPools 0xB74494, the player ped pointer 0xB6F5F0 ...) or at an entity pointer from GET_PED_POINTER
// (0A96) plus a PC struct offset (CPed +0x540 health, +0x484 created-by ...). Those addresses mean nothing in the console
// game. This layer translates them through an explicit table:
//   - pointer commands (0A96-0A98) give the REAL guest pointer of the ped / vehicle / object;
//   - an address inside a live entity of the three pools is (entity, PC field offset) -> the console field offset;
//   - the pool structures, their flag bytes and the matrices of live entities read 1:1 (same layout on both);
//   - a literal PC address of a known global maps to the console global;
//   - anything else is UNKNOWN: the caller stops the thread with a log line (no guess, no raw access).
// Reads only for most fields; writes only to a short whitelist (ped health / armour, vehicle health) with range checks.
// Native code (0AA5 ...) is never called. Docs: docs/CLEO.md "PC memory compatibility".
#pragma once

#include "game/sa_addr.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace gtasa::cleo::memshim
{
    // the guest memory: the caller passes guest RAM and its size (tests pass a fake RAM)
    struct Guest
    {
        uint8_t *ram = nullptr;
        uint32_t size = 0;
        template <class T> T get(uint32_t a) const // 0 outside the game's memory
        {
            T v{};
            a &= 0x1FFFFFFFu;
            if (ram && a >= ::gtasa::addr::kGuestRamLow && a <= size - sizeof v)
                std::memcpy(&v, ram + a, sizeof v);
            return v;
        }
    };

    enum class Res
    {
        Ok,      // translated
        Unknown, // not in the table: the thread stops
        Refused, // known, but not allowed (a write to a read-only field, a bad value)
    };

    // per script state (the search cursors of 0AE1-0AE3, matrices handed out)
    struct ScriptState
    {
        uint32_t cursor[3] = {0, 0, 0}; // ped, vehicle, object
        std::vector<std::pair<uint32_t, uint32_t>> matrices; // (matrix, owner entity) pointers this script read
    };

    // `what`: a short description of the translation (or of why not), for the log
    Res read(const Guest &g, ScriptState &st, uint32_t pcAddr, uint32_t size, uint32_t &out, std::string &what);
    Res write(const Guest &g, uint32_t pcAddr, uint32_t size, uint32_t value, std::string &what);

    // [sa] an address inside the PC's CTheScripts::ScriptSpace (main.scm's global variables): Ok with the byte offset of the same
    // variable in the console's ScriptSpace; Unknown when the address is not there; Refused for a variable with no counterpart.
    // pcNumbers: a replacement main.scm (a mod's own, numbered as on the PC) is running.
    Res scriptVariable(uint32_t pcAddr, uint32_t n, bool pcNumbers, uint32_t &ps2Offset, std::string &what);

    // kind 'c' ped, 'v' vehicle, 'j' object. 0 when the handle is not live.
    uint32_t pointerOf(const Guest &g, char kind, uint32_t handle);
    // the handle of the entity that starts at ptr; false when ptr is not the start of a live one
    bool handleOf(const Guest &g, char kind, uint32_t ptr, uint32_t &handle);
    // CLEO 0AE1 / 0AE2 / 0AE3: the next entity (from the script's cursor when `next`) within r of (x, y, z); players are
    // skipped (peds), dead peds / wrecked vehicles when passDead. Not found: false and the cursor starts over.
    bool randomInSphere(const Guest &g, ScriptState &st, char kind, float x, float y, float z, float r, bool next, bool passDead,
                        uint32_t &handle);

    // the live entity at or after pool place `slot`: its handle and pointer, slot = the place after it; false at the end
    bool nextEntity(const Guest &g, char kind, uint32_t &slot, uint32_t &handle, uint32_t &ptr);

    // [sa] 0EF8 (GET_MODEL_INFO) handed this model record to a script: its colour tables can be read at the PC's offsets (+0x2B0 ... +0x2D0)
    void noteModelInfo(uint32_t record);

    // the field table as text (`cleo memshim table`)
    std::string tableText();

    // [sa] Numbers inside the PC game's code that scripts write (the sandstorm particle's colour, which SA Snow Conversion's
    // Snow Tweaks turns white): the console has them as immediates in its generated code, so a write is kept here and a hook
    // of the function that uses them (sa_cleo.cpp installScm) applies it. False: no script wrote one, the game's colour stays.
    bool sandstormColour(float rgb[3]);
    void resetCodeNumbers(); // tests
}
