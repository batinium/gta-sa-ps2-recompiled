// [sa] The quick saves and autosaves: files of our own in <the card's folder>/quicksaves/, next to the game's save folder and never
// in one of its eight slots (docs/SAVES.md "Quick saves and autosaves"). A file is the 202,752 bytes the game writes for a save of
// its own, unchanged, and behind them a few lines of text of ours (what kind, when, where). Each save is a new file and the oldest
// of its kind goes after it, so a crash or a full disk never costs an older one. Header only: the game and the launcher share it.
#pragma once

#include "util/bytes.h"
#include "util/clock.h"
#include "util/file_io.h"
#include "util/str.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace sa_util::quicksave
{
    inline constexpr const char *kFolder = "quicksaves";
    inline constexpr const char *kEnding = ".sav";
    inline constexpr const char *kMark = "\nSA-QUICKSAVE 1\n"; // the first line behind the game's bytes
    inline constexpr size_t kSaveSize = 202752;                  // the game's own file
    inline constexpr uint32_t kGameVersion = 0x641DDC4Cu;        // SLUS-20946 v1.03, the header's version word
    inline constexpr int kKeep = 3;                              // files kept of each kind (of those before a mission: one)

    enum class Kind { Quick, Auto, Mission }; // Mission: made next to a mission's letter (save.before)
    inline const char *kindWord(Kind k) { return k == Kind::Quick ? "quick" : k == Kind::Auto ? "auto" : "mission"; }

    enum School { NoSchool, Driving, Flying, Bike, Boat };

    struct Info
    {
        std::filesystem::path path;
        Kind kind = Kind::Quick;
        std::time_t time = 0;       // when it was made
        int school = 0;             // Mission: made at a school, see School; 0: at a mission's letter
        std::string title, place;  // the last mission passed, where the player stood: in the game's language, UTF-8
        uint32_t playMs = 0;        // the game's own playing time
        int hour = 0, minute = 0;   // the game's clock
        float heading = -1.0f;      // where the player looked, degrees: the game's bytes do not hold it (below 0: not known)
        std::string at;             // where the player stood, in the game's own numbers, when its bytes do not hold it (Bully: "area x y z"); empty: not kept
        std::string car;            // [sa] the vehicle the player sat in, one line of ours (game/sa_quicksave_car.h); empty: on foot
    };

    // What differs from game to game (Bully keeps its quick saves in the same way: games/bully/quicksave.cpp). A default Format is
    // San Andreas' own: its size, its header check, its header offsets and its first trailer line.
    struct Format
    {
        size_t size = kSaveSize;
        const char *(*problem)(const std::string &) = nullptr;        // "" when the game would take the bytes; null: San Andreas' check
        void (*header)(const std::string &, Info &) = nullptr;        // what the game's own bytes say (null: San Andreas' header)
        const char *mark = kMark;                                     // the first line behind the game's bytes
    };

    // Why the game would not take these bytes as a save of its own ("" when it would): it starts a new game without a word then.
    inline const char *saveProblem(const std::string &bytes)
    {
        const auto *d = reinterpret_cast<const uint8_t *>(bytes.data());
        if (bytes.size() < kSaveSize || std::memcmp(d, "BLOCK", 5) != 0)
            return "The file is not a save.";
        if (le32(d + 5) != kGameVersion)
            return "The save is from another version of the game.";
        uint32_t sum = 0;
        for (size_t i = 0; i < kSaveSize - 4; ++i)
            sum += d[i];
        return sum == le32(d + kSaveSize - 4) ? "" : "The save is damaged.";
    }

    // one line of ours: no line break can get in
    inline std::string lineOf(const char *key, std::string value)
    {
        std::replace_if(value.begin(), value.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; }, ' ');
        return std::string(key) + "=" + value + "\n";
    }
    inline std::string trailer(const Info &i, const char *mark = kMark)
    {
        return std::string(mark) + lineOf("kind", kindWord(i.kind)) + lineOf("time", std::to_string(static_cast<long long>(i.time))) + lineOf("title", i.title) + lineOf("place", i.place) + lineOf("heading", std::to_string(i.heading)) + (i.at.empty() ? "" : lineOf("at", i.at)) + (i.car.empty() ? "" : lineOf("car", i.car)) + (i.school ? lineOf("school", std::to_string(i.school)) : "");
    }

    // What the file's bytes say; false when they are no save of this game. The time is 0 without our lines.
    inline bool readSaveInfo(const std::string &bytes, Info &out, const Format &f = Format{})
    {
        if (*(f.problem ? f.problem : &saveProblem)(bytes))
            return false;
        if (f.header)
            f.header(bytes, out);
        else
        {
            const auto *d = reinterpret_cast<const uint8_t *>(bytes.data());
            constexpr size_t kHeader = 5; // behind the first "BLOCK": the game's version word, +4 title, +0x86 hour, +0x87 minute, +0x94 playing time
            out.hour = d[kHeader + 0x86], out.minute = d[kHeader + 0x87], out.playMs = le32(d + kHeader + 0x94);
        }
        const std::string more = bytes.substr(f.size);
        if (more.rfind(f.mark, 0) != 0)
            return true;
        for (size_t at = std::strlen(f.mark), end; at < more.size(); at = end + 1)
        {
            end = std::min(more.find('\n', at), more.size());
            const std::string line = more.substr(at, end - at);
            const size_t eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
            if (key == "kind")
                out.kind = value == "auto" ? Kind::Auto : value == "mission" ? Kind::Mission : Kind::Quick;
            else if (key == "time")
            {
                const long long t = std::strtoll(value.c_str(), nullptr, 10);
                out.time = t > 0 && t < 4102444800ll ? static_cast<std::time_t>(t) : 0; // until 2100: what a file claims goes into calendar functions
            }
            else if (key == "title")
                out.title = value;
            else if (key == "place")
                out.place = value;
            else if (key == "school")
                out.school = std::clamp(std::atoi(value.c_str()), 0, static_cast<int>(Boat));
            else if (key == "at")
                out.at = value;
            else if (key == "car")
                out.car = value;
            else if (key == "heading")
                out.heading = static_cast<float>(std::atof(value.c_str()));
        }
        return true;
    }

    // The saves in `folder`, newest first. Files the game would refuse are left out (and stay where they are).
    inline std::vector<Info> listSaves(const std::filesystem::path &folder, const Format &f = Format{})
    {
        std::vector<Info> found;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        {
            Info i;
            i.path = it->path();
            std::string bytes;
            if (endsWith(u8(i.path.filename()), kEnding) && readFile(i.path, bytes) && readSaveInfo(bytes, i, f))
                found.push_back(std::move(i));
        }
        std::sort(found.begin(), found.end(), [](const Info &a, const Info &b) { return a.time != b.time ? a.time > b.time : a.path > b.path; });
        return found;
    }

    // a name nobody has in `folder` yet, from the save's kind and time
    inline std::filesystem::path freshSavePath(const std::filesystem::path &folder, const Info &i)
    {
        const std::string name = std::string(kindWord(i.kind)) + sa_clock::localStamp("-%Y%m%d-%H%M%S", i.time);
        std::error_code ec;
        std::filesystem::path p = folder / pathOf(name + kEnding);
        for (int n = 2; std::filesystem::exists(p, ec); ++n)
            p = folder / pathOf(name + "-" + std::to_string(n) + kEnding);
        return p;
    }

    // Writes the game's bytes as a new file of `folder`, then takes away what is more than kKeep of its kind, never the new one (a clock
    // that was set back makes it look the oldest). "" or the reason.
    inline std::string storeSave(const std::filesystem::path &folder, const std::string &save, Info &info, const Format &f = Format{})
    {
        if (save.size() != f.size || *(f.problem ? f.problem : &saveProblem)(save))
            return "the game's save is not complete";
        std::error_code ec;
        info.path = freshSavePath(folder, info);
        if (!writeFileAtomic(info.path, save + trailer(info, f.mark)))
            return "the file could not be written";
        // half a file of a game that was ended while it saved
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
            if (std::error_code gone; u8(it->path().filename()).find(std::string(kEnding) + ".tmp-") != std::string::npos)
                std::filesystem::remove(it->path(), gone);
        int kept = 1;
        for (const Info &old : listSaves(folder, f))
            if (old.kind == info.kind && old.path != info.path && ++kept > (info.kind == Kind::Mission ? 1 : kKeep))
                std::filesystem::remove(old.path, ec);
        return "";
    }

    // ---- the player's own eight saves: "3  Title.b" in the game's folder of the same card; the game lists them by that number ----
    inline constexpr const char *kSlotFolder = "BASLUS-20946GTA50000";
    inline constexpr int kSlots = 8;
    inline int saveSlotOf(const std::string &file) // 0: no save of a slot
    {
        return file.size() > 4 && file[0] >= '1' && file[0] <= '0' + kSlots && file[1] == ' ' && endsWith(lower(file), ".b") ? file[0] - '0' : 0;
    }
    inline std::time_t writtenAt(const std::filesystem::path &file)
    {
        std::error_code ec;
        const auto at = std::filesystem::last_write_time(file, ec); // no clock_cast: not in every standard library this builds with
        return ec ? 0 : std::time(nullptr) - std::chrono::duration_cast<std::chrono::seconds>(std::filesystem::file_time_type::clock::now() - at).count();
    }
    // [0] is slot 1; an empty path: nothing in it that the game would take
    inline std::array<Info, kSlots> listSlots(const std::filesystem::path &folder)
    {
        std::array<Info, kSlots> all;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        {
            Info i;
            std::string bytes;
            const int slot = saveSlotOf(u8(it->path().filename()));
            if (!slot || !readFile(it->path(), bytes) || !readSaveInfo(bytes, i))
                continue;
            i.path = it->path(), i.time = writtenAt(i.path), i.title = trim(std::string(bytes.c_str() + 9));
            all[static_cast<size_t>(slot - 1)] = std::move(i);
        }
        return all;
    }
    // The game's bytes as the save of `slot`, under the name the game gives it. What was in the slot goes only when the new one is complete.
    inline std::string storeSlot(const std::filesystem::path &folder, const std::string &save, int slot, Info &info)
    {
        if (slot < 1 || slot > kSlots || save.size() != kSaveSize || *saveProblem(save))
            return "the game's save is not complete";
        std::string title;
        for (size_t i = 9; i < 9 + 100 && save[i]; ++i)
            title += save[i] >= 0x20 && save[i] < 0x7F && !std::strchr("<>:\"/\\|?*%", save[i]) ? save[i] : '_';
        info.path = folder / pathOf(std::to_string(slot) + "  " + trim(title) + ".b");
        std::error_code ec;
        std::vector<std::filesystem::path> old;
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
            if (saveSlotOf(u8(it->path().filename())) == slot && it->path().filename() != info.path.filename())
                old.push_back(it->path());
        if (!writeFileAtomic(info.path, save))
            return "the file could not be written";
        for (const auto &p : old)
            std::filesystem::remove(p, ec);
        return "";
    }
}
