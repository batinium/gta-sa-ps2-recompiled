// [sa] PC map and object mods: model ids by name. See sa_mapmods.h and docs/MODS_MAPS.md.
#include "sa_mapmods.h"
#include "util/str.h" // sa_util::trim
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_wideids.h" // [sa] wide ids

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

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
        // the line without its `#` comment, trimmed
        std::string codeOf(const std::string &line)
        {
            const size_t h = line.find('#');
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
                const std::string l = lower(c);
                if (sec.empty())
                {
                    if (c.find(',') == std::string::npos)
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

    void Remapper::addDiscIde(const std::vector<uint8_t> &bytes)
    {
        if (m_taken.empty())
            m_taken.assign(::gtasa::wideids::kModelSlots, false);
        eachLine(linesOf(bytes), [&](const std::string &sec, size_t, const std::string &c) {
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
                m_disc.emplace(lower(f[1]), id); // the first id of a name stays
                if (f.size() >= 3)
                    m_discTxd.insert(lower(f[2]));
            }
        });
    }

    void Remapper::addModIde(const std::string &mod, const std::vector<uint8_t> &bytes)
    {
        eachLine(linesOf(bytes), [&](const std::string &sec, size_t, const std::string &c) {
            if (!objSection(sec))
                return;
            const auto f = fieldsOf(c);
            if (f.size() < 3 || !isInt(f[0]))
                return;
            m_defs.push_back(Def{std::atoi(f[0].c_str()), lower(f[1]), lower(f[2]), mod, sec});
        });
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
            if (newModelOk && d.sec != "objs") // (without a callback every kind gets a slot: the pure-text tests)
            {
                notes.push_back("object " + d.name + " (" + d.mod + ", " + d.sec + " line): timed and animated objects are not supported (the PS2's stores for them are full): its IDE line and placements are left out");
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
            if (sec != "objs")
                return;
            const auto f = fieldsOf(c);
            if (f.size() < 3 || !isInt(f[0]) || !m_newId.count(lower(f[1])))
                return;
            const auto t = txdTo.find(lower(f[2]));
            if (t == txdTo.end())
                return;
            // the third field of the line text (the comment, if any, follows the data)
            std::string &tx = lines[i].text;
            size_t a = tx.find(',');
            if (a == std::string::npos)
                return;
            a = tx.find(',', a + 1);
            if (a == std::string::npos)
                return;
            size_t b = tx.find(',', a + 1);
            const size_t h = tx.find('#');
            if (b == std::string::npos || (h != std::string::npos && h < b))
                b = h == std::string::npos ? tx.size() : h;
            std::string field = tx.substr(a + 1, b - a - 1);
            const size_t ws = field.find_first_not_of(" \t");
            const size_t we = field.find_last_not_of(" \t");
            if (ws == std::string::npos)
                return;
            field = field.substr(0, ws) + t->second + field.substr(we + 1);
            tx = tx.substr(0, a + 1) + field + tx.substr(b);
            ++n;
        });
        changed += n;
        if (!n)
            return bytes;
        return bytesOf(lines);
    }

    std::vector<uint8_t> Remapper::rewriteIpl(const std::string &mod, const std::vector<uint8_t> &bytes)
    {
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
        return bytesOf(kept);
    }

    bool Remapper::iplAlignEnabled()
    {
        static const bool on = enabled() && sa_env::defaultOn("SA_MAPMODS_IPLALIGN");
        return on;
    }

    std::vector<uint8_t> Remapper::alignIplToDisc(const std::vector<uint8_t> &modBytes, const std::vector<uint8_t> &discBytes, size_t &kept, size_t &moved)
    {
        kept = moved = 0;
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
        return bytesOf(out);
    }
}
