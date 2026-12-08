// [sa] Mod manager catalog: turns what the loader reported for a mod (sa_mods.h ModReport) into what the manager page shows:
// a card (name, author, version, category, status badge), the game things the mod replaces (file names resolved to vehicle /
// weapon names with the trainer's name lists), and its thumbnail.
//
// Thumbnails: a mod's own preview.png (mod.ini icon=) is decoded here (PNG only, 8 / 16 bit, not interlaced; JPEG is not
// supported). Without one, a registered ThumbnailProvider is asked; without that, the page draws a placeholder icon per category.
// A later step can register a provider that renders an offscreen turntable of the host-drawn PC model.
#pragma once

#include "game/sa_mods.h"
#include "game/sa_modmgr_meta.h"
#include "game/sa_modmgr_verdict.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gtasa::modmgr
{
    enum class Category { Vehicle, Weapon, Script, Data, Texture, Animation, Other };
    constexpr int kCategoryCount = 7;
    const char *categoryName(Category c);
    // Texture and animation mods are listed as categories but the loader cannot use them yet.
    bool categoryPlanned(Category c);

    enum class Badge { Loaded, LoadedWithSkips, NeedsDrawer, Planned, Unsupported, Overridden, Nothing, Off, Permission, Check };
    struct Replace
    {
        std::string text;    // "Cadrona (vehicle 527): model, textures"
        mods::ModDisc::FileStatus status;
    };
    struct Card
    {
        std::string folder, name, author, version, description, pack, preview;
        Category category = Category::Other; // the loader's view: picks the placeholder icon
        meta::CategoryInfo cats; // [sa] the shared categories (sa_modmgr_meta.h: file names + mod.ini category=), as the launcher shows them
        bool planned = false;
        Badge badge = Badge::Nothing;
        std::string badgeText, subtitle;
        int priority = 50;
        bool enabled = true;
        size_t activeFiles = 0, totalFiles = 0;
        uint64_t bytes = 0;
        std::vector<Replace> replaces;
        std::string searchText; // lower case: name, author, category, things
        // [sa] what the player reads: `description` is mod.ini's, else the first useful paragraph of the mod's readme, else `summary`.
        std::string summary;      // generated: "Replaces 3 cars (copcarla, ...), adds 104 models, 33 CLEO scripts, replaces main.scm."
        std::string descSource;   // "mod.ini", "readme", "generated"
        std::string readmeName, readme; // the mod's readme (normalised UTF-8, up to 64 KB); empty when there is none
        std::string edited;       // fields the player changed in the Mod Bay ("name,description"), from mod.ini edited=
        Verdict verdict;          // [sa] the primary chip (badge / badgeText show it) and the reasons behind it (sa_modmgr_verdict.h)
        int pcOnly = 0;           // PC plug-in files (.asi .dll .exe .cleo): the game does not need them, they are not a defect
    };
    Card makeCard(const mods::ModDisc::ModReport &mod);
    // [sa] A plugin's sentence about a mod (the texture memory it costs), added to the card's "What it changes" text. Any thread.
    using CardNoteProvider = std::function<std::string(const std::string &modName)>;
    void registerCardNote(CardNoteProvider provider);
    std::string cardNote(const std::string &modName);

    // "cadrona.dff" -> {"vehicle", "Cadrona", 527}; false when the name is not a known game model.
    struct Thing
    {
        std::string kind, name;
        int id = -1;
    };
    bool resolveModelFile(const std::string &leaf, Thing &out);

    // RGBA pixels for the card's picture.
    struct Thumbnail
    {
        int width = 0, height = 0;
        std::vector<uint8_t> rgba;
    };
    bool decodePng(const std::string &path, Thumbnail &out, std::string &why); // downscaled to at most 256 px
    // Asked for cards without a preview picture, on the main thread, once per card (until invalidateThumbnail). May return false.
    using ThumbnailProvider = std::function<bool(const Card &card, const mods::ModDisc::ModReport &mod, Thumbnail &out)>;
    void registerThumbnailProvider(ThumbnailProvider provider);
    bool askThumbnailProvider(const Card &card, const mods::ModDisc::ModReport &mod, Thumbnail &out);
    void invalidateThumbnail(const std::string &folder); // the provider has a new picture for this mod
    unsigned thumbnailGeneration(const std::string &folder); // changes when invalidateThumbnail was called
}
