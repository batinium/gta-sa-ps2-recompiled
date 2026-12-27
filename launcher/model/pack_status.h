// The game pack on a phone (docs/ANDROID.md "The game pack"): what is installed, whether it fits this app, whether it is
// whole, and how a new one is imported. One implementation for every platform: the Android app's launcher is this one (its
// old Java GamePack is gone).
//
// A pack is one file, GTASARecompiled-pack.sapack (another game's: core/game.h packFileName): a zip of pack.json (format, game, the interface id of the runtime it
// was built against, the disc executable's SHA-1, the library's size and SHA-256) and lib<game>_game.so. Importing it puts
// the library, read-only, and pack.json into the app's pack folder (Android: files/pack). The launcher reads that folder
// for the Pack card and Setup step; the game's native side checks it once more when it loads the library.
//
// What is platform-specific is how the bytes arrive (Android's document picker gives a content:// URI, iOS a security
// scoped URL): the platform's importer hook (PackImporter) gets a PackSource and the pack folder. The portable one here
// reads a path or a file descriptor, which is all a desktop test and an iOS sandbox need; Android's
// (launcher/model/android_bridge.cpp) opens the picked document's descriptor and hands it to this one. A deflated library is
// inflated as a stream (zlib build): never held whole in memory.
#pragma once

