// [sa] See sa_mod_datafiles.h.
#include "game/sa_mod_datafiles.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_wideids.h"
#include "util/str.h" // lower / trim / join: the shared string helpers

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>

namespace gtasa::mods::datafiles
{
    namespace
    {
        using merge::Context;
        using merge::Result;
        using merge::Source;

        using sa_util::lower;
        using sa_util::upper; // util/str.h
        using sa_util::trim;

        // ---- text documents ----
        struct Doc
        {
            std::vector<std::string> lines;
            bool crlf = false, endsNl = true;
            std::string bad; // not a text file we can read
        };
        Doc readDoc(const std::vector<uint8_t> &bytes)
        {
            Doc d;
            size_t start = 0;
            if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
                start = 3; // UTF-8 byte order mark
            if (bytes.size() >= 2 && ((bytes[0] == 0xFF && bytes[1] == 0xFE) || (bytes[0] == 0xFE && bytes[1] == 0xFF)))
            {
                d.bad = "the file is UTF-16 text (the game reads 8-bit text)";
                return d;
            }
            std::string cur;
            for (size_t i = start; i < bytes.size(); ++i)
            {
                const uint8_t b = bytes[i];
                if (b == 0)
                {
                    d.bad = "the file holds binary data, not text";
                    return d;
                }
                if (b == '\n')
                {
                    if (!cur.empty() && cur.back() == '\r')
                    {
                        cur.pop_back();
                        d.crlf = true;
                    }
                    d.lines.push_back(std::move(cur));
                    cur.clear();
                }
                else
                    cur.push_back(static_cast<char>(b));
            }
            if (!cur.empty())
            {
                if (cur.back() == '\r')
                    cur.pop_back();
                d.lines.push_back(std::move(cur));
                d.endsNl = false;
            }
            return d;
        }

        struct Style
        {
            bool hash = false, semi = false, slash = false;
        };
        bool isBlank(const std::string &l) { return trim(l).empty(); }
        bool isComment(const std::string &l, const Style &st)
        {
            const size_t p = l.find_first_not_of(" \t");
            if (p == std::string::npos)
                return false;
            return (st.hash && l[p] == '#') || (st.semi && l[p] == ';') || (st.slash && l.compare(p, 2, "//") == 0);
        }
        // fields: split at white space and commas; the inline comment (from its marker on) cut off
        std::vector<std::string> tokens(const std::string &line, const Style &st, std::string *comment = nullptr)
        {
            std::vector<std::string> out;
            std::string cur;
            for (size_t i = 0; i < line.size(); ++i)
            {
                const char c = line[i];
                if ((st.hash && c == '#') || (st.semi && c == ';') || (st.slash && c == '/' && i + 1 < line.size() && line[i + 1] == '/'))
                {
                    if (comment)
                        *comment = trim(line.substr(i + (c == '/' ? 2 : 1)));
                    break;
                }
                if (c == ' ' || c == '\t' || c == ',' || c == '\r')
                {
                    if (!cur.empty())
                        out.push_back(std::move(cur)), cur.clear();
                }
                else
                    cur.push_back(c);
            }
            if (!cur.empty())
                out.push_back(std::move(cur));
            return out;
        }
        bool numeric(const std::string &t, double *v = nullptr)
        {
            if (t.empty())
                return false;
            char *end = nullptr;
            const double d = std::strtod(t.c_str(), &end);
            if (!end || *end != 0 || !std::isfinite(d))
                return false;
            if (v)
                *v = d;
            return true;
        }
        // comparison form: lower case, numbers by value (0.70 == 0.7)
        std::string norm(const std::vector<std::string> &f)
        {
            std::string s;
            for (const std::string &x : f)
            {
                std::string t = lower(x);
                double d;
                if (numeric(t, &d))
                {
                    char buf[40];
                    std::snprintf(buf, sizeof buf, "%.9g", d);
                    t = buf;
                }
                s += (s.empty() ? "" : " ") + t;
            }
            return s;
        }

        // ---- records ----
        struct Rec
        {
            std::string key;
            size_t first = 0, last = 0;     // line range in its document (a base record is replaced as a whole)
            std::vector<std::string> out;   // the lines written when it replaces / is added
            std::string value;              // comparison form
            size_t cols = 0;                // columns of the (first) line, for the column check
            std::string sig;                // block layout, must equal the base block's (melee, animgrp)
            std::string refuse;             // not empty: refused, why
        };
        struct Parse
        {
            const Doc &doc;
            bool isMod;
            const Doc *baseDoc;             // mods only
            const std::vector<Rec> *base;   // mods only: the base's records (alignment, vocabulary)
            const Context *ctx;
            std::vector<Rec> &out;
            std::vector<std::string> &notes; // what the parse converted or rewrote (one line each)
        };
        struct Spec
        {
            const char *label;
            Style style;
            char stopAt = 0; // a line starting with this ends the data (object.dat: '*')
            std::function<void(Parse &)> parse;
            bool allowNew = false;
            size_t maxNew = 0;
            std::function<bool(size_t mod, size_t base)> colsOk; // default: equal
            std::function<std::string(const Rec &, const Rec *)> extra; // reason or ""
            Spec() : label(""), style(), stopAt(0) {}
            Spec(const char *l, Style st, char stop, std::function<void(Parse &)> p) : label(l), style(st), stopAt(stop), parse(std::move(p)) {}
        };

