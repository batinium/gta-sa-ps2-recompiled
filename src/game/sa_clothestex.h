// [sa] CJ's clothes from a PC mod's player.img (docs/MODS.md "CJ's clothes").
//
// The game builds CJ's body textures on the CPU: skin, clothes and tattoos of MODELS/PLAYER.IMG are blended into new
// textures, so the by-content replacement of sa_texmod.h never sees them. Instead the console dictionary the game reads
// from PLAYER.IMG is given the PC texture's picture: same layout, same size, same byte count (8-bit with a 256-colour
// palette, swizzled), only the indices and the palette differ. The game then composes CJ from the mod's clothes itself.
// The shapes (.dff, sa_clothesmesh.h) may be bigger than the disc's: for them the archive gets a place of its own behind the disc
// (Window), with room for every entry, and the directory the game reads there says where the bigger entries are.
// No game code, no runtime: the unit test (tools/tests/clothestex_test.cpp) builds it with core/rw/teximage and rwpc alone.
#pragma once

#include "core/rw/rwpc.h"
#include "runtime/ps2_disc_image.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sa::clothes
{
    // Byte index of texel (x, y) in a swizzled PSMT8 buffer `width` texels wide (sent to the GS as PSMCT32)
    size_t swizzle8(uint32_t x, uint32_t y, uint32_t width);

    // Writes the PC textures' pictures into a console dictionary in place (the size does not change). A texture takes the
    // PC texture of its name; a dictionary with one texture takes the only PC texture whatever its name (PC packs reuse a
    // texture under another item's file name). Pictures are resampled to the console size, mip levels included.
    // Returns the number of textures written; `notes` gets one line per console texture that was not.
    size_t patchPs2Txd(std::vector<uint8_t> &ps2, const std::vector<core::rw::pc::Texture> &pc, std::vector<std::string> &notes);

    struct ImgEntry
    {
        std::string name;     // lowercase
        uint64_t offset = 0;  // bytes from the start of the disc
        uint64_t bytes = 0;
        uint32_t number = 0;  // in the directory
    };
    // The directory of a VER2 archive at disc byte `base` of `size` bytes; false: not one
    bool listImg(const IPS2DiscImage &disc, uint64_t base, uint64_t size, std::vector<ImgEntry> &out);

    // Room for entries that outgrow their place. The game keeps an entry's place as 20 bits of sectors from the archive's start and
    // reads PLAYER.IMG's directory anew each time it builds CJ, so a mod switched on or off meanwhile counts too.
    struct Window
    {
        static constexpr uint32_t kSectors = 1u << 20;
        uint32_t at = 0; // first sector of the archive's new place, a free range of kSectors below 2^24; 0: the archive stays where it is
        std::function<std::unordered_set<std::string>()> names; // the entries that may grow, asked once per generation
    };

    // The disc as the game reads it, with the entries of one archive rewritten on the way: `patch` gets an entry's name and
    // its bytes (as the layer below serves them) and says whether it changed them (their size only when Window::names has it). The
    // answer is kept until `generation` changes. Everything else is passed through.
    class OverlayDisc : public IPS2DiscImage
    {
    public:
        using Patch = std::function<bool(const std::string &name, std::vector<uint8_t> &bytes)>;
        using Generation = std::function<uint64_t()>;

        // `archive`: the disc path of the .img; no such archive = everything passes through (entries() empty)
        OverlayDisc(IPS2DiscImage &lower, const std::string &archive, Generation generation, Patch patch, Window window = {});
        const std::vector<ImgEntry> &entries() const { return m_entries; } // ascending by offset; fixed after construction

        bool moved() const { return m_window.at != 0; } // entries can grow (the archive's directory record was found)
        uint32_t mostBytes() const { return m_slot * 2048u; } // of an entry that grew
        bool findFile(std::string_view path, uint32_t &lsn, uint32_t &size, bool &dir) const override;
        bool readBytes(uint64_t offset, size_t count, void *dst) const override;
        uint32_t totalSectors() const override;
        bool listDirectory(std::string_view path, std::vector<DirEntry> &out) const override;

    private:
        struct Made // what `patch` made of an entry
        {
            std::shared_ptr<const std::vector<uint8_t>> bytes; // null: left as it is, or grown and dropped again to save memory
            uint32_t grown = 0;                                // sectors, when it does not fit its old place
        };
        void renew() const;                         // m_mutex held: a new generation forgets everything
        const Made &made(size_t index) const;       // m_mutex held
        void patchPlaces(uint64_t offset, size_t count, uint8_t *dst) const; // the entries where the disc has them
        void readWindow(uint64_t rel, size_t count, uint8_t *dst) const;
        IPS2DiscImage &m_lower;
        Generation m_generation;
        Patch m_patch;
        std::vector<ImgEntry> m_entries;
        mutable std::mutex m_mutex; // the cache
        mutable uint64_t m_gen = ~0ull;
        mutable std::unordered_map<size_t, Made> m_cache;
        mutable std::unordered_set<std::string> m_names; // Window::names of this generation
        mutable size_t m_grownBytes = 0;                 // held in m_cache for entries that grew
        Window m_window;
        uint32_t m_lsn = 0, m_size = 0; // the archive on the disc
        uint32_t m_slot = 0;            // sectors per entry behind the archive in its window
        uint64_t m_record = 0;          // disc byte of the archive's ISO directory record
    };
}
