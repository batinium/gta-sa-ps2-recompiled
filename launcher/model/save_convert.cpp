#include "save_convert.h"

#include <cstring>

namespace launcher::saveconvert
{
    namespace
    {
        uint32_t readLe32(const std::vector<uint8_t> &d, size_t at)
        {
            return d[at] | (d[at + 1] << 8) | (d[at + 2] << 16) | (static_cast<uint32_t>(d[at + 3]) << 24);
        }

        // Offset of the next "BLOCK" tag at or after `from`, or npos
        size_t nextTag(const std::vector<uint8_t> &d, size_t from)
        {
            for (size_t i = from; i + 5 <= d.size(); ++i)
                if (d[i] == 'B' && std::memcmp(&d[i], "BLOCK", 5) == 0)
                    return i;
            return std::string::npos;
        }

        // The common gate of both directions: the input must be the right kind of intact save.
        bool gate(const std::vector<uint8_t> &in, Kind want, Info &info, Report &r)
        {
            r = Report{};
            info = inspectSave(in);
            if (info.kind == Kind::NotASave)
            {
                r.message = "Not a GTA San Andreas save file (a save is 202,752 bytes and starts with BLOCK).";
                return false;
            }
            if (info.kind != want)
            {
                r.message = want == Kind::PcV10 ? "This is not a PC v1.0 save (the game's version word is different)."
                                                : "This is not a save of this game (PS2 USA).";
                return false;
            }
            if (info.blocks < kBlocks)
            {
                r.message = "The save is damaged: it holds " + std::to_string(info.blocks) + " blocks, not " + std::to_string(kBlocks) + ".";
                return false;
            }
            if (!info.checksumOk)
            {
                r.message = "The save is damaged: its checksum does not match.";
                return false;
            }
            return true;
        }

        // Why nothing is written. Written once, used by both directions.
        void refuseConversion(Report &r, const Info &i, const char *direction)
        {
            r.ok = false;
            r.kept.push_back(std::string("recognised: ") + (i.kind == Kind::PcV10 ? "PC v1.0" : "PS2 USA") + " save, last mission \"" + i.title + "\"");
            r.dropped.push_back("the story state: the main script's global variables (mission progress, property and unlock flags) and its running "
                                "threads follow the main.scm of each release (global space " +
                                std::to_string(i.globalSpace) + " bytes in this save), and no verified map between the PC and the PS2 script exists");
            r.dropped.push_back("pools (pedestrians, vehicles, objects), garages, stats and the streaming block use other structures on each side");
            r.message = std::string("Not converted (") + direction +
                        "): the game would load this save with the wrong story state, so no save was written. The original was not changed.";
        }
    }

    uint32_t checksum(const std::vector<uint8_t> &s)
    {
        uint32_t sum = 0;
        for (size_t i = 0; i + 4 < s.size(); ++i)
            sum += s[i];
        return sum;
    }

    bool fixChecksum(std::vector<uint8_t> &s)
    {
        if (s.size() != kSaveSize)
            return false;
        const uint32_t c = checksum(s);
        for (int i = 0; i < 4; ++i)
            s[kSaveSize - 4 + i] = static_cast<uint8_t>(c >> (8 * i));
        return true;
    }

    Info inspectSave(const std::vector<uint8_t> &d)
    {
        Info info;
        if (d.size() != kSaveSize || std::memcmp(d.data(), "BLOCK", 5) != 0)
            return info;
        info.version = readLe32(d, 5);
        info.kind = info.version == kVersionPcV10 ? Kind::PcV10 : info.version == kVersionPs2Usa ? Kind::Ps2Usa : Kind::Other;
        for (size_t i = 9; i < 109 && d[i]; ++i)
            info.title.push_back(d[i] >= 0x20 && d[i] < 0x7F ? static_cast<char>(d[i]) : '?');
        info.checksumOk = readLe32(d, kSaveSize - 4) == checksum(d);
        size_t at = 0, second = std::string::npos;
        while (info.blocks < kBlocks + 1 && (at = nextTag(d, at)) != std::string::npos)
        {
            if (info.blocks == 1)
                second = at;
            ++info.blocks;
            at += 5;
        }
        if (second != std::string::npos && second + 9 <= d.size())
            info.globalSpace = readLe32(d, second + 5); // block 1 starts with the size of the global variable space
        return info;
    }

    namespace
    {
        // both directions refuse the same way until the block layouts are mapped (docs/SAVES.md)
        bool refuseDirection(const std::vector<uint8_t> &in, std::vector<uint8_t> &out, Report &report, Kind from, const char *what)
        {
            out.clear();
            Info info;
            if (!gate(in, from, info, report))
                return false;
            refuseConversion(report, info, what);
            return false;
        }
    }

    bool pcToPs2(const std::vector<uint8_t> &pc, std::vector<uint8_t> &out, Report &report)
    {
        return refuseDirection(pc, out, report, Kind::PcV10, "PC to PS2");
    }

    bool ps2ToPc(const std::vector<uint8_t> &ps2, std::vector<uint8_t> &out, Report &report)
    {
        return refuseDirection(ps2, out, report, Kind::Ps2Usa, "PS2 to PC");
    }
}