        struct State
        {
            std::vector<std::string> stack;
            std::unordered_map<std::string, int> occ;
        };
        // one record a line: keyFn(tokens, state) -> key ("" = not a record)
        void lineRecords(Parse &p, const Style &st, char stopAt, const std::function<std::string(const std::vector<std::string> &, State &)> &keyFn)
        {
            State state;
            for (size_t i = 0; i < p.doc.lines.size(); ++i)
            {
                const std::string &l = p.doc.lines[i];
                const size_t f = l.find_first_not_of(" \t");
                if (f == std::string::npos || isComment(l, st))
                    continue;
                if (stopAt && l[f] == stopAt)
                    break;
                const std::vector<std::string> t = tokens(l, st);
                if (t.empty())
                    continue;
                const std::string key = keyFn(t, state);
                if (key.empty())
                    continue;
                Rec r;
                r.key = key;
                r.first = r.last = i;
                r.out = {trim(l)};
                r.value = norm(t);
                r.cols = t.size();
                p.out.push_back(std::move(r));
            }
        }
        // a table entry whose records are lines (lineRecords): the style and the stop character given once
        Spec lineSpec(const char *label, const Style &st, char stopAt, std::function<std::string(const std::vector<std::string> &, State &)> keyFn)
        {
            return Spec{label, st, stopAt, [st, stopAt, keyFn](Parse &p) { lineRecords(p, st, stopAt, keyFn); }};
        }
        std::string occKey(State &s, const std::string &base) { return base + "#" + std::to_string(s.occ[base]++); }

        // ---- timecyc.dat / timecycp.dat ----
        // PS2 row: 52 values (weather x 8 hours = 184 rows). The PC game's row has 58: Amb_bl and Amb_Obj_bl (3 values each, after
        // Amb and Amb_Obj) come in addition. Integer columns are read with %d: a PC value written 22.0 would stop the reader.
        constexpr size_t kTcCols = 52, kTcPcCols = 58, kTcHours = 8;
        std::vector<std::string> weatherNames(const Doc &d)
        {
            std::vector<std::string> n;
            for (const std::string &l : d.lines)
                if (l.compare(0, 4, "////") == 0)
                {
                    std::string r = l;
                    r.erase(0, r.find_first_not_of('/'));
                    r = trim(r);
                    if (!r.empty() && r.find_first_of(" \t") == std::string::npos)
                        n.push_back(upper(r));
                }
            return n;
        }
        void parseTimecyc(Parse &p)
        {
            const Style st{false, false, true};
            struct Row
            {
                size_t line;
                std::vector<std::string> t;
            };
            std::vector<Row> rows;
            std::vector<std::pair<size_t, std::string>> heads; // index of the first row of the block, weather name
            for (size_t i = 0; i < p.doc.lines.size(); ++i)
            {
                const std::string &l = p.doc.lines[i];
                if (isBlank(l))
                    continue;
                if (isComment(l, st))
                {
                    if (l.compare(0, 4, "////") == 0)
                    {
                        std::string r = l;
                        r.erase(0, r.find_first_not_of('/'));
                        r = trim(r);
                        if (!r.empty() && r.find_first_of(" \t") == std::string::npos)
                            heads.emplace_back(rows.size(), upper(r));
                    }
                    continue;
                }
                std::vector<std::string> t = tokens(l, st);
                if (!t.empty())
                    rows.push_back({i, std::move(t)});
            }
            auto keyOf = [](size_t w, size_t h) { return "w" + std::to_string(w) + "h" + std::to_string(h); };
            if (!p.isMod)
            {
                for (size_t i = 0; i < rows.size(); ++i)
                {
                    Rec r;
                    r.key = keyOf(i / kTcHours, i % kTcHours);
                    r.first = r.last = rows[i].line;
                    r.out = {trim(p.doc.lines[rows[i].line])};
                    r.value = norm(rows[i].t);
                    r.cols = rows[i].t.size();
                    p.out.push_back(std::move(r));
                }
                return;
            }
            // which columns are floats: those the disc's file writes with a decimal point
            std::vector<bool> isFloat(kTcCols, false);
            for (const Rec &b : *p.base)
            {
                const std::vector<std::string> bt = tokens(b.out[0], st);
                for (size_t c = 0; c < bt.size() && c < kTcCols; ++c)
                    if (bt[c].find('.') != std::string::npos)
                        isFloat[c] = true;
            }
            const size_t baseRows = p.base->size();
            size_t converted = 0, rounded = 0, filled = 0, halved = 0;
            auto convert = [&](const std::vector<std::string> &in, size_t at, std::string &why) -> std::vector<std::string> {
                std::vector<std::string> t;
                if (in.size() == kTcCols)
                    t = in;
                else if (in.size() == kTcPcCols)
                {
                    t = in;
                    t.erase(t.begin() + 6, t.begin() + 12); // Amb_bl, Amb_Obj_bl
                    ++converted;
                }
                else if (in.size() == kTcCols - 1 && at < baseRows)
                {
                    // the last value (DirMult) left out: the PC game reads a row in order and does not mind; the disc's row has it
                    t = in;
                    t.push_back(tokens((*p.base)[at].out[0], st).back());
                    ++filled;
                }
                else
                {
                    why = "PC format differs: " + std::to_string(in.size()) + " columns, the PS2 game reads " + std::to_string(kTcCols) +
                          " (the PC game's " + std::to_string(kTcPcCols) + " are converted)";
                    return {};
                }
                for (size_t c = 0; c < t.size(); ++c)
                {
                    double v;
                    if (!numeric(t[c], &v))
                    {
                        why = "column " + std::to_string(c + 1) + " '" + t[c] + "' is not a number (the game's reader would stop there)";
                        return {};
                    }
                    if (!isFloat[c])
                    {
                        const double r = std::min(255.0, std::max(0.0, std::floor(v + 0.5)));
                        if (r != v)
                            ++rounded;
                        t[c] = std::to_string(static_cast<int>(r));
                    }
                    else if (std::fabs(v) > 1.0e6)
                    {
                        why = "column " + std::to_string(c + 1) + " '" + t[c] + "' is out of range";
                        return {};
                    }
                }
                // Alpha1 / Alpha2, the screen filter's strength: full is 127 on the PS2 and 255 in a PC file. A larger value
                // taken as it is smears the whole picture. A value the disc's own row has stays (two of its rows are higher).
                const std::vector<std::string> dt = at < baseRows ? tokens((*p.base)[at].out[0], st) : std::vector<std::string>();
                for (const size_t c : {size_t(40), size_t(44)})
                    if (const int a = std::atoi(t[c].c_str()); a > 128 && !(c < dt.size() && std::atoi(dt[c].c_str()) == a))
                    {
                        t[c] = std::to_string(a / 2);
                        ++halved;
                    }
                return t;
            };
            auto add = [&](size_t w, size_t h, const Row &row) {
                Rec r;
                r.key = keyOf(w, h);
                r.first = r.last = row.line;
                std::string why;
                std::vector<std::string> t = convert(row.t, w * kTcHours + h, why);
                if (t.empty())
                    r.refuse = why;
                else
                {
                    r.out = {sa_util::join(t, "\t")};
                    r.value = norm(t);
                    r.cols = t.size();
                }
                p.out.push_back(std::move(r));
            };
            auto refuseAll = [&](const std::string &why) {
                Rec r;
                r.key = "timecyc";
                r.refuse = why;
                p.out.push_back(std::move(r));
            };
            if (rows.size() == baseRows)
            {
                const std::vector<std::string> bn = weatherNames(*p.baseDoc);
                if (!heads.empty() && heads.size() == bn.size())
                    for (size_t i = 0; i < heads.size(); ++i)
                        if (heads[i].second != bn[i])
                        {
                            p.notes.push_back("weather block " + std::to_string(i + 1) + " is named " + heads[i].second + ", the PS2 file's is " + bn[i] + ": matched by position");
                            break;
                        }
                for (size_t i = 0; i < rows.size(); ++i)
                    add(i / kTcHours, i % kTcHours, rows[i]);
            }
            else if (!heads.empty())
            {
                const std::vector<std::string> bn = weatherNames(*p.baseDoc);
                for (size_t h = 0; h < heads.size(); ++h)
                {
                    const size_t from = heads[h].first, to = h + 1 < heads.size() ? heads[h + 1].first : rows.size();
                    const auto w = std::find(bn.begin(), bn.end(), heads[h].second);
                    if (w == bn.end())
                    {
                        refuseAll("weather " + heads[h].second + " is not one of the PS2 game's 23");
                        continue;
                    }
                    if (to - from != kTcHours)
                    {
                        Rec r;
                        r.key = keyOf(static_cast<size_t>(w - bn.begin()), 0);
                        r.refuse = "weather " + heads[h].second + " has " + std::to_string(to - from) + " rows, the PS2 game reads " + std::to_string(kTcHours) + " hours";
                        p.out.push_back(std::move(r));
                        continue;
                    }
                    for (size_t j = from; j < to; ++j)
                        add(static_cast<size_t>(w - bn.begin()), j - from, rows[j]);
                }
            }
            else if (rows.size() % 23 == 0 && rows.size() / 23 == 24)
                refuseAll("24-hour time cycle (" + std::to_string(rows.size()) + " rows): the PS2 game has 8 hours a weather (a PC plug-in makes the 24-hour layout)");
            else
                refuseAll(std::to_string(rows.size()) + " data rows, the PS2 game reads " + std::to_string(baseRows) + " (23 weathers x 8 hours) and the file has no weather headers to match by");
            if (converted)
                p.notes.push_back(std::to_string(converted) + " rows converted from the PC layout (" + std::to_string(kTcPcCols) + " columns) to the PS2's " + std::to_string(kTcCols) + ": Amb_bl and Amb_Obj_bl dropped");
            if (halved)
                p.notes.push_back(std::to_string(halved) + " screen filter strengths halved (the PC scale is twice the PS2's)");
            if (rounded)
                p.notes.push_back(std::to_string(rounded) + " whole-number values rounded / limited to 0-255 (the game reads them as integers)");
        }

