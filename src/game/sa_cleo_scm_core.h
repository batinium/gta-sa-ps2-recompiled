// [sa] CLEO commands of a replacement main.scm (docs/CLEO.md "CLEO commands in main.scm"): the parts that need no game.
// The memory a script may reach through READ_MEMORY / WRITE_MEMORY and string pointers, the keys a text form types back into
// the script, and the test that tells a script's text entry loop from a menu. Header only: tools/cleo_scm_check.py.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace gtasa::cleoscm
{
    constexpr uint32_t kHeapBase = 0x7F000000u, kHeapLimit = 1u << 20; // ALLOCATE_MEMORY: not guest addresses
    constexpr uint32_t kTokenBase = 0x7E000000u, kTokenStep = 0x100u;   // a GXT key's text, as GetGxtString "returns" it
    constexpr size_t kMaxText = 255;

    struct Region
    {
        uint32_t base = 0, size = 0;
        uint8_t *host = nullptr;
    };

    // What READ_MEMORY / WRITE_MEMORY of a main.scm thread may touch: the guest regions given and the host heap.
    struct Memory
    {
        std::vector<uint8_t> heap;
        std::vector<std::string> tokens; // the GXT key of kTokenBase + index * kTokenStep

        uint32_t alloc(uint32_t n) // 0: too much
        {
            const size_t at = (heap.size() + 15u) & ~size_t(15);
            if (!n || n > kHeapLimit || at + n > kHeapLimit)
                return 0;
            heap.resize(at + n, 0);
            return kHeapBase + static_cast<uint32_t>(at);
        }
        uint8_t *at(const std::vector<Region> &regions, uint32_t addr, uint32_t n)
        {
            if (addr >= kHeapBase && addr - kHeapBase <= heap.size() && n <= heap.size() - (addr - kHeapBase))
                return heap.data() + (addr - kHeapBase);
            for (const Region &r : regions)
                if (r.host && addr >= r.base && addr - r.base <= r.size && n <= r.size - (addr - r.base))
                    return r.host + (addr - r.base);
            return nullptr;
        }
        bool read(const std::vector<Region> &regions, uint32_t addr, std::string &out) // a C string of at most kMaxText
        {
            out.clear();
            for (size_t i = 0; i <= kMaxText; ++i)
            {
                const uint8_t *p = at(regions, addr + static_cast<uint32_t>(i), 1);
                if (!p)
                    return false;
                if (!*p || i == kMaxText)
                    return true;
                out.push_back(static_cast<char>(*p));
            }
            return true;
        }
        bool write(const std::vector<Region> &regions, uint32_t addr, const std::string &text)
        {
            const uint32_t n = static_cast<uint32_t>(std::min(text.size(), kMaxText));
            uint8_t *p = at(regions, addr, n + 1);
            if (!p)
                return false;
            std::memcpy(p, text.data(), n);
            p[n] = 0;
            return true;
        }
        uint32_t token(const std::string &key)
        {
            for (size_t i = 0; i < tokens.size(); ++i)
                if (tokens[i] == key)
                    return kTokenBase + static_cast<uint32_t>(i) * kTokenStep;
            if (tokens.size() >= 256)
                return 0;
            tokens.push_back(key);
            return kTokenBase + static_cast<uint32_t>(tokens.size() - 1) * kTokenStep;
        }
        const std::string *keyOf(uint32_t addr) const
        {
            if (addr < kTokenBase || (addr - kTokenBase) % kTokenStep)
                return nullptr;
            const size_t i = (addr - kTokenBase) / kTokenStep;
            return i < tokens.size() ? &tokens[i] : nullptr;
        }
    };

    struct Key
    {
        uint8_t vk = 0; // Windows virtual key code
        bool shift = false;
    };
    constexpr uint8_t kVkBack = 8, kVkEnter = 13, kVkShift = 16;

    // The key a PC script reads for a character (the US layout its own entry loop decodes); false: it has none.
    inline bool scmKeyFor(char c, Key &k)
    {
        if (c >= 'a' && c <= 'z')
            return k = {static_cast<uint8_t>(c - 'a' + 'A'), false}, true;
        if (c >= 'A' && c <= 'Z')
            return k = {static_cast<uint8_t>(c), true}, true;
        if (c >= '0' && c <= '9')
            return k = {static_cast<uint8_t>(c), false}, true;
        if (c == ' ')
            return k = {32, false}, true;
        if (c == ',')
            return k = {188, false}, true;
        if (c == '.')
            return k = {190, false}, true;
        static const char shifted[] = ")!+?$%:/'("; // Shift + 0 .. 9
        for (int i = 0; i < 10; ++i)
            if (c == shifted[i])
                return k = {static_cast<uint8_t>('0' + i), true}, true;
        return false;
    }

    // erase the old text, type the new one, press Enter
    inline std::deque<Key> typedKeys(size_t erase, const std::string &text)
    {
        std::deque<Key> q(std::min(erase, kMaxText), Key{kVkBack, false});
        for (char c : text)
            if (Key k; scmKeyFor(c, k))
                q.push_back(k);
        q.push_back({kVkEnter, false});
        return q;
    }

    // Keys pressed for a script: each is down for the first test of it and up at the next one, so the script's own
    // "wait until not pressed" loop ends. A key the script never asks for is dropped after kStale frames.
    struct VirtualKeys
    {
        static constexpr uint64_t kStale = 30;
        std::deque<Key> queue;
        bool seen = false; // the front key was reported down
        uint64_t since = 0;

        void set(std::deque<Key> q, uint64_t frame)
        {
            queue = std::move(q);
            seen = false;
            since = frame;
        }
        bool busy() const { return !queue.empty(); }
        void pop(uint64_t frame)
        {
            queue.pop_front();
            seen = false;
            since = frame;
        }
        bool test(uint32_t vk, uint64_t frame)
        {
            while (!queue.empty() && !seen && frame - since > kStale)
                pop(frame);
            if (queue.empty())
                return false;
            const Key k = queue.front();
            if (vk == kVkShift)
                return seen && k.shift;
            if (vk != k.vk)
                return false;
            if (!seen)
                return seen = true;
            pop(frame);
            return false;
        }
    };

    // A text entry loop tests Backspace, the digits and then Enter in one frame; letters too when it takes text. A menu that
    // only accepts Enter beside a pad button does not.
    struct EntryWatch
    {
        enum Kind { None, Number, Text };
        uint64_t frame = 0;
        bool back = false;
        uint32_t digits = 0, letters = 0; // bit per key

        Kind saw(uint32_t vk, uint64_t now)
        {
            if (now != frame)
            {
                frame = now;
                back = false;
                digits = letters = 0;
            }
            if (vk == kVkBack)
                back = true;
            else if (vk >= '0' && vk <= '9')
                digits |= 1u << (vk - '0');
            else if (vk >= 'A' && vk <= 'Z')
                letters |= 1u << (vk - 'A');
            if (vk != kVkEnter || !back)
                return None;
            auto count = [](uint32_t m) {
                int n = 0;
                for (; m; m &= m - 1)
                    ++n;
                return n;
            };
            return count(letters) >= 20 ? Text : count(digits) >= 10 ? Number : None;
        }
    };

    // ---- a script's turn ----
    // The PC runs a script until it waits: nobody can disappear between its "is he there" and the command after it. Here all scripts share
    // a time limit per frame. A script that has not begun waits for the next frame; one that has begun gets to its WAIT, up to a far
    // higher limit. One that never waits (cut kPatientCuts frames in a row) falls back to the small limits, so the game stays playable.
    constexpr int kPatientCuts = 8;
    constexpr double kTurnMs = 40.0;
    inline int turnSteps(int perFrame, int cutsInRow) { return cutsInRow < kPatientCuts ? perFrame * 10 : perFrame; }
    inline double turnMs(double perFrame, int cutsInRow) { return cutsInRow < kPatientCuts ? std::max(perFrame, kTurnMs) : perFrame; }
    inline bool turnMayBegin(double spentMs, double perFrame, int stepsSoFar) { return stepsSoFar > 0 || spentMs <= perFrame; }

    // ---- somebody a script knew is gone ----
    // The PC's lookup answers "nobody" for such a number, and a handler that does not look at that answer crashes the game. Here the
    // script goes on: a command without an answer is skipped, a test says no, an amount is 0, a handle is -1, a place stays as it was.
    inline bool wasHandle(uint32_t v, uint32_t poolSize) { return v != 0 && (v >> 8) < poolSize && (v & 0xFFu) < 0x80u; }
    enum class GoneOut
    {
        Keep,  // the variable stays as it is
        Zero,  // 0
        None,  // -1
        Unsafe // text or a list: the script stops
    };
    inline GoneOut goneOut(char kind) // the operand kinds of sa_cleo_opcodes.inc
    {
        switch (kind)
        {
        case 'I': return GoneOut::Zero;
        case 'C': case 'V': case 'J': return GoneOut::None;
        case 'F': case 'N': return GoneOut::Keep;
        default: return GoneOut::Unsafe;
        }
    }
}