#include "core/game.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace launcher::pack
{
    // What this app expects of a pack. `abi` is the interface id (SA_PACK_ABI, made by CMake for the app and the pack
    // alike); empty = not known (a desktop run), and then no pack is called old.
    struct Expect
    {
        uint32_t format = 1;                                                  // src/android/pack_abi.h kFormat
        std::string game = core::kGame.id;
        std::string abi;
        // What the app does NOT hold a pack to: the commit, the version, the date. Only what really stops a pack from working
        // refuses it (checkInfo): format, game, `abi`, the processor baseline, `layout`, a `content_rev` below `minRevision`,
        // the disc's executable, the library. The rest is `content`:
        //   content: the id (tools/pack_content.py, SA_PACK_CONTENT, made the same way for the app, the computer's pack and the
        //   phone's) of what the pack's code is made of; empty = not known (a desktop run): then no pack is called newer or older.
        //   A pack with another id, or none (made by 0.1.0 / 0.1.1), still plays: Status::newer is set and the player is told
        //   once, calmly, that a newer pack can be made.
        std::string content;
        // the guest addresses the app's tables sit at ("SA_CARGEN_BASE=...,..."), as pack.json's `layout` says them for the pack
        // (tools/pack_content.py layout_from_flags: what the app was compiled with); empty = not known. Another layout in a pack is refused: the code would read
        // other memory than the app. A pack without one is accepted.
        std::string layout;
        // THE place to say a pack made before some change no longer works with this app: tools/pack_content.py MIN_REVISION
        // (SA_PACK_MIN_REVISION). A pack's `content_rev` below it is refused ("revision"); default 0: never.
        int minRevision = 0;
        // the fix a pack has to have (tools/pack_content.py PACK_REVISION, SA_PACK_REVISION; 0 = none): a pack with a lower
        // `content_rev` still plays, but Status::fixWanted is set and the player is told what it lacks (launcher/model/fixes.h)
        int revision = 0;
        std::string elfSha1 = core::kTitles[0].elfSha1;
        std::string library = std::string("lib") + core::kGame.id + "_game.so"; // (with several titles all three are the shown one's: expected())
        std::string appVersion;                                               // VERSION's first line, for the text only
        // The processor this app runs on, for the pack's `arch` (pack.json): "armv8.0" = no LSE atomics or RDM (a Cortex-A53 /
        // A73 phone: Snapdragon 662, 680), then only a pack built for "armv8.0" runs; "armv8.2" = every pack runs; empty = not
        // known (a desktop run, iOS): no check. cpuBaseline() reads it on Android; SA_PACK_CPU overrides it (tests).
        std::string cpu;
    };
    // "armv8.2" when this processor has LSE atomics, RDM and CRC32 (HWCAP_ATOMICS, ASIMDRDM, CRC32), "armv8.0" when it is an
    // arm64 Android phone without them, else "" (SA_PACK_CPU=armv8.0|armv8.2 says it for a test)
    std::string cpuBaseline();
    // what pack.json says the library needs: its `arch`, and "armv8.2" for a pack made before the field (tools/device_pack.py
    // arch_name: the -march it was built with)
    std::string packArch(const std::string &arch);
    // the app's: SA_PACK_ABI when it was compiled in, else the environment's SA_PACK_ABI (desktop runs), unless set
    const Expect &expected();
    void setExpected(const Expect &expect);

    // where the installed pack is: SA_PACK_DIR, else <app>/pack; a folder in it for each title when there are several
    std::filesystem::path installedIn(const std::filesystem::path &app);
    // how a pack's file name ends: ".sapack", ".bullypack"
    std::string fileEnding();
    constexpr const char *kInfoName = "pack.json";

    enum class State
    {
        None,  // no pack imported
        Ready, // there, fits this app, whole
        Old,   // made for another version of the app: prepare it again
        Bad,   // there, but not usable (damaged, another game, another format, no description)
    };

    // The answer of every check here. `code` says why, for the code and the tests; the player's text is line() / help().
    //   none, ok, fix (ready, but made before a fix every player should have), newer (ready, but another content id: a newer pack can be made), unknown (ready, the pack names no content
    //   id: made by 0.1.0 / 0.1.1), abi, revision, layout, arch (built for a newer processor than this phone's), no_info, format, game, elf, library, no_library, not_elf, size, damaged, not_pack, unreadable,
    //   no_inflate, no_space, store
    struct Status
    {
        State state = State::None;
        std::string code = "none";
        uint64_t size = 0;      // the library's size in bytes (pack.json's when only the description was read)
        std::string source;     // the version of the source it was built from ("0.1.0 (a1b2c3d4e5)")
        std::string abi;        // the pack's interface id
        std::string commit;     // the commit of the source it was made from ("" = not named); shown, never compared
        std::string content;    // the pack's content id ("" = not named)
        int revision = 0;       // its content_rev (0 = not named)
        std::string arch;       // the processor baseline it was built for (packArch of pack.json's `arch`)
        int64_t made = 0;       // when it was made (seconds since 1970), 0 = unknown
        bool verified = false;  // the library's SHA-256 was read and matched
        bool newer = false;     // Ready, but made from other content than this app's (or none named): works, a newer one can be made
        int fixWanted = 0;      // Ready, but it lacks a fix: the app's `revision` (the pack's own is `revision`); 0 = nothing is missing
        bool ready() const { return state == State::Ready; }
    };

    // ---- what is installed ------------------------------------------------------------------------------------------
    // The pack folder's library and pack.json against what the app expects. Cheap by default (the files' sizes); `deep`
    // reads the library and compares its SHA-256 (a second or two on a phone: the self-test, and after an import).
    Status inspect(const std::filesystem::path &packDir, const Expect &expect, bool deep = false);

    // pack.json alone (parsed text) against the app: ok, abi, format, game, elf, library, no_info
    Status checkInfo(const std::string &packJson, const Expect &expect);

    // ---- a .sapack file ---------------------------------------------------------------------------------------------
    // Raw deflate (zip method 8) of `size` bytes into `out`, at most `limit` bytes: the same shape as
    // src/core/mods/mod_install.h's Inflater, so the one zlib wrapper serves both. A stored entry needs none. Used for the
    // small entries (pack.json) and where this build has no zlib streaming; with SA_MODS_ZLIB the library is inflated in chunks.
    using Inflater = std::function<bool(const uint8_t *data, size_t size, size_t limit, std::vector<uint8_t> &out)>;
    // zlib's, when this build has it (SA_MODS_ZLIB), else empty
    Inflater defaultInflater();

    struct PackSource
    {
        std::filesystem::path path; // a file the process can open
        int fd = -1;                // or a descriptor the platform opened (a picked document); read, not closed here
        std::string name;           // what the player picked, for messages
        std::filesystem::path openablePath() const; // `path`, or the descriptor as a path (/proc/self/fd/N, /dev/fd/N)
    };

    // Reads the archive and checks all of it without installing: pack.json, then the library's size, SHA-256 and ELF
    // magic. Status.state Ready when it could be imported.
    Status verifyArchive(const PackSource &source, const Expect &expect, const Inflater &inflate = defaultInflater());

    struct ImportResult
    {
        bool ok = false;
        Status status; // the installed pack's, when ok; else why not (nothing in the pack folder changed)
    };
    // The platform's hook: how a chosen file becomes the installed pack.
    class PackImporter
    {
    public:
        virtual ~PackImporter() = default;
        virtual const char *name() const = 0;
        virtual ImportResult importPack(const PackSource &source, const std::filesystem::path &packDir, const Expect &expect) = 0;
    };
    // The portable one: reads the archive (path or descriptor), checks it as verifyArchive does, installs the library
    // read-only next to its pack.json. Used by the desktop test and by iOS; Android's importer wraps it on a descriptor.
    class ArchiveImporter : public PackImporter
    {
    public:
        explicit ArchiveImporter(Inflater inflate = defaultInflater()) : m_inflate(std::move(inflate)) {}
        const char *name() const override { return "archive"; }
        ImportResult importPack(const PackSource &source, const std::filesystem::path &packDir, const Expect &expect) override;

    private:
        Inflater m_inflate;
    };
    // the importer of this run (an ArchiveImporter unless the platform set its own; the pointer must outlive the run)
    PackImporter &importer();
    void setImporter(PackImporter *importer);

    // ---- a copy for the player --------------------------------------------------------------------------------------
    // The platform's hook (Android: PackSaver.java): the installed pack as one .sapack where the player finds it (Downloads).
    // Answers the file's name there, "" when it was not saved. Slow (the whole library is read): called on a worker thread.
    using Saver = std::function<std::string(const std::filesystem::path &packDir, const std::string &library, const std::string &sha256, const std::string &name)>;
    void setSaver(Saver saver);
    bool canSave(); // a hook is set
    std::string saveCopy(const std::filesystem::path &packDir, const Expect &expect, const std::string &name); // name: the file's (core::packFileName)

    // ---- text for the player (translated) ---------------------------------------------------------------------------
    // one short line: "Ready: 213 MB, made from your disc", "No game pack yet", "Made for another version: make it again"
    std::string line(const Status &status);
    // what is wrong and what to do about it, a sentence or two
    std::string help(const Status &status, bool canBuildHere = false); // canBuildHere: the app has "Build on this phone", so it is named too
    // the English one-line reason the tools and logs use
    std::string reason(const Status &status);

    // ---- a pack for tests and screenshots ---------------------------------------------------------------------------
    // The status a screenshot shows for `--demo pack:none|ok|newer|fix|old|bad` (no files read); false for any other word
    bool demoStatus(const std::string &word, Status &out);
}