        // ---- ped.dat: acquaintance blocks ----
        // CIVMALE          <- a ped type at the start of the line
        //     Respect CIVMALE  <- Hate / Dislike / Like / Respect + types
        void parsePedDat(Parse &p)
        {
            const Style st{true, false, false};
            std::set<std::string> known; // every word the disc's file uses as a ped type (DEALER and CRIMINAL are only ever named)
            if (p.baseDoc)
                for (const std::string &l : p.baseDoc->lines)
                    if (!isComment(l, st))
                        for (const std::string &w : tokens(l, st))
                            known.insert(lower(w));
            Rec cur;
            bool open = false;
            std::vector<std::string> body;
            auto close = [&] {
                if (open)
                {
                    cur.value = cur.key + "|";
                    for (const std::string &b : body)
                        cur.value += norm(tokens(b, st)) + ";";
                    p.out.push_back(std::move(cur));
                }
                cur = Rec();
                body.clear();
                open = false;
            };
            for (size_t i = 0; i < p.doc.lines.size(); ++i)
            {
                const std::string &l = p.doc.lines[i];
                if (isBlank(l) || isComment(l, st))
                    continue;
                const std::vector<std::string> t = tokens(l, st);
                if (t.empty())
                    continue;
                if (!std::isspace(static_cast<unsigned char>(l[0])) && t.size() == 1)
                {
                    close();
                    cur.key = "ped:" + lower(t[0]);
                    cur.first = cur.last = i;
                    cur.out = {upper(t[0])};
                    cur.cols = 1;
                    open = true;
                    continue;
                }
                if (!open)
                    continue;
                cur.last = i;
                cur.out.push_back("    " + trim(l.substr(0, l.find('#'))));
                body.push_back(trim(l.substr(0, l.find('#'))));
                if (p.isMod && cur.refuse.empty())
                {
                    const std::string kw = lower(t[0]);
                    if (kw != "hate" && kw != "dislike" && kw != "like" && kw != "respect")
                        cur.refuse = "line '" + t[0] + " ...' is not Hate / Dislike / Like / Respect";
                    else
                        for (size_t k = 1; k < t.size(); ++k)
                            if (!known.count(lower(t[k])))
                            {
                                cur.refuse = "relation to ped type '" + t[k] + "', which the PS2 game's ped.dat has not (a fixed list, in the game's order)";
                                break;
                            }
                }
            }
            close();
        }

