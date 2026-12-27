// [sa] The clothes builder's colours (CLOTHES.NM): a tree of at most 374 nodes in the scratchpad that takes every pixel of a mixed texture and is
// made smaller whenever it holds too many colours; then every pixel asks it for its number. Two thirds of the work of building a CJ. The same steps
// as the game's own code, on the game's own memory, with every byte the same afterwards (tools/clothes_colors_check.py runs both).
// Own disassembly 2026-12-23: 0x8944E0 / 0x88E9F0 add, 0x88DE30 a node's add, 0x88DCF0 which node to fold, 0x88D9E0 / 0x88F430 throw away, 0x88F490 take a new
// one, 0x894520 / 0x88E660 look up. The game's code is generated for each build from the player's disc; nothing of it is here.
#pragma once

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>

class PS2Runtime;

namespace gtasa::clothescolors
{
    // sa_clothes_colors.cpp. SA_CLOTHES_COLORS=0: the game's own; `net clothes colours on|off|check` while it runs. check: both do every pixel, the
    // game's result stays, and what differs is counted
    void installPixelOrder(PS2Runtime &runtime); // at the start: the order of a texture's pixels (sa_clothes_mix.h)
    void clothesOverlayLoaded(PS2Runtime &runtime, const char *name); // when the clothes overlay is there
    enum class Way
    {
        Game,
        Ours,
        Check
    };
    void setColourWay(Way way);
    std::string coloursReport(); // "colours=1 pixels=N checked=N differed=N"

    // where the game keeps it all (sa_addr.h `look`)
    struct Places
    {
        uint32_t pool, depth, full, fold, foldPixels; // the list of nodes; the level being worked on; no node was free; the node to fold, its pixels
        uint32_t nodeTable, rootAdd, nodeAdd;         // a node's function table, and the two functions the tables must name for ours to fit
        uint32_t root, clear;                         // the tree itself; a clear pixel was seen
    };

    class Tree
    {
    public:
        Tree(uint8_t *ram, uint32_t ramMask, uint8_t *pad, const Places &places) : m_ram(ram), m_mask(ramMask), m_pad(pad), p(places) {}

        // are the functions behind the tables the ones we stand for?
        bool fits() const { return get<uint32_t>(get<uint32_t>(p.root) + 8u) == p.rootAdd && get<uint32_t>(p.nodeTable + 8u) == p.nodeAdd; }

        // 0x8944E0, 0x88E9F0: one more pixel, r g b a at `colour`. 1: a colour that was not there yet
        uint32_t add(uint32_t colour)
        {
            const uint32_t root = p.root, r = get<uint8_t>(colour), g = get<uint8_t>(colour + 1u), b = get<uint8_t>(colour + 2u);
            if (get<uint8_t>(colour + 3u) == 0u)
                put<uint32_t>(p.clear, 1);
            for (;;)
            {
                put<uint8_t>(p.full, 0);
                put<uint32_t>(p.depth, 0);
                const bool isNew = addTo(root, r, g, b) != 0u;
                if (isNew)
                    put<int32_t>(root + kRoom, get<int32_t>(root + kRoom) - 1);
                if (isNew ? get<int32_t>(root + kRoom) > 0 : get<uint8_t>(p.full) == 0u)
                    return isNew ? 1u : 0u;
                foldOne(root);
                if (isNew)
                    return 1u;
                // no node was free: the pixel is asked again
            }
        }

        // 0x894520, 0x88E660: the number of the colour nearest to this one, 0 for a clear one. False: no leaf within the tree's depth, nothing decided
        bool find(uint32_t colour, uint32_t &number) const
        {
            const uint32_t r = get<uint8_t>(colour), g = get<uint8_t>(colour + 1u), b = get<uint8_t>(colour + 2u);
            if (get<uint8_t>(colour + 3u) == 0u)
                return number = 0, true;
            uint32_t node = p.root;
            for (int level = 0; level <= 8; ++level)
            {
                if (get<uint8_t>(node + kLeaf) != 0u)
                    return number = get<uint32_t>(node + kPixels), true;
                node = nodeAt(get<int16_t>(node + kChildren + 2u * branch(level, r, g, b)));
                if (!node)
                    return false;
            }
            return false;
        }

    private:
        static constexpr uint32_t kPixels = 0x4u, kLeaf = 0x8u, kChildren = 0xAu, kRed = 0x1Cu, kGreen = 0x20u, kBlue = 0x24u, kNode = 40u;
#ifdef CLOTHES_COLORS_BREAK // (the check's own check: the last of two equal nodes instead of the first)
        static constexpr int32_t kSlack = 1;
#else
        static constexpr int32_t kSlack = 0;
#endif
        static constexpr uint32_t kRoom = 0x28u; // of the root: colours that still have room

        uint8_t *at(uint32_t address) const { return (address >> 28) == 7u ? m_pad + (address & 0x3FFFu) : m_ram + (address & m_mask); }
        template <class T>
        T get(uint32_t address) const
        {
            T v;
            std::memcpy(&v, at(address), sizeof v);
            return v;
        }
        template <class T>
        void put(uint32_t address, T v) { std::memcpy(at(address), &v, sizeof v); }

        // the bit of each colour at this level, red first. Past the eighth nothing is left of them
        static uint32_t branch(int level, uint32_t r, uint32_t g, uint32_t b)
        {
            return ((r << level) & 0x80u) >> 5 | ((g << level) & 0x80u) >> 6 | ((b << level) & 0x80u) >> 7;
        }

