// [sa] CLEO+ and plug-in commands run by the host (sa_cleo_plus_opcodes.inc; and CLEO's SCAN_STRING): switch tables, ini files, lists, distance tests,
// a few game-state reads. Kept out of sa_cleo.cpp: that file hands each command to run() through an Env (its operands, its
// variables, its mod folder); this file knows nothing about threads. Docs: docs/CLEO.md "CLEO+ and plug-in commands".
// Nothing here calls PC code; files stay inside the mod folder (Env::resolve), 1 MB each. The commands about people, cars, tasks and
// memory are in sa_cleo_ext.cpp (runExt); memory means the script's own blocks and the table of sa_cleo_memshim.h, nothing else.
#pragma once

#include "game/sa_cleo_memshim.h"
#include "game/sa_wideids.h"

#include <cstddef>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace gtasa::cleo::plus
{
    constexpr size_t kMaxFileBytes = 0x7FFFFFFFu; // the biggest file a script may load, read or write: a script's file positions are signed 32-bit numbers
    // what one command of a script can see and do (implemented in sa_cleo.cpp over a thread and its decoded operands)
    class Env
    {
    public:
        virtual ~Env() = default;
        std::string err; // set by a failing call here or in run()
        virtual size_t count() const = 0;                          // operands
        virtual bool num(size_t i, uint32_t &v) = 0;               // a number operand (an int or the bits of a float)
        virtual bool text(size_t i, std::string &t) = 0;           // a text operand (literal or string variable)
        virtual bool store(size_t i, uint32_t v) = 0;              // an output variable
        virtual bool storeText(size_t i, const std::string &t) = 0;
        virtual uint32_t label(size_t i) = 0;                      // a label operand as a file offset
        virtual void cond(bool r) = 0;                             // the command's condition result (the NOT flag is applied)
        virtual bool jump(uint32_t offset) = 0;                    // continue at offset (inside the script file)
        virtual uint32_t next() const = 0;                         // offset after this command
        virtual bool operandsAt(uint32_t offset, uint16_t id, std::vector<uint32_t> &vals, uint32_t &len) = 0; // numbers of the command there
        // file inside the mod folder (never outside); forWrite: it may not exist yet
        virtual bool resolve(const std::string &rel, bool forWrite, std::filesystem::path &out) = 0;
        virtual bool keyDown(uint32_t vk) = 0;
        virtual bool padInUse() = 0;                               // the player used a gamepad or the touch pad last, not the keyboard / mouse
        virtual uint64_t frame() const = 0;
        virtual bool entityPos(char kind, uint32_t handle, float p[3]) = 0; // false: not a live entity
        virtual uint32_t rd32(uint32_t guestAddr) = 0;             // 0 outside guest RAM
        virtual memshim::Guest guest() { return {}; }              // the game's memory (sa_cleo_ext.cpp)
        virtual bool memory(uint32_t, uint32_t, uint32_t, uint32_t &, bool) { return err = "no memory here", false; } // base, offset, size, value, write
        virtual uint64_t serial() const { return 0; }              // the script's number
        virtual bool library(const std::string &, uint32_t &h) { h = 0; return false; } // GET_LOADED_LIBRARY: the parts this build stands in for
        virtual bool discModel(const std::string &) { return false; } // [sa] the disc has <name>.dff (a special character the game can load)
        virtual bool mayWriteGlobals() { return false; }                 // [sa] the mod's scripts may write the game's script variables
        // [sa] CLEO 4's text files and folders (0AD5-0ADA, 0AE6, 0B03, 0B05)
        struct File
        {
            std::iostream *io = nullptr;  // an open file of the script (0A9A)
            bool *eof = nullptr;          // its end-of-file mark: a read met the end (C's feof); a seek clears it
            bool text = false;            // opened without 'b': a line end "\r\n" reads as "\n" (Windows' text mode)
            std::filesystem::path dir;    // the folder it is in (the disk's reserve)
        };
        virtual bool file(uint32_t, File &) { return err = "file handle not open", false; }
        virtual bool format(const std::string &, size_t, std::string &) { return err = "no format here", false; } // 0AD3's format, values from operand `first` on
        virtual bool resolveDir(const std::string &, std::filesystem::path &) { return false; } // an existing folder inside the script's own mod ("" the mod folder)

        // What the game has to do for a command (Res::Call): one script command, or a function of the game (fn). Then, `then`.
        struct Forward
        {
            enum Then { Nothing, Blocked, Keep, Needed } then = Nothing; // Blocked: 0D3A's answer; Keep: the new object outlives a mission;
                                                                         // Needed: the script owns `handle` of `kind` now
            uint16_t id = 0;
            uint32_t fn = 0;
            std::vector<uint32_t> args;
            int out = -1;       // the operand that takes the command's result
            char kind = 0;      // Needed, and what a creation makes
            uint32_t handle = 0;
            // [sa] a function of the game (fn) with more than four arguments, data it points at, and what it gave back:
            // `setup` writes the call's data into the scratch (guest memory) and sets args / t / stack / sp; `after` reads the answer
            struct Done
            {
                std::vector<std::pair<int, uint32_t>> vars;   // (operand, value) for the script's output variables
                std::vector<std::pair<uint32_t, uint32_t>> words; // (address in the script's own memory, value)
                int cond = -1;                                // the command's condition: 0 / 1, -1 none
            };
            uint32_t t[4] = {};
            uint64_t stack[4] = {};
            uint32_t sp = 0;
            std::function<void(uint8_t *ram, uint32_t scratch, Forward &f)> setup;
            std::function<void(const uint8_t *ram, uint32_t scratch, uint32_t v0, Done &d)> after;
            bool again = false; // the command runs once more after the call (a model it needs was asked for)
        } forward;
    };

    struct List
    {
        std::vector<uint32_t> nums;
        std::vector<std::string> strs;
    };
    struct Lists // of all scripts: one script may hand its list to another (a handle in a variable)
    {
        struct Slot
        {
            List list;
            uint64_t owner = 0; // the script that made it, 0 = free
        };
        std::vector<Slot> slots; // handle = index + 1
        void release(uint64_t owner); // the script ended
    };
    // a start for a script's random numbers: never 0, another one for every script and every session
    inline uint32_t freshSeed()
    {
        static std::atomic<uint32_t> n{static_cast<uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count())};
        uint32_t x = n += 0x9E3779B9u;
        x = (x ^ (x >> 16)) * 0x45D9F3Bu;
        x ^= x >> 16;
        return x ? x : 1u;
    }
    struct State // one per script thread
    {
        std::shared_ptr<Lists> lists = std::make_shared<Lists>();
        uint64_t owner = 1;
        uint32_t rng = freshSeed(); // [sa] each script its own dice: with one fixed start every new Urbanize scene rolled the same numbers
        uint64_t keyFrame[256] = {};
        bool keyPrev[256] = {}, keyNow[256] = {};
        uint32_t modelTries = 0; // [sa] 0F02 / 0F04: how often the model was asked for and was not there yet
        struct Search // [sa] 0AE6-0AE8: the names a file search found, and the next one
        {
            std::vector<std::string> names;
            size_t next = 0;
        };
        std::map<uint32_t, Search> searches;
        uint32_t nextSearch = 1;
    };

    enum class Res
    {
        Ok,     // done, continue after the command
        Jumped, // done, Env::jump was called
        Fail,   // the script stops with Env::err
        Call,   // the game does Env::forward, then the script goes on after the command
        NotMine // the id is not a command of this file
    };
    inline float bitsF(uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; }
    inline uint32_t fBits(float f) { uint32_t v; std::memcpy(&v, &f, 4); return v; }
    Res run(Env &e, State &st, uint16_t id);
    bool moreCommandsOff(uint16_t id); // [sa] SA_CLEO_MORE_OPS=0: the commands added on 2026-12-23 stop the script, as before
    bool fileFull(const std::filesystem::path &dir, std::streamoff pos, size_t n); // a script's file has no room for n more bytes at pos: the 2 GB a script can count to, or the disk's reserve (asked every 64 KB)
    Res runExt(Env &e, State &st, uint16_t id); // sa_cleo_ext.cpp; run() asks it last
    void forgetAll();                           // a game was loaded: the numbers scripts kept for people and cars mean nothing now
    inline uint32_t modelRecord(const memshim::Guest &g, uint32_t id) { return id < wideids::kModelSlots ? g.get<uint32_t>(wideids::kModelInfoPtrs + 4 * id) : 0; } // the game's record of a model, 0 none
    // the model is loaded (its streaming entry's state is 1)
    inline bool modelInMemory(const memshim::Guest &g, uint32_t id) { return modelRecord(g, id) && (g.get<uint8_t>(wideids::kStreamingInfo + 12 * id + 6) & 7) == 1; }
    void gangStrengths(const memshim::Guest &g, const float at[3], uint8_t *out); // 17 bytes: the ten gangs' strengths in the zone there, then the zone's dealers and so on
    uint32_t modelByName(const memshim::Guest &g, const std::string &name); // the id of a model the game knows, ~0 none
    // [sa] a function of the PC game that scripts call by its address (0AA5 / 0AA7) and that the console game has too: its console address
    // and argument count, 0 when there is none. Only functions whose arguments and answer are plain numbers
    uint32_t pcFunction(uint32_t pcAddr, uint32_t &args);
    uint32_t pcMethod(uint32_t pcAddr, uint32_t &args); // [sa] the same for 0AA6 (a method: `this` first)
}