        // ---- melee.dat: START_LEVELS / START_COMBO blocks ----
        void parseMelee(Parse &p)
        {
            const Style st{true, false, false};
            Rec cur;
            bool open = false;
            std::string sig, value;
            for (size_t i = 0; i < p.doc.lines.size(); ++i)
            {
                const std::string &l = p.doc.lines[i];
                if (isBlank(l) || isComment(l, st))
                    continue;
                const std::vector<std::string> t = tokens(l, st);
                if (t.empty())
                    continue;
                const std::string kw = upper(t[0]);
                if (!open && (kw == "START_LEVELS" || kw == "START_COMBO"))
                {
                    cur = Rec();
                    cur.key = kw == "START_LEVELS" ? "levels" : "combo:" + (t.size() > 1 ? lower(t[1]) : std::string("?"));
                    cur.first = i;
                    sig = kw;
                    value = norm(t) + ";";
                    cur.out = {trim(l)};
                    open = true;
                    continue;
                }
                if (!open)
                    continue;
                cur.out.push_back((kw == "END_COMBO" || kw == "END_LEVELS" ? "" : "\t") + trim(l));
                value += norm(t) + ";";
                sig += "|" + lower(t[0]) + "/" + std::to_string(t.size()) + "/";
                for (size_t k = 1; k < t.size(); ++k)
                    sig += numeric(t[k]) ? 'n' : 's';
                if (kw == "END_COMBO" || kw == "END_LEVELS")
                {
                    cur.last = i;
                    cur.value = value;
                    cur.sig = sig;
                    cur.cols = cur.out.size();
                    p.out.push_back(std::move(cur));
                    cur = Rec();
                    open = false;
                }
            }
        }

        // ---- animgrp.dat: "name, file, type, count" + names + end ----
        void parseAnimGrp(Parse &p)
        {
            const Style st{true, false, false};
            Rec cur;
            bool open = false;
            std::string value, file, type, count;
            size_t body = 0;
            for (size_t i = 0; i < p.doc.lines.size(); ++i)
            {
                const std::string &l = p.doc.lines[i];
                if (isBlank(l) || isComment(l, st))
                    continue;
                const std::vector<std::string> t = tokens(l, st);
                if (t.empty())
                    continue;
                if (!open)
                {
                    if (t.size() != 4 || upper(t[0]) == "END")
                        continue;
                    cur = Rec();
                    cur.key = "grp:" + lower(t[0]);
                    cur.first = i;
                    cur.out = {trim(l)};
                    file = lower(t[1]);
                    type = lower(t[2]);
                    count = t[3];
                    value = norm(t) + ";";
                    body = 0;
                    open = true;
                    continue;
                }
                cur.out.push_back("\t" + trim(l));
                if (lower(t[0]) == "end")
                {
                    cur.last = i;
                    cur.value = value;
                    cur.sig = file + "|" + type + "|" + count + "|" + std::to_string(body);
                    cur.cols = body;
                    p.out.push_back(std::move(cur));
                    cur = Rec();
                    open = false;
                    continue;
                }
                ++body;
                value += norm(t) + ";";
            }
        }

