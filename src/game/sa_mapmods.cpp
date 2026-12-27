// [sa] PC map and object mods: model ids by name. See sa_mapmods.h and docs/MODS_MAPS.md.
#include "sa_mapmods.h"
#include "util/str.h" // sa_util::trim
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_wideids.h" // [sa] wide ids
#include "game/sa_keygen.h"
#include "util/bytes.h" // sa_util::le32, putLe32

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace gtasa::mapmods
{
    namespace
    {
        using sa_util::lower; // std::tolower byte by byte (util/str.h)
        using sa_util::trim; // util/str.h: std::isspace off both ends
        // one text file as lines (terminator kept in `eol`)
        struct Line
        {
            std::string text, eol;
        };
        std::vector<Line> linesOf(const std::vector<uint8_t> &bytes)
        {
            std::vector<Line> out;
            size_t p = 0;
            while (p < bytes.size())
            {
                size_t q = p;
                while (q < bytes.size() && bytes[q] != '\n' && bytes[q] != '\r')
                    ++q;
                Line l;
                l.text.assign(reinterpret_cast<const char *>(bytes.data()) + p, q - p);
                size_t e = q;
                if (e < bytes.size() && bytes[e] == '\r')
                    ++e;
                if (e < bytes.size() && bytes[e] == '\n')
                    ++e;
                l.eol.assign(reinterpret_cast<const char *>(bytes.data()) + q, e - q);
                out.push_back(std::move(l));
                p = e;
            }
            return out;
        }
        std::vector<std::string> fieldsOf(const std::string &body)
        {
            std::vector<std::string> f;
            size_t p = 0;
            while (true)
            {
                const size_t q = body.find(',', p);
                f.push_back(trim(body.substr(p, q == std::string::npos ? std::string::npos : q - p)));
                if (q == std::string::npos)
                    break;
                p = q + 1;
            }
            return f;
        }
        bool isInt(const std::string &s)
        {
            if (s.empty())
                return false;
            size_t i = s[0] == '-' ? 1 : 0;
            if (i >= s.size())
                return false;
            for (; i < s.size(); ++i)
                if (!std::isdigit(static_cast<unsigned char>(s[i])))
                    return false;
            return true;
        }
        // the line without its `#` or `//` comment, trimmed
        std::string codeOf(const std::string &line)
        {
            const size_t h = std::min(line.find('#'), line.find("//"));
            return trim(h == std::string::npos ? line : line.substr(0, h));
        }
        bool objSection(const std::string &s) { return s == "objs" || s == "tobj" || s == "anim"; }
        // walks the sections of an IDE / IPL file: calls fn(section, lineIndex, code) for every record line
        template <class F>
        void eachLine(const std::vector<Line> &lines, F &&fn)
        {
            std::string sec;
            for (size_t i = 0; i < lines.size(); ++i)
            {
                const std::string c = codeOf(lines[i].text);
                if (c.empty())
                    continue;
                // [sa] the section is the line's first word, as the game reads it: "inst // Proper Fixes built by ..." was no section here, so the
                // file went to the game with the PC's model ids (car park lines of Las Venturas showed as the PS2's hills of those ids)
                // Commas at the end of a section line are a spreadsheet's padding ("inst,,,,,,,,,,", "end,,,,": public issue 49)
                const std::string head = c.substr(0, c.find_last_not_of(", \t") + 1);
                const std::string l = lower(head.substr(0, head.find_first_of(" \t")));
                if (sec.empty())
                {
                    if (head.find(',') == std::string::npos)
                        sec = l;
                    continue;
                }
                if (l == "end")
                {
                    sec.clear();
                    continue;
                }
                fn(sec, i, c);
            }
        }
        // the third field of an IDE line's text := `value` (the spaces around it and a `#` comment stay); false: no such field
        bool setThirdField(std::string &tx, const std::string &value)
        {
            size_t a = tx.find(',');
            if (a == std::string::npos)
                return false;
            a = tx.find(',', a + 1);
            if (a == std::string::npos)
                return false;
            size_t b = tx.find(',', a + 1);
            const size_t h = std::min(tx.find('#'), tx.find("//"));
            if (b == std::string::npos || (h != std::string::npos && h < b))
                b = h == std::string::npos ? tx.size() : h;
            std::string field = tx.substr(a + 1, b - a - 1);
            const size_t ws = field.find_first_not_of(" \t");
            const size_t we = field.find_last_not_of(" \t");
            if (ws == std::string::npos)
                return false;
            field = field.substr(0, ws) + value + field.substr(we + 1);
            tx = tx.substr(0, a + 1) + field + tx.substr(b);
            return true;
        }
        std::vector<uint8_t> bytesOf(const std::vector<Line> &lines)
        {
            std::vector<uint8_t> out;
            for (const Line &l : lines)
            {
                out.insert(out.end(), l.text.begin(), l.text.end());
                out.insert(out.end(), l.eol.begin(), l.eol.end());
            }
            return out;
        }
    }

    namespace
    {
        std::atomic<size_t> g_modIplInst{0};
    }
    size_t modIplInstLines() { return g_modIplInst.load(); }
    namespace
    {
        std::atomic<uint32_t> g_mapSum{0};
    }
    uint32_t mapSum() { return g_mapSum.load(); }
    void setMapSum(uint32_t sum) { g_mapSum = sum; }
    void setModIplInstLines(size_t n) { g_modIplInst.store(n); }

    bool enabled()
    {
        static const bool on = sa_env::defaultOn("SA_MAPMODS");
        return on;
    }

    bool objectsEnabled()
    {
        static const bool on = enabled() && sa_env::defaultOn("SA_MAPMODS_OBJECTS");
        return on;
    }

    bool animEnabled()
    {
        static const bool on = objectsEnabled() && sa_env::defaultOn("SA_MAPMODS_ANIM");
        return on;
    }

    std::vector<uint8_t> Remapper::checkAnimFiles(const std::vector<uint8_t> &bytes, const std::function<bool(const std::string &)> &hasAnim, std::map<std::string, size_t> &missing) const
    {
        std::vector<Line> lines = linesOf(bytes);
        bool changed = false;
        eachLine(lines, [&](const std::string &sec, size_t i, const std::string &c) {
            const auto f = fieldsOf(c);
            if (sec != "anim" || f.size() < 4 || !isInt(f[0]) || lower(f[3]) == "null" || hasAnim(lower(f[3])))
                return;
            ++missing[lower(f[3])];
            std::string text;
            for (size_t k = 0; k < f.size(); ++k)
                text += (k ? ", " : "") + (k == 3 ? std::string("null") : f[k]);
            lines[i].text = text;
            changed = true;
        });
        return changed ? bytesOf(lines) : bytes;
    }

    void Remapper::addDiscIde(const std::vector<uint8_t> &bytes)
    {
        if (m_taken.empty())
            m_taken.assign(::gtasa::wideids::kModelSlots, false);
        eachLine(linesOf(bytes), [&](const std::string &sec, size_t, const std::string &c) {
            if (sec == "txdp")
            {
                if (const auto p = fieldsOf(c); p.size() >= 2)
                    m_discTxdParent[lower(p[0])] = p[1]; // the last line of a dictionary counts, as in the game
                return;
            }
            if (sec != "objs" && sec != "tobj" && sec != "anim" && sec != "cars" && sec != "peds" && sec != "weap" && sec != "hier")
                return;
            const auto f = fieldsOf(c);
            if (f.size() < 2 || !isInt(f[0]))
                return;
            const int id = std::atoi(f[0].c_str());
            if (id >= 0 && id < static_cast<int>(m_taken.size()))
                m_taken[static_cast<size_t>(id)] = true;
            if (sec == "objs" || sec == "tobj" || sec == "anim")
            {
                if (m_disc.emplace(lower(f[1]), id).second) // the first id of a name stays
                    m_idOfKey.emplace(::gtasa::keygen::uppercaseKey(f[1]), id);
                if (f.size() >= 3)
                {
                    m_discTxd.insert(lower(f[2]));
                    m_discTxdOf.emplace(lower(f[1]), f[2]);
                }
            }
        });
    }

    void Remapper::addModIde(const std::string &mod, const std::vector<uint8_t> &bytes)
    {
        eachLine(linesOf(bytes), [&](const std::string &sec, size_t, const std::string &c) {
            if (sec == "txdp")
            {
                if (const auto p = fieldsOf(c); p.size() >= 2)
                    m_modTxdParent[lower(p[0])] = lower(p[1]);
                return;
            }
            if (!objSection(sec))
                return;
            const auto f = fieldsOf(c);
            if (f.size() < 3 || !isInt(f[0]))
                return;
            m_defs.push_back(Def{std::atoi(f[0].c_str()), lower(f[1]), lower(f[2]), mod, sec});
        });
    }

    void Remapper::modDictionaries(std::unordered_map<std::string, std::string> &ofModel, std::unordered_map<std::string, std::string> &parents) const
    {
        for (const Def &d : m_defs)
            ofModel[d.name] = ofModel[d.name + "\n" + d.mod] = d.txd;
        for (const auto &[child, parent] : m_modTxdParent)
            parents[child] = parent;
    }

    std::vector<std::string> Remapper::dictionaryChain(std::string first, const std::function<std::string(const std::string &)> &parentOf)
    {
        std::vector<std::string> out;
        while (!first.empty() && out.size() < 16 && std::find(out.begin(), out.end(), first) == out.end())
        {
            out.push_back(first);
            first = parentOf(first);
        }
        return out;
    }

    void Remapper::assign(int slots, const std::function<bool(const std::string &, const std::string &)> &newModelOk,
                          const std::vector<bool> *reserved)
    {
        if (m_taken.empty())
            m_taken.assign(static_cast<size_t>(slots), false);
        std::vector<bool> taken = m_taken;
        taken.resize(static_cast<size_t>(slots), false);
        if (reserved)
            for (size_t i = 0; i < reserved->size() && i < taken.size(); ++i)
                if ((*reserved)[i])
                    taken[i] = true;
        size_t cursor = 612; // ids below are peds, weapons and the vehicle range (400-611); the game tests ids by range there
        // [sa] wide ids (a build with W > 0; SA_WIDE_IDS=0 turns it off): new objects take the tail ids 15080.. first, whatever id the mod asked for
        const bool wideFirst = ::gtasa::wideids::kIdExtra > 0u && sa_env::defaultOn("SA_WIDE_IDS");
        if (wideFirst)
            cursor = 15080;
        const size_t wrapEnd = 15080; // wrapped allocation stops where the tail begins
        bool wrapped = false;
        for (const Def &d : m_defs)
        {
            if (m_disc.count(d.name) || m_newId.count(d.name))
                continue;
            // [sa] timed objects (tobj) take a slot too: AddTimedModel runs through the enlarged store (sa_newids.cpp, 512 more entries);
            // SA_MAPMODS_TOBJ=0 leaves them out as before. Animated objects (anim) the same way through AddClumpModel; SA_MAPMODS_ANIM=0: left out.
            // (without a callback every kind gets a slot: the pure-text tests)
            if (newModelOk && d.sec != "objs" && !(d.sec == "tobj" ? sa_env::defaultOn("SA_MAPMODS_TOBJ") : animEnabled()))
            {
                notes.push_back("object " + d.name + " (" + d.mod + ", " + d.sec + " line): " + (d.sec == "tobj" ? "timed objects are switched off (SA_MAPMODS_TOBJ=0)" : "animated objects are switched off (SA_MAPMODS_ANIM=0)") + ": its IDE line and placements are left out");
                continue;
            }
            if (newModelOk && !newModelOk(d.name, d.txd))
            {
                notes.push_back("object " + d.name + " (" + d.mod + ", id " + std::to_string(d.pcId) + "): no model file the game can load: its IDE line and placements are left out");
                continue;
            }
            int id = -1;
            // the mod's own id when the disc leaves it free (keeps saves and scripts of that id working)
            if (!wideFirst && d.pcId >= 0 && d.pcId < slots && !taken[static_cast<size_t>(d.pcId)])
                id = d.pcId;
            else
            {
                while (cursor < taken.size() && taken[cursor])
                    ++cursor;
                // [sa] wide ids: the tail is full, wrap to the free disc slots (612..tail start) before refusing
                if (cursor >= taken.size() && wideFirst && !wrapped)
                {
                    wrapped = true;
                    cursor = 612;
                    while (cursor < wrapEnd && cursor < taken.size() && taken[cursor])
                        ++cursor;
                }
                if (cursor < taken.size() && (!wrapped || cursor < wrapEnd))
                    id = static_cast<int>(cursor);
            }
            if (id < 0)
            {
                notes.push_back("object " + d.name + " (" + d.mod + "): no free model slot left (the PS2 table holds " + std::to_string(slots) + "): not added");
                continue;
            }
            taken[static_cast<size_t>(id)] = true;
            m_newId[d.name] = id;
            m_idOfKey.emplace(::gtasa::keygen::uppercaseKey(d.name), id);
            m_new.push_back(NewModel{d.name, d.mod, d.txd, d.sec, d.pcId, id});
            notes.push_back("object " + d.name + " (" + d.mod + "): id " + std::to_string(d.pcId) + " -> slot " + std::to_string(id));
        }
    }

    int Remapper::idOf(const std::string &lowerName) const
    {
        if (auto it = m_disc.find(lowerName); it != m_disc.end())
            return it->second;
        if (auto it = m_newId.find(lowerName); it != m_newId.end())
            return it->second;
        // [sa] hash_<hex>: map editors write the game's name key when they do not know the name
        uint32_t key = 0;
        if (lowerName.size() > 5 && lowerName.size() <= 13 && lowerName.compare(0, 5, "hash_") == 0)
            if (const auto r = std::from_chars(lowerName.data() + 5, lowerName.data() + lowerName.size(), key, 16); r.ec == std::errc() && r.ptr == lowerName.data() + lowerName.size())
                if (auto it = m_idOfKey.find(key); it != m_idOfKey.end())
                    return it->second;
        return -1;
    }

    std::vector<uint8_t> Remapper::rewriteIde(const std::string &, const std::vector<uint8_t> &bytes)
    {
        std::vector<Line> lines = linesOf(bytes);
        std::unordered_map<int, std::string> nameOfPc; // this file's PC id -> name, for 2dfx / hier lines
        eachLine(lines, [&](const std::string &sec, size_t, const std::string &c) {
            if (!objSection(sec))
                return;
            const auto f = fieldsOf(c);
            if (f.size() >= 2 && isInt(f[0]))
                nameOfPc[std::atoi(f[0].c_str())] = lower(f[1]);
        });
        std::vector<bool> drop(lines.size(), false);
        eachLine(lines, [&](const std::string &sec, size_t i, const std::string &c) {
            const bool obj = objSection(sec), fx = sec == "2dfx" || sec == "hier";
            if (!obj && !fx)
                return;
            const auto f = fieldsOf(c);
            if (f.empty() || !isInt(f[0]))
                return;
            ++ideLines;
            const int pc = std::atoi(f[0].c_str());
            std::string name;
            if (obj && f.size() >= 2)
                name = lower(f[1]);
            else if (auto it = nameOfPc.find(pc); it != nameOfPc.end())
                name = it->second;
            const int id = name.empty() ? -1 : idOf(name);
            if (id < 0)
            {
                if (obj || !name.empty()) // a name no slot exists for: the line goes (a 2dfx line of an unknown id stays)
                {
                    drop[i] = true;
                    ++ideDropped;
                }
                return;
            }
            if (id != pc)
            {
                const size_t comma = lines[i].text.find(',');
                const size_t first = lines[i].text.find_first_not_of(" \t");
                if (comma == std::string::npos || first == std::string::npos)
                    return;
                lines[i].text = lines[i].text.substr(0, first) + std::to_string(id) + lines[i].text.substr(comma);
                ++ideChanged;
            }
        });
        std::vector<Line> kept;
        for (size_t i = 0; i < lines.size(); ++i)
            if (!drop[i])
                kept.push_back(lines[i]);
        return bytesOf(kept);
    }

    std::vector<uint8_t> Remapper::substituteTxd(const std::vector<uint8_t> &bytes, const std::unordered_map<std::string, std::string> &txdTo, size_t &changed) const
    {
        std::vector<Line> lines = linesOf(bytes);
        size_t n = 0;
        eachLine(lines, [&](const std::string &sec, size_t i, const std::string &c) {
            if (!objSection(sec)) // [sa] tobj, anim: timed and animated new objects share the donor's dictionary like the others
                return;
            const auto f = fieldsOf(c);
            if (f.size() < 3 || !isInt(f[0]) || !m_newId.count(lower(f[1])))
                return;
            const auto t = txdTo.find(lower(f[2]));
            if (t == txdTo.end())
                return;
            if (!setThirdField(lines[i].text, t->second))
                return;
            ++n;
        });
        changed += n;
        if (!n)
            return bytes;
        return bytesOf(lines);
    }

    std::vector<uint8_t> Remapper::dropMissingTxds(const std::vector<uint8_t> &bytes, const std::function<bool(const std::string &)> &hasFile, std::map<std::string, size_t> &missing) const
    {
        std::vector<Line> lines = linesOf(bytes), kept;
        std::vector<bool> drop(lines.size(), false);
        bool changed = false;
        auto isMissing = [&](const std::string &txd) {
            if (txd.empty() || discHasTxd(txd) || hasFile(txd))
                return false;
            ++missing[txd];
            return changed = true;
        };
        eachLine(lines, [&](const std::string &sec, size_t i, const std::string &c) {
            const auto f = fieldsOf(c);
            if (sec == "txdp" && f.size() >= 2 && isMissing(lower(f[1])))
            {
                // the disc's own parent again (the line may stand in a mod's copy of the disc's txd.ide), else no line
                const auto own = m_discTxdParent.find(lower(f[0]));
                drop[i] = own == m_discTxdParent.end();
                if (!drop[i])
                    lines[i].text = f[0] + ", " + own->second;
            }
            else if (objSection(sec) && f.size() >= 3 && isInt(f[0]) && isMissing(lower(f[2])))
            {
                const auto own = m_discTxdOf.find(lower(f[1]));
                setThirdField(lines[i].text, own != m_discTxdOf.end() ? own->second : "generic");
            }
        });
        if (!changed)
            return bytes;
        for (size_t i = 0; i < lines.size(); ++i)
            if (!drop[i])
                kept.push_back(std::move(lines[i]));
        return bytesOf(kept);
    }

    std::vector<uint8_t> Remapper::rewriteIpl(const std::string &mod, const std::vector<uint8_t> &bytes, std::vector<int> *indexMap)
    {
        if (indexMap)
            indexMap->clear();
        if (bytes.size() >= 4 && std::memcmp(bytes.data(), "bnry", 4) == 0)
            return bytes;
        std::vector<Line> lines = linesOf(bytes);
        // pass 1: the inst lines, which are kept, and their new index (LOD indices count inst lines of the file)
        std::vector<size_t> instAt;
        eachLine(lines, [&](const std::string &sec, size_t i, const std::string &) {
            if (sec == "inst")
                instAt.push_back(i);
        });
        std::vector<int> newIndex(instAt.size(), -1);
        std::vector<int> newId(instAt.size(), -1);
        int next = 0;
        for (size_t k = 0; k < instAt.size(); ++k)
        {
            const auto f = fieldsOf(codeOf(lines[instAt[k]].text));
            ++iplLines;
            if (f.size() < 2 || !isInt(f[0]))
            {
                newIndex[k] = next++; // not an inst record we know: untouched
                continue;
            }
            const int id = idOf(lower(f[1]));
            if (id < 0)
            {
                ++iplPlaceholder; // counted as dropped
                ++placed[mod].leftOut;
                continue;
            }
            if (f.size() >= 6) // [sa] for the Mod places page: id, name, interior, x, y, z
            {
                ModPlaced &mp = placed[mod];
                const float px = static_cast<float>(std::atof(f[3].c_str())), py = static_cast<float>(std::atof(f[4].c_str())),
                            pz = static_cast<float>(std::atof(f[5].c_str()));
                if (std::atoi(f[2].c_str()) != 0)
                    ++mp.interior;
                else if (std::isfinite(px) && std::isfinite(py) && std::isfinite(pz))
                {
                    mp.pts.push_back({px, py, pz});
                    mp.ids.push_back(id);
                }
            }
            newId[k] = id;
            newIndex[k] = next++;
        }
        std::vector<bool> drop(lines.size(), false);
        for (size_t k = 0; k < instAt.size(); ++k)
        {
            Line &l = lines[instAt[k]];
            if (newIndex[k] < 0)
            {
                drop[instAt[k]] = true;
                continue;
            }
            auto f = fieldsOf(codeOf(l.text));
            if (f.size() < 2 || !isInt(f[0]))
                continue;
            bool changed = false;
            if (newId[k] != std::atoi(f[0].c_str()))
            {
                f[0] = std::to_string(newId[k]);
                changed = true;
            }
            if (f.size() >= 11 && isInt(f[10]))
            {
                const int lod = std::atoi(f[10].c_str());
                int nl = lod;
                if (lod >= 0)
                    nl = lod < static_cast<int>(newIndex.size()) ? newIndex[static_cast<size_t>(lod)] : -1;
                if (nl != lod)
                {
                    f[10] = std::to_string(nl);
                    changed = true;
                }
            }
            if (!changed)
                continue;
            std::string out;
            for (size_t j = 0; j < f.size(); ++j)
                out += (j ? ", " : "") + f[j];
            l.text = out;
            ++iplChanged;
        }
        std::vector<Line> kept;
        for (size_t i = 0; i < lines.size(); ++i)
            if (!drop[i])
                kept.push_back(lines[i]);
        if (indexMap)
            *indexMap = std::move(newIndex);
        return bytesOf(kept);
    }

    bool Remapper::iplAlignEnabled()
    {
        static const bool on = enabled() && sa_env::defaultOn("SA_MAPMODS_IPLALIGN");
        return on;
    }

    std::vector<uint8_t> Remapper::alignIplToDisc(const std::vector<uint8_t> &modBytes, const std::vector<uint8_t> &discBytes, size_t &kept, size_t &moved,
                                                  std::vector<int> *indexMap)
    {
        kept = moved = 0;
        if (indexMap)
            indexMap->clear();
        if ((modBytes.size() >= 4 && std::memcmp(modBytes.data(), "bnry", 4) == 0) || (discBytes.size() >= 4 && std::memcmp(discBytes.data(), "bnry", 4) == 0))
            return modBytes;
        struct Inst
        {
            std::string name, text;
            float p[3] = {0, 0, 0};
            size_t line = 0;
            int match = -1; // index of the other file's entry
        };
        auto read = [](const std::vector<Line> &lines) {
            std::vector<Inst> v;
            eachLine(lines, [&](const std::string &sec, size_t i, const std::string &c) {
                if (sec != "inst")
                    return;
                const auto f = fieldsOf(c);
                Inst in;
                in.line = i;
                in.text = lines[i].text;
                if (f.size() >= 6 && isInt(f[0]))
                {
                    in.name = lower(f[1]);
                    for (int k = 0; k < 3; ++k)
                        in.p[k] = static_cast<float>(std::atof(f[3 + static_cast<size_t>(k)].c_str()));
                }
                v.push_back(std::move(in));
            });
            return v;
        };
        std::vector<Line> mLines = linesOf(modBytes);
        const std::vector<Line> dLines = linesOf(discBytes);
        std::vector<Inst> mod = read(mLines), disc = read(dLines);
        if (disc.empty() || mod.empty())
            return modBytes;
        std::unordered_multimap<std::string, size_t> byName;
        for (size_t k = 0; k < mod.size(); ++k)
            if (!mod[k].name.empty())
                byName.emplace(mod[k].name, k);
        size_t matched = 0;
        for (size_t d = 0; d < disc.size(); ++d)
        {
            if (disc[d].name.empty())
                continue;
            const auto r = byName.equal_range(disc[d].name);
            for (auto it = r.first; it != r.second; ++it)
            {
                Inst &m = mod[it->second];
                if (m.match >= 0)
                    continue;
                if (std::fabs(m.p[0] - disc[d].p[0]) <= 0.5f && std::fabs(m.p[1] - disc[d].p[1]) <= 0.5f && std::fabs(m.p[2] - disc[d].p[2]) <= 0.5f)
                {
                    m.match = static_cast<int>(d);
                    disc[d].match = static_cast<int>(it->second);
                    ++matched;
                    break;
                }
            }
        }
        if (static_cast<double>(matched) < kIplAlignMin * static_cast<double>(disc.size()))
            return modBytes;
        // [sa] MAPSAVE: a line the mod moved further (up to kIplMovedMax) is still the disc's line. Kept next to the mod's it stood there
        // twice, and a spray tag counted twice (Proper Fixes lowers a tag in LAn by 0.58 m): the game refused every save (docs/MODS_MAPS.md)
        if (saveOrderEnabled())
            for (Inst &d : disc)
            {
                if (d.match >= 0 || d.name.empty())
                    continue;
                float best = kIplMovedMax * kIplMovedMax;
                const auto r = byName.equal_range(d.name);
                for (auto it = r.first; it != r.second; ++it)
                    if (mod[it->second].match < 0)
                    {
                        float q = 0;
                        for (int k = 0; k < 3; ++k)
                            q += (mod[it->second].p[k] - d.p[k]) * (mod[it->second].p[k] - d.p[k]);
                        if (q <= best)
                        {
                            best = q;
                            d.match = static_cast<int>(it->second);
                        }
                    }
                if (d.match >= 0)
                    mod[static_cast<size_t>(d.match)].match = static_cast<int>(&d - disc.data());
            }
        // new index of each mod entry: the disc's index when it matched, else after the disc's entries in the mod's order
        std::vector<int> newIndex(mod.size(), -1);
        int next = static_cast<int>(disc.size());
        for (size_t k = 0; k < mod.size(); ++k)
        {
            newIndex[k] = mod[k].match >= 0 ? mod[k].match : next++;
            if (static_cast<size_t>(newIndex[k]) != k)
                ++moved;
        }
        auto withLod = [&](const std::string &text) {
            const std::string code = codeOf(text);
            auto f = fieldsOf(code);
            if (f.size() < 11 || !isInt(f[10]))
                return text;
            const int lod = std::atoi(f[10].c_str());
            if (lod < 0)
                return text;
            const int nl = lod < static_cast<int>(newIndex.size()) ? newIndex[static_cast<size_t>(lod)] : -1;
            if (nl == lod)
                return text;
            f[10] = std::to_string(nl);
            std::string out;
            for (size_t j = 0; j < f.size(); ++j)
                out += (j ? ", " : "") + f[j];
            return out;
        };
        std::vector<std::string> order(static_cast<size_t>(next));
        for (size_t d = 0; d < disc.size(); ++d)
        {
            if (disc[d].match >= 0)
                order[d] = withLod(mod[static_cast<size_t>(disc[d].match)].text);
            else
            {
                order[d] = disc[d].text; // the disc's own line: its LOD index is a disc index, still valid
                ++kept;
            }
        }
        for (size_t k = 0; k < mod.size(); ++k)
            if (mod[k].match < 0)
                order[static_cast<size_t>(newIndex[k])] = withLod(mod[k].text);
        std::string eol = mLines[mod[0].line].eol;
        if (eol.empty())
            eol = "\n";
        std::vector<bool> isInst(mLines.size(), false);
        for (const Inst &m : mod)
            isInst[m.line] = true;
        std::vector<Line> out;
        bool placed = false;
        for (size_t i = 0; i < mLines.size(); ++i)
        {
            if (!isInst[i])
            {
                out.push_back(mLines[i]);
                continue;
            }
            if (placed)
                continue;
            placed = true;
            for (const std::string &t : order)
                out.push_back({t, eol});
        }
        if (indexMap)
            *indexMap = std::move(newIndex);
        return bytesOf(out);
    }

    std::unordered_map<int, std::string> Remapper::pcNames(const std::string &mod) const
    {
        std::unordered_map<int, std::string> out;
        for (const Def &d : m_defs) // the other mods' lines, the later one wins (the PC game's id table)
            if (d.mod != mod)
                out[d.pcId] = d.name;
        for (const Def &d : m_defs) // this mod's own lines over them
            if (d.mod == mod)
                out[d.pcId] = d.name;
        return out;
    }

    namespace
    {
        constexpr size_t kBnryHeader = 76, kBnryInst = 40;
        using sa_util::le32;
    }

    bool Remapper::readBinaryIpl(const std::vector<uint8_t> &bytes, std::vector<BinInst> &out, size_t *cars)
    {
        out.clear();
        if (cars)
            *cars = 0;
        if (bytes.size() < kBnryHeader || std::memcmp(bytes.data(), "bnry", 4) != 0)
            return false;
        // header: "bnry", then counts of instances, three unused sections, parked cars, one more; then {offset, size} pairs from 0x1C
        const uint32_t n = le32(bytes.data() + 4), off = le32(bytes.data() + 0x1C);
        if (cars)
            *cars = le32(bytes.data() + 0x14);
        if (off < kBnryHeader || off > bytes.size() || n > (bytes.size() - off) / kBnryInst)
            return false;
        out.resize(n);
        for (uint32_t i = 0; i < n; ++i)
        {
            const uint8_t *p = bytes.data() + off + size_t(i) * kBnryInst;
            BinInst &b = out[i];
            std::memcpy(b.pos, p, 12);
            std::memcpy(b.rot, p + 12, 16);
            b.id = static_cast<int32_t>(le32(p + 28));
            b.area = static_cast<int32_t>(le32(p + 32));
            b.lod = static_cast<int32_t>(le32(p + 36));
        }
        return true;
    }

    std::vector<uint8_t> Remapper::writeBinaryIpl(const std::vector<BinInst> &in)
    {
        std::vector<uint8_t> out{'b', 'n', 'r', 'y'};
        out.reserve(kBnryHeader + in.size() * kBnryInst);
        sa_util::putLe32(out, static_cast<uint32_t>(in.size()));
        while (out.size() < 0x1C)
            sa_util::putLe32(out, 0u); // the other sections: none
        sa_util::putLe32(out, static_cast<uint32_t>(kBnryHeader));
        out.resize(kBnryHeader, 0);
        for (const BinInst &b : in)
        {
            for (float v : b.pos)
                sa_util::putLeF32(out, v);
            for (float v : b.rot)
                sa_util::putLeF32(out, v);
            sa_util::putLe32(out, static_cast<uint32_t>(b.id));
            sa_util::putLe32(out, static_cast<uint32_t>(b.area));
            sa_util::putLe32(out, static_cast<uint32_t>(b.lod));
        }
        return out;
    }

    std::vector<std::vector<Remapper::BinInst>> Remapper::splitLikeDisc(const std::vector<BinInst> &placed, const std::vector<std::vector<BinInst>> &disc, size_t &outside)
    {
        outside = 0;
        std::vector<std::vector<BinInst>> out(disc.size());
        if (disc.empty())
            return out;
        struct Box
        {
            float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
            bool empty() const { return x0 > x1; }
        };
        std::vector<Box> box(disc.size());
        for (size_t f = 0; f < disc.size(); ++f)
            for (const BinInst &b : disc[f])
                if (std::isfinite(b.pos[0]) && std::isfinite(b.pos[1]))
                {
                    box[f].x0 = std::min(box[f].x0, b.pos[0]), box[f].x1 = std::max(box[f].x1, b.pos[0]);
                    box[f].y0 = std::min(box[f].y0, b.pos[1]), box[f].y1 = std::max(box[f].y1, b.pos[1]);
                }
        for (const BinInst &p : placed)
        {
            size_t best = disc.size();
            float bestArea = 0, bestDist = 0;
            bool inside = false;
            for (size_t f = 0; f < disc.size(); ++f)
            {
                const Box &b = box[f];
                if (b.empty())
                    continue;
                const float dx = std::max({b.x0 - p.pos[0], 0.0f, p.pos[0] - b.x1}), dy = std::max({b.y0 - p.pos[1], 0.0f, p.pos[1] - b.y1});
                const float dist = dx * dx + dy * dy, area = (b.x1 - b.x0) * (b.y1 - b.y0);
                const bool in = dist == 0.0f;
                if (best == disc.size() || (in && (!inside || area < bestArea)) || (!in && !inside && dist < bestDist))
                {
                    best = f, bestArea = area, bestDist = dist;
                    inside = in;
                }
            }
            if (best == disc.size())
                best = 0; // (no disc file has a placement: the first one)
            outside += inside ? 0 : 1;
            out[best].push_back(p);
        }
        return out;
    }

    std::vector<std::array<float, 3>> Remapper::instPositions(const std::vector<uint8_t> &textIpl)
    {
        std::vector<std::array<float, 3>> out;
        if (textIpl.size() >= 4 && std::memcmp(textIpl.data(), "bnry", 4) == 0)
            return out;
        eachLine(linesOf(textIpl), [&](const std::string &sec, size_t, const std::string &c) {
            if (sec != "inst")
                return;
            const auto f = fieldsOf(c);
            std::array<float, 3> p{0, 0, 0};
            if (f.size() >= 6)
                for (size_t k = 0; k < 3; ++k)
                    p[k] = static_cast<float>(std::atof(f[3 + k].c_str()));
            out.push_back(p);
        });
        return out;
    }

    std::vector<Remapper::BinInst> Remapper::translateBinary(const std::unordered_map<int, std::string> &pcName, const std::vector<BinInst> &in,
                                                             const std::vector<int> *lodMap, const std::vector<std::array<float, 3>> *lodPos, BinStats &st) const
    {
        std::vector<BinInst> out;
        out.reserve(in.size());
        for (const BinInst &b : in)
        {
            ++st.in;
            const auto n = pcName.find(b.id);
            if (n == pcName.end())
            {
                ++st.unknownId;
                ++st.unknownIds[b.id];
                continue;
            }
            const int id = idOf(n->second);
            if (id < 0)
            {
                ++st.noSlot;
                continue;
            }
            BinInst t = b;
            t.id = id;
            if (b.lod >= 0)
            {
                int l = b.lod;
                if (lodMap)
                    l = static_cast<size_t>(b.lod) < lodMap->size() ? (*lodMap)[static_cast<size_t>(b.lod)] : -1;
                if (l >= 0 && lodPos)
                {
                    if (static_cast<size_t>(l) >= lodPos->size())
                        l = -1;
                    else
                    {
                        const auto &q = (*lodPos)[static_cast<size_t>(l)];
                        const float dx = q[0] - b.pos[0], dy = q[1] - b.pos[1];
                        if (!(dx * dx + dy * dy <= kBinLodMax * kBinLodMax))
                            l = -1;
                    }
                }
                t.lod = l;
                ++(l >= 0 ? st.lodKept : st.lodLost);
            }
            out.push_back(t);
            ++st.placed;
        }
        return out;
    }

    bool saveOrderEnabled()
    {
        static const bool on = enabled() && sa_env::defaultOn("SA_MAPSAVE");
        return on;
    }

    std::vector<uint8_t> markSaveOrder(const std::vector<uint8_t> &served, const std::vector<uint8_t> *disc, SaveOrder &order)
    {
        if (served.size() >= 4 && std::memcmp(served.data(), "bnry", 4) == 0)
            return served;
        struct Inst
        {
            size_t line;
            std::vector<std::string> f;
            std::string name() const { return f.size() > 1 ? lower(f[1]) : std::string(); }
        };
        auto read = [](const std::vector<Line> &lines) {
            std::vector<Inst> v;
            eachLine(lines, [&](const std::string &sec, size_t i, const std::string &c) {
                if (sec == "inst")
                    v.push_back({i, fieldsOf(c)});
            });
            return v;
        };
        std::vector<Line> lines = linesOf(served);
        const std::vector<Inst> mine = read(lines), old = disc ? read(linesOf(*disc)) : std::vector<Inst>();
        bool same = mine.size() >= old.size();
        for (size_t i = 0; same && i < old.size(); ++i)
            same = mine[i].name() == old[i].name();
        uint32_t first = 0;
        if (!same && !mine.empty() && order.gaps.size() < kMarkGapMax) // the file is not the disc's with lines behind: all of its lines are new, the disc's stay free
        {
            std::vector<int> ids;
            for (const Inst &o : old)
                ids.push_back(o.f.empty() || !isInt(o.f[0]) ? -1 : std::atoi(o.f[0].c_str()));
            first = kMarkGap | static_cast<uint32_t>(order.gaps.size()) << kMarkGapShift;
            order.gaps.push_back(std::move(ids));
        }
        for (size_t i = 0; i < mine.size(); ++i)
        {
            const std::vector<std::string> &f = mine[i].f;
            uint32_t mark = i == 0 ? first : 0u;
            if (!same)
                mark |= kMarkNew | kMarkKeepTag;
            else if (i >= old.size())
                mark |= kMarkNew;
            else if (f.size() >= 6 && old[i].f.size() >= 6)
                for (size_t k = 3; k < 6; ++k)
                    if (std::fabs(std::atof(f[k].c_str()) - std::atof(old[i].f[k].c_str())) > 0.5)
                        mark |= kMarkMoved;
            if (!mark || f.size() < 6 || !isInt(f[2]))
                continue;
            const uint32_t area = static_cast<uint32_t>(std::atoi(f[2].c_str()));
            if (area >= 1u << kMarkGapShift)
                continue; // not an area id and flags the game knows
            order.newLines += (mark & kMarkNew) != 0u;
            setThirdField(lines[mine[i].line].text, std::to_string(area | mark));
        }
        return bytesOf(lines);
    }

    namespace
    {
        std::mutex g_orderMutex;
        SaveOrder g_order;
    }
    void setSaveOrder(SaveOrder order)
    {
        std::lock_guard<std::mutex> lock(g_orderMutex);
        g_order = std::move(order);
    }
    SaveOrder saveOrder()
    {
        std::lock_guard<std::mutex> lock(g_orderMutex);
        return g_order;
    }
}