        // the list: the nodes, a byte for each (0x80: free; how often it was taken), how many, the last one taken
        uint32_t nodeAt(int32_t k) const { return get<uint8_t>(get<uint32_t>(p.pool + 4u) + k) & 0x80u ? 0u : get<uint32_t>(p.pool) + kNode * k; }
        int32_t numberOf(uint32_t node) const { return static_cast<int32_t>(node - get<uint32_t>(p.pool)) / static_cast<int32_t>(kNode); }
        uint32_t take()
        {
            const uint32_t state = get<uint32_t>(p.pool + 4u);
            const int32_t many = get<int32_t>(p.pool + 8u);
            int32_t k = get<int32_t>(p.pool + 12u);
            bool round = false;
            do
            {
                if (++k == many)
                {
                    k = 0;
                    if (round)
                        return put<int32_t>(p.pool + 12u, 0), 0u;
                    round = true;
                }
            } while (!(get<uint8_t>(state + k) & 0x80u));
            put<int32_t>(p.pool + 12u, k);
            put<uint8_t>(state + k, static_cast<uint8_t>(((get<uint8_t>(state + k) & 0x7Fu) + 1u) & 0x7Fu));
            return get<uint32_t>(p.pool) + kNode * k;
        }
        void giveBack(uint32_t node)
        {
            const int32_t k = numberOf(node);
            const uint32_t state = get<uint32_t>(p.pool + 4u) + k;
            put<uint8_t>(state, get<uint8_t>(state) | 0x80u);
            if (k < get<int32_t>(p.pool + 12u))
                put<int32_t>(p.pool + 12u, k);
        }

        void clear(uint32_t node)
        {
            put<uint32_t>(node, p.nodeTable);
            for (const uint32_t field : {kPixels, kRed, kGreen, kBlue})
                put<uint32_t>(node + field, 0);
        }
        void dropChildren(uint32_t node)
        {
            for (uint32_t c = node + kChildren; c != node + kChildren + 16u; c += 2u)
                if (const int32_t k = get<int16_t>(c); k >= 0)
                {
                    drop(nodeAt(k));
                    put<int16_t>(c, -1);
                }
        }
        void drop(uint32_t node)
        {
            if (!node)
                return;
            clear(node);
            dropChildren(node);
            put<uint8_t>(node + kLeaf, 0);
            giveBack(node);
        }

        // 0x88DE30: 1 when the pixel is the first of its leaf
        uint32_t addTo(uint32_t node, uint32_t r, uint32_t g, uint32_t b)
        {
            const int32_t level = get<int32_t>(p.depth);
            put<int32_t>(p.depth, level + 1);
            put<uint32_t>(node + kRed, get<uint32_t>(node + kRed) + r);
            put<uint32_t>(node + kGreen, get<uint32_t>(node + kGreen) + g);
            put<uint32_t>(node + kBlue, get<uint32_t>(node + kBlue) + b);
            put<uint32_t>(node + kPixels, get<uint32_t>(node + kPixels) + 1u);
            if (level + 1 == 8 || get<uint8_t>(node + kLeaf) == 1u)
            {
                put<uint32_t>(p.depth, 0);
                put<uint8_t>(node + kLeaf, 1);
                dropChildren(node);
                return get<uint32_t>(node + kPixels) == 1u;
            }
            const uint32_t slot = node + kChildren + 2u * branch(level, r, g, b);
            uint32_t child;
            if (const int32_t k = get<int16_t>(slot); k >= 0)
                child = nodeAt(k);
            else if ((child = take()) != 0u)
            {
                clear(child);
                for (uint32_t c = 0; c < 8u; ++c)
                    put<int16_t>(child + kChildren + 2u * c, -1);
                put<uint8_t>(child + kLeaf, 0);
                put<int16_t>(slot, static_cast<int16_t>(numberOf(child)));
            }
            else
                return put<uint8_t>(p.full, 1), 0u;
            const uint32_t isNew = addTo(child, r, g, b);
            if (get<uint8_t>(p.full) == 0u || get<int32_t>(child + kPixels) >= 2)
                return isNew;
            drop(child); // no node was free further down, and this one was made on the way
            put<int16_t>(slot, -1);
            return 0u;
        }

        // 0x88DCF0: of the nodes with two branches or more the one with the fewest pixels
        void lookForFold(uint32_t node)
        {
            if (get<uint8_t>(node + kLeaf) == 1u)
                return;
            put<int32_t>(p.depth, get<int32_t>(p.depth) + 1);
            int branches = 0;
            int32_t pixels = 0;
            for (uint32_t c = 0; c < 8u; ++c)
                if (const int32_t k = get<int16_t>(node + kChildren + 2u * c); k >= 0)
                {
                    const uint32_t child = nodeAt(k);
                    ++branches;
                    lookForFold(child);
                    pixels += get<int32_t>(child + kPixels);
                }
            if (branches >= 2 && (pixels < get<int32_t>(p.foldPixels) + kSlack || get<uint32_t>(p.fold) == 0u))
            {
                put<int32_t>(p.foldPixels, pixels);
                put<uint32_t>(p.fold, node);
            }
            put<int32_t>(p.depth, get<int32_t>(p.depth) - 1);
        }
        void foldOne(uint32_t root)
        {
            put<uint32_t>(p.fold, 0);
            lookForFold(root);
            const uint32_t node = get<uint32_t>(p.fold);
            int32_t branches = 0;
            for (uint32_t c = 0; c < 8u; ++c)
                branches += get<int16_t>(node + kChildren + 2u * c) >= 0;
            put<int32_t>(root + kRoom, get<int32_t>(root + kRoom) + branches - 1);
            put<uint8_t>(node + kLeaf, 1);
            dropChildren(node);
        }

        uint8_t *m_ram;
        uint32_t m_mask;
        uint8_t *m_pad;
        const Places &p;
    };
}