        // ---- pedgrp.dat / cargrp.dat: one line a group, the group named by its comment (or its position) ----
        void parseGroups(Parse &p, bool peds)
        {
            const Style st{true, false, false};
            std::set<std::string> vocab;
            if (p.isMod)
            {
                for (const Rec &b : *p.base)
                    for (const std::string &n : tokens(b.out[0], st))
                        vocab.insert(lower(n));
                if (peds)
                {
                    std::vector<uint8_t> ide;
                    if (p.ctx && p.ctx->readDisc && p.ctx->readDisc("DATA/PEDS.IDE", ide))
                    {
                        bool in = false;
                        for (const std::string &l : readDoc(ide).lines)
                        {
                            const std::vector<std::string> t = tokens(l, st);
                            if (t.size() == 1 && lower(t[0]) == "peds")
                                in = true;
                            else if (t.size() == 1 && lower(t[0]) == "end")
                                in = false;
                            else if (in && t.size() > 1)
                                vocab.insert(lower(t[1]));
                        }
                    }
                    if (p.ctx && p.ctx->newPeds) // [sa] the people mods add
                        vocab.insert(p.ctx->newPeds->begin(), p.ctx->newPeds->end());
                }
                else if (p.ctx && p.ctx->vehicles)
                    for (const std::string &v : *p.ctx->vehicles)
                        vocab.insert(lower(v));
            }
            std::unordered_map<std::string, int> occ;
            size_t index = 0, dropped = 0;
            for (size_t i = 0; i < p.doc.lines.size(); ++i)
            {
                const std::string &l = p.doc.lines[i];
                if (isBlank(l) || isComment(l, st))
                    continue;
                std::string comment;
                std::vector<std::string> t = tokens(l, st, &comment);
                if (t.empty())
                    continue;
                std::string label;
                for (char c : lower(comment))
                    if (!(std::isspace(static_cast<unsigned char>(c)) && (label.empty() || label.back() == ' ')))
                        label.push_back(std::isspace(static_cast<unsigned char>(c)) ? ' ' : c);
                while (!label.empty() && label.back() == ' ')
                    label.pop_back();
                Rec r;
                r.first = r.last = i;
                if (!label.empty())
                    r.key = "g:" + label + "#" + std::to_string(occ[label]++);
                else if (p.isMod && index < p.base->size())
                    r.key = (*p.base)[index].key;
                else
                    r.key = "g:@" + std::to_string(index);
                ++index;
                if (p.isMod)
                {
                    const size_t maxMembers = [] {
#if defined(SA_CARGRP_WIDE) && SA_CARGRP_WIDE == 0
                        return size_t{23};
#else
                        if (sa_env::off("SA_CARGRP_WIDE"))
                            return size_t{23};
                        return static_cast<size_t>(wideids::kCarGrpMaxPerGroup > 32u ? wideids::kCarGrpMaxPerGroup : 63u);
#endif
                    }();
                    const size_t cap = peds ? size_t{21} : maxMembers;
                    std::vector<std::string> keep;
                    for (const std::string &n : t)
                        if (vocab.count(lower(n)))
                            keep.push_back(n);
                        else
                            ++dropped;
                    if (keep.empty())
                        r.refuse = "none of its " + std::to_string(t.size()) + std::string(peds ? " ped" : " vehicle") + " names is a model the PS2 game has";
                    else if (keep.size() > cap)
                        keep.resize(cap), ++dropped;
                    if (keep.size() != t.size() || t.size() > cap)
                    {
                        t = keep;
                        std::string txt;
                        for (const std::string &k : keep)
                            txt += (txt.empty() ? "" : ", ") + k;
                        r.out = {txt + (comment.empty() ? "" : "\t# " + comment)};
                    }
                    else
                        r.out = {trim(l)};
                }
                else
                    r.out = {trim(l)};
                r.value = norm(t);
                r.cols = t.size();
                p.out.push_back(std::move(r));
            }
            if (dropped)
                p.notes.push_back(std::to_string(dropped) + " names left out of the groups (not a known " + (peds ? "ped" : "vehicle") + " model, or past the group capacity)");
        }

        // ---- popcycle.dat: rows under "// SECTION" and "// Weekday / Weekend" ----
        void parsePopcycle(Parse &p)
        {
            const Style st{false, false, true};
            std::string sect = "?", sub = "?";
            bool prevRule = false;
            size_t idx = 0;
            for (size_t i = 0; i < p.doc.lines.size(); ++i)
            {
                const std::string &l = p.doc.lines[i];
                if (isBlank(l))
                    continue;
                if (isComment(l, st))
                {
                    size_t n = 0;
                    while (n < l.size() && (l[n] == ' ' || l[n] == '\t'))
                        ++n;
                    size_t sl = 0;
                    while (n + sl < l.size() && l[n + sl] == '/')
                        ++sl;
                    const std::string rest = trim(l.substr(n + sl));
                    const std::string lr = lower(rest);
                    if (sl >= 20 && rest.empty())
                    {
                        prevRule = true;
                        continue;
                    }
                    if (lr.rfind("weekday", 0) == 0 || lr.rfind("weekend", 0) == 0)
                    {
                        sub = lr.rfind("weekday", 0) == 0 ? "wd" : "we";
                        idx = 0;
                    }
                    else if (prevRule && sl == 2 && !rest.empty() && std::isupper(static_cast<unsigned char>(rest[0])))
                    {
                        sect = upper(rest);
                        sub = "?";
                        idx = 0;
                    }
                    prevRule = false;
                    continue;
                }
                prevRule = false;
                const std::vector<std::string> t = tokens(l, st);
                if (t.empty() || !numeric(t[0]))
                    continue;
                Rec r;
                r.key = "pop:" + sect + ":" + sub + ":" + std::to_string(idx++);
                r.first = r.last = i;
                r.out = {trim(l)};
                r.value = norm(t);
                r.cols = t.size();
                if (p.isMod)
                    for (size_t k = 0; k < t.size(); ++k)
                        if (!numeric(t[k]))
                        {
                            r.refuse = "column " + std::to_string(k + 1) + " '" + t[k] + "' is not a number";
                            break;
                        }
                p.out.push_back(std::move(r));
            }
        }

        std::string extraObject(const Rec &r, const Rec *)
        {
            // name, then numbers (mass .. fx type, 3 offsets), the fx name, then the breakable numbers of a 24-column line
            const std::vector<std::string> t = tokens(r.out[0], Style{false, true, false});
            if (t.size() != 17 && t.size() != 24 && t.size() != 14)
                return "PC format differs: " + std::to_string(t.size()) + " columns (the PS2 reader takes 17, or 24 with the breakable columns)";
            for (size_t c = 1; c < t.size(); ++c)
                if (c != 16 && !numeric(t[c]))
                    return "column " + std::to_string(c + 1) + " '" + t[c] + "' is not a number";
            if (t[0].size() > 23)
                return "name longer than 23 characters";
            return {};
        }

