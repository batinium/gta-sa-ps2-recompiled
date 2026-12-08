// [sa] Mod manager: the table of file types a mod folder may hold, one handler per extension (docs/MODS.md "File types").
//
// The mod loader (sa_mods.cpp) asks this table about every file of a mod: what kind of file it is, whether its content is
// in the format the console game reads (PS2) or the PC game's, and what to say to the user when it cannot be used.
//
// Plug-in point for a drawer of PC-format models: register a handler for ".dff" / ".txd" with `acceptPc` set (and
// `hostDrawable = true`). The loader then offers every PC-format file of that extension to `acceptPc` instead of refusing it;
// when it returns true the file counts as loaded (by the host) and is not laid over the disc image. The registration is
// meant to happen once at start-up, before the first scan:
//
//   formats::Handler h = *formats::find(".dff");   // keep the probe
//   h.hostDrawable = true;
//   h.acceptPc = [](const formats::HostFile &f, std::string &note) { return drawer.add(f.mod, f.path, *f.data); };
//   formats::registerHandler(h);
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gtasa::mods::formats
{
    // What a file is to the loader.
    enum class Kind
    {
        Disc,    // replaces a disc file or an archive entry by name (models, textures, animations, collision ...)
        Data,    // a text data file that is merged line by line when it is a disc file (ide, dat, cfg ...)
        Script,  // a Lua script of the mod (runs in the game)
        Program, // code for the PC game (CLEO scripts, ASI plug-ins ...): never run
        Audio,   // sound banks, wav / mp3 / ogg replacements, text tables: not supported yet
        Archive, // a whole archive (.img, .zip, .rar ...): not unpacked by the loader
        Doc,     // readme, mod.ini ...: ignored
    };
    // The format of a file's content.
    enum class Format
    {
        Unchecked, // no probe, or not a file the probe knows
        Ps2,       // what the game reads
        Pc,        // the PC game's format: understood, but not readable by the game itself
        Invalid,   // damaged or not that kind of file
    };
    struct Probe
    {
        Format format = Format::Unchecked;
        std::string note; // short reason ("PC-format model (vertex arrays, not PS2 native geometry)")
    };
    // A PC-format file offered to a host drawer.
    struct HostFile
    {
        std::string mod;
        std::string rel; // path inside the mod folder
        std::filesystem::path path;
        std::shared_ptr<const std::vector<uint8_t>> data;
    };
    struct Handler
    {
        std::string ext;  // lower case with the dot: ".dff"
        std::string what; // "model", "texture dictionary", "CLEO script" ...
        Kind kind = Kind::Disc;
        std::function<Probe(const std::vector<uint8_t> &data)> probe; // may be empty
        bool hostDrawable = false;                                      // a host drawer takes the PC form of this extension
        std::function<bool(const HostFile &file, std::string &note)> acceptPc; // empty = nobody takes PC files
        // [sa] a file of this extension that matches no disc file (a loose texture named after a texture of a dictionary): the
        // host takes it when this returns true (the file counts as loaded; `note` says what it replaces). Empty = none.
        std::function<bool(const HostFile &file, std::string &note)> acceptLoose;
        bool hostFirst = false; // [sa] acceptLoose is asked before any disc path match (text tables, sa_textmod.h)
        std::string unsupported; // Program / Archive: why it is not used (shown to the user)
        std::string planned;     // a kind of mod the manager lists but the loader cannot use yet ("loose texture replacing a named texture")
        std::string converts;    // [sa] what the loader checks / converts before the game reads it (`mods formats`; sa_modconv.h)
    };

    // Replaces the handler of the same extension. Not thread-safe against scans: call at start-up.
    void registerHandler(Handler handler);
    // The handler of a lower-case extension with its dot (".dff"), or null.
    const Handler *find(const std::string &lowerExt);
    // ".dff" of "Infernus.DFF" (lower case), "" without one.
    std::string extensionOf(const std::string &fileName);
    // Every handler, for the documentation / the UI.
    std::vector<Handler> all();
    // The message for a PC-format file of this extension: "PC-format model: needs the host drawer" (or "... loaded by the host drawer").
    std::string pcMessage(const Handler &h);
}