        // ---- stream.ini ----
        // The disc's STREAM.INI, read at start by the INIT.NM overlay: the streaming budget and the post effects. A PC mod's copy
        // holds the PC game's tuning; pe_lightingbasecap 10.35 / pe_lightingbasemult 10.5 (disc 0.35 / 0.4) wash the outdoor
        // world out to white, pe_leftx / topy / rightx / bottomy 16 (the PC game's own default; disc 8) doubles the screen filter's
        // offset and draws coloured ghost edges (a blurry picture), and memory / vehicles size the console's own heap. Each key: the
        // disc's value unless in range.
        std::string extraStreamIni(const Rec &rec, const Rec *)
        {
            struct Range
            {
                const char *key;
                double lo, hi;
            };
            static const Range ranges[] = {{"pe_lightchangerate", 0, 0.01}, {"pe_lightingbasecap", 0, 1}, {"pe_lightingbasemult", 0, 1},
                                           {"pe_leftx", 0, 8}, {"pe_topy", 0, 8}, {"pe_rightx", 0, 8}, {"pe_bottomy", 0, 8},
                                           {"pe_bradiosity", 0, 1}, {"def_brightness_ntsc", 0, 512}, {"def_brightness_pal", 0, 512}};
            if (rec.key == "memory" || rec.key == "devkit_memory" || rec.key == "vehicles")
                return "a PC setting for memory / loaded cars (the port sets the model memory itself)";
            const std::vector<std::string> t = tokens(rec.out.empty() ? std::string() : rec.out[0], Style{true, false, false});
            for (const Range &g : ranges)
            {
                if (rec.key != g.key)
                    continue;
                double v = 0;
                if (t.size() < 2 || !numeric(t[1], &v))
                    return "not a number";
                if (v < g.lo || v > g.hi)
                {
                    char why[96];
                    std::snprintf(why, sizeof why, "%.9g is outside %.9g to %.9g, what the PS2 post effects take", v, g.lo, g.hi);
                    return why;
                }
                return {};
            }
            return "not a setting with a known safe range";
        }

        // ---- the specs ----
        const Spec *specFor(const std::string &leaf)
        {
            static const std::map<std::string, Spec> table = [] {
                std::map<std::string, Spec> m;
                Spec tc{"timecyc", Style{false, false, true}, 0, parseTimecyc};
                tc.colsOk = [](size_t a, size_t b) { return a == b; };
                m["timecyc.dat"] = tc;
                tc.label = "timecyc (prelit)";
                m["timecycp.dat"] = tc;

                {
                    Spec s = lineSpec("stream settings", Style{true, false, false}, 0, [](const std::vector<std::string> &t, State &) { return lower(t[0]); });
                    s.extra = extraStreamIni;
                    m["stream.ini"] = s;
                }

                m["ped.dat"] = Spec{"ped types", Style{true, false, false}, 0, parsePedDat};
                m["melee.dat"] = Spec{"melee combos", Style{true, false, false}, 0, parseMelee};
                m["animgrp.dat"] = Spec{"animation groups", Style{true, false, false}, 0, parseAnimGrp};
                {
                    Spec s{"ped groups", Style{true, false, false}, 0, [](Parse &p) { parseGroups(p, true); }};
                    s.colsOk = [](size_t, size_t) { return true; }; // a group holds any number of names (up to 32)
                    m["pedgrp.dat"] = s;
                    Spec c{"car groups", Style{true, false, false}, 0, [](Parse &p) { parseGroups(p, false); }};
                    c.colsOk = s.colsOk;
                    m["cargrp.dat"] = c;
                }
                {
                    Spec s{"popcycle", Style{false, false, true}, 0, parsePopcycle};
                    s.colsOk = [](size_t a, size_t b) { return a >= 22 && a <= 25 && b >= 22 && b <= 25; };
                    m["popcycle.dat"] = s;
                }
                {
                    Spec s = lineSpec("ped stats", Style{true, false, false}, 0, [](const std::vector<std::string> &t, State &) {
                        return lower(t[0]).rfind("stat_", 0) == 0 ? lower(t[0]) : std::string();
                    });
                    m["pedstats.dat"] = s;
                }
                {
                    Spec s = lineSpec("object.dat", Style{false, true, false}, '*', [](const std::vector<std::string> &t, State &s) {
                        return std::isalnum(static_cast<unsigned char>(t[0][0])) || t[0][0] == '_' ? occKey(s, lower(t[0])) : std::string();
                    });
                    s.allowNew = true;
                    const bool wideOn = sa_env::flagExact("SA_OBJECTDAT_WIDE", true);
                    s.maxNew = (wideOn && gtasa::wideids::kObjectDatCapacity > 160u) ? (gtasa::wideids::kObjectDatCapacity - 160u) : 64u;
                    s.colsOk = [](size_t a, size_t b) { return a == b || ((a == 17 || a == 24) && (b == 17 || b == 24)); };
                    s.extra = extraObject;
                    m["object.dat"] = s;
                }
                {
                    Spec s = lineSpec("surface adhesion", Style{false, true, false}, 0, [](const std::vector<std::string> &t, State &) { return lower(t[0]); });
                    m["surface.dat"] = s;
                }
                {
                    Spec s = lineSpec("surface info", Style{true, false, false}, 0, [](const std::vector<std::string> &t, State &s) { return occKey(s, lower(t[0])); });
                    m["surfinfo.dat"] = s;
                    s.label = "surface audio";
                    m["surfaud.dat"] = s;
                }
                {
                    Spec s = lineSpec("plants", Style{false, true, false}, 0, [](const std::vector<std::string> &t, State &s) {
                        return numeric(t.size() > 1 ? t[1] : "") ? occKey(s, lower(t[0]) + "/" + t[1]) : std::string();
                    });
                    m["plants.dat"] = s;
                }
                {
                    Spec s = lineSpec("procedural objects", Style{true, false, false}, 0, [](const std::vector<std::string> &t, State &s) {
                        return t.size() > 2 ? occKey(s, lower(t[0]) + "/" + lower(t[1])) : std::string();
                    });
                    m["procobj.dat"] = s;
                }
                {
                    Spec s = lineSpec("stat messages", Style{true, false, false}, 0, [](const std::vector<std::string> &t, State &s) {
                        return t.size() > 3 && numeric(t[0]) ? occKey(s, t[0] + "/" + lower(t[1]) + "/" + lower(t[2])) : std::string();
                    });
                    m["statdisp.dat"] = s;
                }
                {
                    Spec s = lineSpec("shopping", Style{true, false, false}, 0, [](const std::vector<std::string> &t, State &s) -> std::string {
                        if (lower(t[0]) == "section" && t.size() > 1)
                        {
                            s.stack.push_back(lower(t[1]));
                            return {};
                        }
                        if (lower(t[0]) == "end")
                        {
                            if (!s.stack.empty())
                                s.stack.pop_back();
                            return {};
                        }
                        std::string path;
                        for (const std::string &x : s.stack)
                            path += x + "/";
                        return occKey(s, path + lower(t[0]));
                    });
                    m["shopping.dat"] = s;
                }
                return m;
            }();
            const auto it = table.find(leaf);
            return it == table.end() ? nullptr : &it->second;
        }

        // Compiled or binary-like text the PS2 game reads and the PC game also has under the same name with another layout: the
        // mod's copy replaces the disc's only when it starts like the disc's.
        std::string firstSig(const std::vector<uint8_t> &bytes)
        {
            const Doc d = readDoc(bytes);
            if (!d.bad.empty())
                return "?" + d.bad;
            for (const std::string &l : d.lines)
            {
                const std::vector<std::string> t = tokens(l, Style{false, false, false});
                if (t.empty())
                    continue;
                if (lower(t[0]).rfind("event_", 0) == 0)
                    return "event_";
                return lower(t[0]) + (t.size() > 1 ? " " + lower(t[1]) : std::string());
            }
            return {};
        }
        bool isWholeFile(const std::string &path)
        {
            static const std::set<std::string> w = {"data/water.dat", "data/water1.dat", "data/decision/pedevent.txt"};
            return w.count(path) || (path.rfind("data/decision/allowed/", 0) == 0 && (path.size() > 4 && (path.compare(path.size() - 4, 4, ".ped") == 0 || path.compare(path.size() - 4, 4, ".grp") == 0)));
        }
        std::string dataLeaf(const std::string &lowerPath)
        {
            if (lowerPath == "stream.ini") // the one handled file in the disc's root
                return lowerPath;
            const std::string pre = "data/";
            if (lowerPath.rfind(pre, 0) != 0)
                return {};
            const std::string rest = lowerPath.substr(pre.size());
            return rest.find('/') == std::string::npos ? rest : std::string();
        }

        Result runWhole(const std::string &path, const std::vector<uint8_t> &base, const std::vector<Source> &mods)
        {
            Result r;
            r.bytes = base;
            const std::string want = firstSig(base);
            std::string winner;
            r.shares.resize(mods.size());
            for (const Source &s : mods)
            {
                Result::Share &own = r.shares[static_cast<size_t>(&s - mods.data())];
                if (!s.bytes)
                    continue;
                const std::string got = firstSig(*s.bytes);
                if (got != want)
                {
                    ++r.misfits, ++own.misfits;
                    ++r.guarded;
                    std::string why = "refused: the file starts with '" + (got.empty() ? std::string("(nothing)") : got) + "', the PS2 game's file with '" + want + "'";
                    if (path == "data/water.dat" && got.rfind("processed", 0) == 0)
                        why += " (the PC game's water.dat, a quad table; the console's WATER1.DAT has that role in another layout and WATER.DAT is a compiled table: not converted)";
                    else
                        why += " (PC layout, not converted); the disc's file stays";
                    r.guardNotes.push_back(s.mod + ": '" + path + "' " + why);
                    continue;
                }
                if (!winner.empty() && *s.bytes != r.bytes)
                {
                    ++r.conflicts;
                    r.notes.push_back(path + ": replaced by " + winner + " and " + s.mod + ", " + s.mod + " wins");
                }
                winner = s.mod;
                if (*s.bytes != r.bytes)
                    ++r.changed;
                own.changed = *s.bytes != base;
                r.bytes = *s.bytes;
            }
            return r;
        }

        Result runSpec(const Spec &spec, const std::vector<uint8_t> &baseBytes, const std::vector<Source> &mods, const Context &ctx)
        {
            Result r;
            r.bytes = baseBytes;
            Doc bd = readDoc(baseBytes);
            if (!bd.bad.empty())
                return r;
            std::vector<Rec> base;
            std::vector<std::string> baseNotes;
            {
                Parse bp{bd, false, nullptr, nullptr, &ctx, base, baseNotes};
                spec.parse(bp);
            }
            std::unordered_map<std::string, size_t> baseAt;
            for (size_t i = 0; i < base.size(); ++i)
                baseAt.emplace(base[i].key, i);
            struct Win
            {
                Rec rec;
                std::string mod;
            };
            std::unordered_map<std::string, Win> changed, added;
            std::vector<std::string> addedOrder;
            r.shares.resize(mods.size());
            for (const Source &s : mods)
            {
                Result::Share &own = r.shares[static_cast<size_t>(&s - mods.data())];
                if (!s.bytes)
                    continue;
                auto refuse = [&](const std::string &key, const std::string &why) {
                    ++r.misfits, ++own.misfits;
                    ++r.guarded;
                    r.guardNotes.push_back(s.mod + ": '" + key + "' refused: " + why + "; the disc's value stays");
                };
                const Doc md = readDoc(*s.bytes);
                if (!md.bad.empty())
                {
                    refuse(spec.label, md.bad);
                    continue;
                }
                std::vector<Rec> recs;
                std::vector<std::string> notes;
                Parse mp{md, true, &bd, &base, &ctx, recs, notes};
                spec.parse(mp);
                for (const std::string &n : notes)
                {
                    ++r.guarded;
                    r.guardNotes.push_back(s.mod + ": " + n);
                }
                for (Rec &rec : recs)
                {
                    if (!rec.refuse.empty())
                    {
                        refuse(rec.key, rec.refuse);
                        continue;
                    }
                    const auto b = baseAt.find(rec.key);
                    if (b != baseAt.end())
                    {
                        const Rec &br = base[b->second];
                        if (br.value == rec.value)
                            continue; // the disc's value: nothing to apply, nothing to check
                        const bool okCols = spec.colsOk ? spec.colsOk(rec.cols, br.cols) : rec.cols == br.cols;
                        if (!okCols)
                        {
                            refuse(rec.key, "PC format differs: " + std::to_string(rec.cols) + " columns, the PS2 file has " + std::to_string(br.cols));
                            continue;
                        }
                        if (!br.sig.empty() && rec.sig != br.sig)
                        {
                            refuse(rec.key, "PC format differs: the block's lines or columns are not the PS2 file's (" + rec.sig.substr(0, 60) + " against " + br.sig.substr(0, 60) + ")");
                            continue;
                        }
                        if (spec.extra)
                            if (const std::string why = spec.extra(rec, &br); !why.empty())
                            {
                                refuse(rec.key, why);
                                continue;
                            }
                        auto c = changed.find(rec.key);
                        if (c != changed.end() && c->second.rec.value != rec.value)
                        {
                            ++r.conflicts;
                            r.notes.push_back(rec.key + ": changed by " + c->second.mod + " and " + s.mod + ", " + s.mod + " wins");
                        }
                        const std::string k = rec.key;
                        ++own.changed;
                        changed[k] = Win{std::move(rec), s.mod};
                        continue;
                    }
                    if (!spec.allowNew)
                    {
                        refuse(rec.key, "not in the PS2 game's file (the game reads a fixed table; a new entry is not added)");
                        continue;
                    }
                    if (spec.extra)
                        if (const std::string why = spec.extra(rec, nullptr); !why.empty())
                        {
                            refuse(rec.key, why);
                            continue;
                        }
                    if (!added.count(rec.key) && added.size() >= spec.maxNew)
                    {
                        refuse(rec.key, "more than " + std::to_string(spec.maxNew) + " new entries (the PS2 game's table size is not known)");
                        continue;
                    }
                    auto a = added.find(rec.key);
                    if (a == added.end())
                        addedOrder.push_back(rec.key);
                    else if (a->second.rec.value != rec.value)
                    {
                        ++r.conflicts;
                        r.notes.push_back(rec.key + ": added by " + a->second.mod + " and " + s.mod + ", " + s.mod + " wins");
                    }
                    const std::string k = rec.key;
                    ++own.added;
                    added[k] = Win{std::move(rec), s.mod};
                }
            }
            // write: the base with changed records replaced; added ones after the last record
            const char *eol = bd.crlf ? "\r\n" : "\n";
            std::vector<const Rec *> startAt(bd.lines.size(), nullptr);
            size_t lastRecLine = 0;
            for (size_t i = 0; i < base.size(); ++i)
            {
                if (changed.count(base[i].key) && baseAt[base[i].key] == i)
                    startAt[base[i].first] = &base[i];
                lastRecLine = std::max(lastRecLine, base[i].last);
            }
            std::string out;
            auto put = [&](const std::string &t) {
                out += t;
                out += eol;
            };
            auto putAdded = [&] {
                for (const std::string &k : addedOrder)
                {
                    for (const std::string &t : added[k].rec.out)
                        put(t);
                    ++r.added;
                }
            };
            for (size_t i = 0; i < bd.lines.size(); ++i)
            {
                if (const Rec *b = startAt[i])
                {
                    for (const std::string &t : changed[b->key].rec.out)
                        put(t);
                    ++r.changed;
                    i = b->last;
                }
                else
                    put(bd.lines[i]);
                if (!base.empty() && i == lastRecLine)
                    putAdded();
            }
            if (base.empty())
                putAdded();
            if (!bd.endsNl && !out.empty() && !bd.lines.empty())
                out.resize(out.size() - std::string(eol).size());
            r.bytes.assign(out.begin(), out.end());
            return r;
        }
    } // namespace

    bool handles(const std::string &discPath)
    {
        if (sa_env::off("SA_MODS_DATAFILES"))
            return false;
        const std::string p = lower(discPath);
        if (isWholeFile(p))
            return true;
        return specFor(dataLeaf(p)) != nullptr;
    }

    const char *label(const std::string &discPath)
    {
        const std::string p = lower(discPath);
        if (isWholeFile(p))
            return p.find("water") != std::string::npos ? "water" : "decision makers";
        const Spec *s = specFor(dataLeaf(p));
        return s ? s->label : "";
    }

    Result run(const std::string &discPath, const std::vector<uint8_t> &base, const std::vector<Source> &mods, const Context &ctx)
    {
        const std::string p = lower(discPath);
        if (!ctx.guards) // lines as the mods ship them
        {
            Result r;
            r.bytes = base;
            for (const Source &s : mods)
                if (s.bytes)
                    r.bytes = *s.bytes, ++r.changed;
            return r;
        }
        if (isWholeFile(p))
            return runWhole(p, base, mods);
        if (const Spec *s = specFor(dataLeaf(p)))
            return runSpec(*s, base, mods, ctx);
        Result r;
        r.bytes = base;
        return r;
    }
}
