// A release's notes as GitHub shows them: release_notes.h.
#include "screens/release_notes.h"

#include "model/notes_images.h"
#include "model/system.h"
#include "render/draw.h"
#include "render/font.h"
#include "ui/theme.h"
#include "ui/ui.h"
#include "ui/widgets.h"
#include "util/str.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <unordered_map>
#include <vector>

namespace screens::notes
{
    using namespace render;
    using core::Color;
    using core::Rect;
    using ui::px;

    namespace
    {
        namespace img = launcher::notes_images;

        constexpr size_t kMaxChars = 64 * 1024; // more is cut at a line's end

        // ==== the text, parsed =====================================================================================
        enum Style : uint8_t
        {
            kBold = 1,
            kItalic = 2,
            kCode = 4,
            kStrike = 8,
        };

        struct Span
        {
            enum class Kind : uint8_t
            {
                Text,
                Break,
                Image,
            } kind = Kind::Text;
            std::string text; // Text: the words; Image: its alt text
            uint8_t style = 0;
            std::string link; // Text: where it leads
            std::string src;  // Image: the picture's address
            int attrW = 0, attrH = 0; // Image: <img width height> (0: not given)
        };
        using Spans = std::vector<Span>;

        enum class Kind : uint8_t
        {
            Para,
            Heading,
            Item,
            Quote,
            Code,
            Rule,
            Table,
            Summary,
        };

        struct Block
        {
            Kind kind = Kind::Para;
            int level = 0;      // Heading: 1..6; Item: its depth (0 = outermost)
            std::string marker; // Item: "" for a bullet, else "3."
            Spans spans;
            std::string raw;    // the text before the inline parse (lines joined with '\n')
            std::vector<std::string> code;
            std::vector<std::vector<Spans>> rows; // Table: row 0 is the header
            std::vector<int> inside;              // the <details> it sits in, outermost first
            int details = -1;                     // Summary: the <details> it opens
        };

        bool blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
        bool mdWordChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || (static_cast<unsigned char>(c) & 0x80); }
        std::string mdLower(std::string_view s) { return sa_util::lowerAscii(std::string(s)); }

        // "&amp;" at s[i]: the character appended and i moved past it; false when it is no entity (the '&' is text)
        bool entity(std::string_view s, size_t &i, std::string &out)
        {
            const size_t semi = s.find(';', i);
            if (semi == std::string_view::npos || semi - i > 10)
                return false;
            const std::string name(s.substr(i + 1, semi - i - 1));
            // the named ones release notes use; the rest come as numbers (&#8212;)
            const char *named = name == "amp" ? "&" : name == "lt" ? "<" : name == "gt" ? ">" : name == "quot" ? "\""
                              : name == "apos" ? "'" : name == "nbsp" ? " " : name == "middot" ? "\xC2\xB7" : name == "mdash" ? "\xE2\x80\x94"
                              : name == "ndash" ? "\xE2\x80\x93" : name == "hellip" ? "\xE2\x80\xA6" : name == "copy" ? "\xC2\xA9"
                              : name == "rarr" ? "\xE2\x86\x92" : nullptr;
            if (named)
            {
                out += named;
                i = semi + 1;
                return true;
            }
            if (name.size() >= 2 && name[0] == '#')
            {
                const bool hex = name[1] == 'x' || name[1] == 'X';
                const std::string digits = name.substr(hex ? 2 : 1);
                if (digits.empty() || digits.find_first_not_of(hex ? "0123456789abcdefABCDEF" : "0123456789") != std::string::npos)
                    return false;
                uint32_t cp = uint32_t(std::strtoul(digits.c_str(), nullptr, hex ? 16 : 10));
                if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
                    cp = 0xFFFD;
                sa_util::appendUtf8(out, cp);
                i = semi + 1;
                return true;
            }
            return false;
        }

        std::string decodeEntities(std::string_view s)
        {
            std::string out;
            for (size_t i = 0; i < s.size();)
                if (s[i] == '&' && entity(s, i, out))
                    continue;
                else
                    out += s[i++];
            return out;
        }

        // the attributes of an HTML tag's inside ("img src=\"a\" width=10"), names lower case
        std::vector<std::pair<std::string, std::string>> attributes(std::string_view tag)
        {
            std::vector<std::pair<std::string, std::string>> out;
            size_t i = 0;
            while (i < tag.size() && !blank(tag[i]))
                ++i; // the tag's name
            while (i < tag.size())
            {
                while (i < tag.size() && (blank(tag[i]) || tag[i] == '/'))
                    ++i;
                const size_t n0 = i;
                while (i < tag.size() && !blank(tag[i]) && tag[i] != '=' && tag[i] != '/')
                    ++i;
                if (i == n0)
                    break;
                std::string name = mdLower(tag.substr(n0, i - n0)), value;
                while (i < tag.size() && blank(tag[i]))
                    ++i;
                if (i < tag.size() && tag[i] == '=')
                {
                    ++i;
                    while (i < tag.size() && blank(tag[i]))
                        ++i;
                    if (i < tag.size() && (tag[i] == '"' || tag[i] == '\''))
                    {
                        const char q = tag[i++];
                        const size_t end = tag.find(q, i);
                        value = std::string(tag.substr(i, end == std::string_view::npos ? std::string_view::npos : end - i));
                        i = end == std::string_view::npos ? tag.size() : end + 1;
                    }
                    else
                    {
                        const size_t v0 = i;
                        while (i < tag.size() && !blank(tag[i]))
                            ++i;
                        value = std::string(tag.substr(v0, i - v0));
                    }
                }
                out.emplace_back(std::move(name), decodeEntities(value));
            }
            return out;
        }
        std::string attrValue(const std::vector<std::pair<std::string, std::string>> &attrs, const char *name)
        {
            for (const auto &[n, v] : attrs)
                if (n == name)
                    return v;
            return std::string();
        }
        int pixelsAttr(const std::string &v)
        {
            if (v.empty() || v.find('%') != std::string::npos)
                return 0;
            const int n = std::atoi(v.c_str());
            return n > 0 && n < 20000 ? n : 0;
        }

        // [label](url "title") starting at s[i] == '[': the label, the address and the index after ')'
        bool linkAt(std::string_view s, size_t i, std::string &label, std::string &url, size_t &end)
        {
            int depth = 0;
            size_t j = i;
            for (; j < s.size(); ++j)
            {
                if (s[j] == '\\')
                {
                    ++j;
                    continue;
                }
                if (s[j] == '[')
                    ++depth;
                else if (s[j] == ']' && --depth == 0)
                    break;
            }
            if (j >= s.size() || j + 1 >= s.size() || s[j + 1] != '(')
                return false;
            size_t k = j + 2;
            int paren = 1;
            size_t u = k;
            for (; u < s.size(); ++u)
            {
                if (s[u] == '(')
                    ++paren;
                else if (s[u] == ')' && --paren == 0)
                    break;
            }
            if (u >= s.size())
                return false;
            label = std::string(s.substr(i + 1, j - i - 1));
            std::string inside = sa_util::trim(std::string(s.substr(k, u - k)));
            if (!inside.empty() && inside[0] == '<')
            {
                const size_t close = inside.find('>');
                inside = close == std::string::npos ? inside.substr(1) : inside.substr(1, close - 1);
            }
            else
            {
                const size_t sp = inside.find_first_of(" \t");
                if (sp != std::string::npos)
                    inside.resize(sp); // a title after the address
            }
            url = decodeEntities(inside);
            end = u + 1;
            return true;
        }

        void plainInto(const Spans &spans, std::string &out)
        {
            for (const Span &sp : spans)
                if (sp.kind == Span::Kind::Text)
                    out += sp.text;
        }

        // ---- the inline parse ------------------------------------------------------------------------------------
        void parseInline(std::string_view s, Spans &out, uint8_t style, const std::string &link);

        struct InlineParser
        {
            Spans &out;
            uint8_t style;
            std::string link;
            std::string buf;
            std::vector<std::string> linkStack;

            void flush()
            {
                if (buf.empty())
                    return;
                Span sp;
                sp.text = std::move(buf);
                sp.style = style;
                sp.link = link;
                out.push_back(std::move(sp));
                buf.clear();
            }

            // a tag at s[i] == '<': handled (i moved past it) or false (the '<' is text)
            bool tag(std::string_view s, size_t &i)
            {
                if (s.compare(i, 4, "<!--") == 0)
                {
                    const size_t end = s.find("-->", i + 4);
                    i = end == std::string_view::npos ? s.size() : end + 3;
                    return true;
                }
                const size_t close = s.find('>', i);
                if (close == std::string_view::npos)
                    return false;
                const std::string_view inner = s.substr(i + 1, close - i - 1);
                if (inner.rfind("http://", 0) == 0 || inner.rfind("https://", 0) == 0)
                { // an autolink <https://...>
                    if (inner.find_first_of(" \t<") != std::string_view::npos)
                        return false;
                    flush();
                    Span sp;
                    sp.text = std::string(inner);
                    sp.style = style;
                    sp.link = std::string(inner);
                    out.push_back(std::move(sp));
                    i = close + 1;
                    return true;
                }
                const bool closing = !inner.empty() && inner[0] == '/';
                size_t n0 = closing ? 1 : 0, n1 = n0;
                while (n1 < inner.size() && std::isalnum(static_cast<unsigned char>(inner[n1])))
                    ++n1;
                if (n1 == n0 || !std::isalpha(static_cast<unsigned char>(inner[n0])))
                    return false; // "a < b": text
                const std::string name = mdLower(inner.substr(n0, n1 - n0));
                i = close + 1;
                const auto toggle = [&](uint8_t bit) {
                    flush();
                    style = closing ? uint8_t(style & ~bit) : uint8_t(style | bit);
                };
                if (name == "br")
                {
                    flush();
                    Span sp;
                    sp.kind = Span::Kind::Break;
                    out.push_back(std::move(sp));
                }
                else if (name == "img" && !closing)
                {
                    const auto attrs = attributes(inner);
                    flush();
                    Span sp;
                    sp.kind = Span::Kind::Image;
                    sp.src = attrValue(attrs, "src");
                    sp.text = attrValue(attrs, "alt");
                    sp.attrW = pixelsAttr(attrValue(attrs, "width"));
                    sp.attrH = pixelsAttr(attrValue(attrs, "height"));
                    sp.link = link;
                    if (!sp.src.empty())
                        out.push_back(std::move(sp));
                }
                else if (name == "b" || name == "strong")
                    toggle(kBold);
                else if (name == "i" || name == "em")
                    toggle(kItalic);
                else if (name == "code" || name == "kbd" || name == "tt" || name == "samp")
                    toggle(kCode);
                else if (name == "s" || name == "del" || name == "strike")
                    toggle(kStrike);
                else if (name == "a")
                {
                    flush();
                    if (!closing)
                    {
                        linkStack.push_back(link);
                        const std::string href = attrValue(attributes(inner), "href");
                        if (!href.empty())
                            link = href;
                    }
                    else if (!linkStack.empty())
                    {
                        link = linkStack.back();
                        linkStack.pop_back();
                    }
                }
                // anything else (<sub>, <sup>, <p>, <div>, <span>, <picture> ...): the tag goes, its text stays
                return true;
            }

            // a run of '*', '_' or '~' at s[i]: emphasis switched (i moved past it) or false (text)
            bool emphasis(std::string_view s, size_t &i)
            {
                const char c = s[i];
                size_t k = i;
                while (k < s.size() && s[k] == c)
                    ++k;
                const size_t run = k - i;
                const char prev = i > 0 ? s[i - 1] : ' ';
                const char next = k < s.size() ? s[k] : ' ';
                uint8_t bits = 0;
                if (c == '~')
                {
                    if (run != 2)
                        return false;
                    bits = kStrike;
                }
                else
                    bits = run >= 3 ? uint8_t(kBold | kItalic) : run == 2 ? uint8_t(kBold) : uint8_t(kItalic);
                const bool on = (style & bits) == bits;
                const bool canOpen = !blank(next) && (c != '_' || !mdWordChar(prev));
                const bool canClose = !blank(prev) && (c != '_' || !mdWordChar(next));
                const std::string_view mark = s.substr(i, std::min<size_t>(run, 3));
                if (on && canClose)
                {
                    flush();
                    style = uint8_t(style & ~bits);
                }
                else if (!on && canOpen && s.find(mark, k) != std::string_view::npos)
                {
                    flush();
                    style = uint8_t(style | bits);
                }
                else
                    return false;
                i = k;
                return true;
            }

            void run(std::string_view s)
            {
                for (size_t i = 0; i < s.size();)
                {
                    const char c = s[i];
                    if (c == '\\' && i + 1 < s.size() && std::ispunct(static_cast<unsigned char>(s[i + 1])))
                    {
                        buf += s[i + 1];
                        i += 2;
                        continue;
                    }
                    if (c == '\n')
                    {
                        flush();
                        Span sp;
                        sp.kind = Span::Kind::Break; // GitHub keeps a release's line breaks
                        out.push_back(std::move(sp));
                        ++i;
                        continue;
                    }
                    if (c == '`')
                    {
                        size_t k = i;
                        while (k < s.size() && s[k] == '`')
                            ++k;
                        const std::string_view ticks = s.substr(i, k - i);
                        const size_t end = s.find(ticks, k);
                        if (end != std::string_view::npos)
                        {
                            flush();
                            std::string code(s.substr(k, end - k));
                            if (code.size() >= 2 && code.front() == ' ' && code.back() == ' ')
                                code = code.substr(1, code.size() - 2);
                            Span sp;
                            sp.text = std::move(code);
                            sp.style = uint8_t(style | kCode);
                            sp.link = link;
                            out.push_back(std::move(sp));
                            i = end + ticks.size();
                            continue;
                        }
                        buf += std::string(ticks);
                        i = k;
                        continue;
                    }
                    if ((c == '!' && i + 1 < s.size() && s[i + 1] == '[') || c == '[')
                    {
                        const bool picture = c == '!';
                        std::string label, url;
                        size_t end = 0;
                        if (linkAt(s, picture ? i + 1 : i, label, url, end))
                        {
                            flush();
                            if (picture)
                            {
                                Span sp;
                                sp.kind = Span::Kind::Image;
                                Spans alt;
                                parseInline(label, alt, 0, std::string());
                                plainInto(alt, sp.text);
                                sp.src = url;
                                sp.link = link;
                                out.push_back(std::move(sp));
                            }
                            else
                                parseInline(label, out, style, url);
                            i = end;
                            continue;
                        }
                    }
                    if (c == '<' && tag(s, i))
                        continue;
                    if (c == '&' && entity(s, i, buf))
                        continue;
                    if ((c == '*' || c == '_' || c == '~') && emphasis(s, i))
                        continue;
                    if (c == 'h' && link.empty() && (s.compare(i, 8, "https://") == 0 || s.compare(i, 7, "http://") == 0) &&
                        (i == 0 || !mdWordChar(s[i - 1])))
                    { // a bare address (GitHub links it)
                        size_t k = i;
                        while (k < s.size() && !blank(s[k]) && s[k] != '<')
                            ++k;
                        while (k > i && std::string_view(".,;:!?)'\"*_").find(s[k - 1]) != std::string_view::npos)
                            --k;
                        flush();
                        Span sp;
                        sp.text = std::string(s.substr(i, k - i));
                        sp.style = style;
                        sp.link = sp.text;
                        out.push_back(std::move(sp));
                        i = k;
                        continue;
                    }
                    buf += c;
                    ++i;
                }
                flush();
            }
        };

        void parseInline(std::string_view s, Spans &out, uint8_t style, const std::string &link)
        {
            InlineParser p{out, style, link, {}, {}};
            p.run(s);
        }

        // ---- the blocks ------------------------------------------------------------------------------------------
        // <details>, </details> and <summary>...</summary> taken out of a line: markers "\x01D", "\x01E", "\x01S<text>"
        std::vector<std::string> splitDetails(const std::string &line)
        {
            std::vector<std::string> out;
            const std::string low = mdLower(line);
            size_t at = 0;
            std::string text;
            while (at < line.size())
            {
                const size_t d = low.find("<details", at), e = low.find("</details>", at), s = low.find("<summary", at);
                const size_t first = std::min({d, e, s});
                if (first == std::string::npos)
                    break;
                text += line.substr(at, first - at);
                if (!sa_util::trim(text).empty())
                    out.push_back(text);
                text.clear();
                if (first == e)
                {
                    out.push_back("\x01" "E");
                    at = e + 10;
                }
                else if (first == d)
                {
                    const size_t close = line.find('>', d);
                    out.push_back("\x01" "D");
                    at = close == std::string::npos ? line.size() : close + 1;
                }
                else
                {
                    const size_t open = line.find('>', s);
                    const size_t start = open == std::string::npos ? line.size() : open + 1;
                    const size_t end = low.find("</summary>", start);
                    out.push_back("\x01S" + line.substr(start, end == std::string::npos ? std::string::npos : end - start));
                    at = end == std::string::npos ? line.size() : end + 10;
                }
            }
            text += line.substr(std::min(at, line.size()));
            if (!sa_util::trim(text).empty() || out.empty())
                out.push_back(text);
            return out;
        }

        int indentOf(const std::string &line)
        {
            int n = 0;
            for (char c : line)
            {
                if (c == ' ')
                    ++n;
                else if (c == '\t')
                    n += 4;
                else
                    break;
            }
            return n;
        }

        // "- x", "* x", "+ x", "3. x", "3) x": the marker and the text
        bool listItem(const std::string &line, std::string &marker, std::string &text)
        {
            size_t i = 0;
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
                ++i;
            if (i < line.size() && (line[i] == '-' || line[i] == '*' || line[i] == '+'))
            {
                if (i + 1 < line.size() && line[i + 1] != ' ' && line[i + 1] != '\t')
                    return false;
                marker.clear();
                text = sa_util::trim(line.substr(std::min(line.size(), i + 1)));
                return true;
            }
            size_t d = i;
            while (d < line.size() && std::isdigit(static_cast<unsigned char>(line[d])) && d - i < 9)
                ++d;
            if (d == i || d >= line.size() || (line[d] != '.' && line[d] != ')') || (d + 1 < line.size() && line[d + 1] != ' '))
                return false;
            marker = line.substr(i, d - i) + ".";
            text = sa_util::trim(line.substr(d + 1));
            return true;
        }

        bool isRule(const std::string &t)
        {
            if (t.size() < 3)
                return false;
            const char c = t[0];
            if (c != '-' && c != '*' && c != '_')
                return false;
            int n = 0;
            for (char x : t)
            {
                if (x == c)
                    ++n;
                else if (x != ' ')
                    return false;
            }
            return n >= 3;
        }

        std::vector<std::string> tableCells(const std::string &line)
        {
            std::string t = sa_util::trim(line);
            if (!t.empty() && t.front() == '|')
                t.erase(0, 1);
            if (!t.empty() && t.back() == '|' && (t.size() < 2 || t[t.size() - 2] != '\\'))
                t.pop_back();
            std::vector<std::string> cells;
            std::string cur;
            bool code = false;
            for (size_t i = 0; i < t.size(); ++i)
            {
                if (t[i] == '\\' && i + 1 < t.size() && t[i + 1] == '|')
                {
                    cur += '|';
                    ++i;
                    continue;
                }
                if (t[i] == '`')
                    code = !code;
                if (t[i] == '|' && !code)
                {
                    cells.push_back(sa_util::trim(cur));
                    cur.clear();
                    continue;
                }
                cur += t[i];
            }
            cells.push_back(sa_util::trim(cur));
            return cells;
        }

        bool isTableRule(const std::string &line)
        {
            const std::string t = sa_util::trim(line);
            return t.find('-') != std::string::npos && t.find('|') != std::string::npos && t.find_first_not_of("|-: \t") == std::string::npos;
        }

        bool hasContent(const Spans &spans)
        {
            for (const Span &sp : spans)
                if (sp.kind == Span::Kind::Image || (sp.kind == Span::Kind::Text && !sa_util::trim(sp.text).empty()))
                    return true;
            return false;
        }

        std::vector<Block> parseBlocks(const std::string &md, int &detailsCount)
        {
            // lines, with HTML comments and the <details> markers taken out
            std::string text;
            text.reserve(md.size());
            for (size_t i = 0; i < md.size(); ++i)
            {
                if (md.compare(i, 4, "<!--") == 0)
                {
                    const size_t end = md.find("-->", i + 4);
                    i = end == std::string::npos ? md.size() : end + 2;
                    continue;
                }
                if (md[i] != '\r')
                    text += md[i];
            }
            std::vector<std::string> lines;
            {
                size_t at = 0;
                bool fence = false;
                while (at <= text.size())
                {
                    const size_t nl = text.find('\n', at);
                    const std::string line = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
                    if (sa_util::trim(line).rfind("```", 0) == 0 || sa_util::trim(line).rfind("~~~", 0) == 0)
                        fence = !fence, lines.push_back(line);
                    else if (fence)
                        lines.push_back(line);
                    else
                        for (std::string &piece : splitDetails(line))
                            lines.push_back(std::move(piece));
                    if (nl == std::string::npos)
                        break;
                    at = nl + 1;
                }
            }

            std::vector<Block> blocks;
            std::vector<int> details; // open <details>, outermost first
            std::vector<int> listIndents;
            int open = -1; // the paragraph, item or quote that a following line continues
            detailsCount = 0;
            const auto add = [&](Block b) {
                b.inside = details;
                blocks.push_back(std::move(b));
                return int(blocks.size()) - 1;
            };
            for (size_t i = 0; i < lines.size(); ++i)
            {
                const std::string &line = lines[i];
                const std::string t = sa_util::trim(line);
                if (!line.empty() && line[0] == '\x01')
                {
                    open = -1;
                    listIndents.clear();
                    if (line[1] == 'D')
                        details.push_back(detailsCount++);
                    else if (line[1] == 'E')
                    {
                        if (!details.empty())
                            details.pop_back();
                    }
                    else if (!details.empty())
                    {
                        Block b;
                        b.kind = Kind::Summary;
                        b.raw = sa_util::trim(line.substr(2));
                        b.details = details.back();
                        std::vector<int> outer(details.begin(), details.end() - 1);
                        b.inside = outer;
                        blocks.push_back(std::move(b));
                    }
                    continue;
                }
                if (t.empty())
                {
                    open = -1;
                    continue;
                }
                if (t.rfind("```", 0) == 0 || t.rfind("~~~", 0) == 0)
                {
                    Block b;
                    b.kind = Kind::Code;
                    const std::string fence = t.substr(0, 3);
                    for (++i; i < lines.size() && sa_util::trim(lines[i]).rfind(fence, 0) != 0; ++i)
                        b.code.push_back(lines[i]);
                    add(std::move(b));
                    open = -1;
                    continue;
                }
                if (indentOf(line) < 4 && t[0] == '#')
                {
                    size_t n = 0;
                    while (n < t.size() && t[n] == '#')
                        ++n;
                    if (n <= 6 && (n == t.size() || t[n] == ' '))
                    {
                        Block b;
                        b.kind = Kind::Heading;
                        b.level = int(n);
                        std::string h = sa_util::trim(t.substr(n));
                        while (!h.empty() && h.back() == '#')
                            h.pop_back(); // closing hashes
                        b.raw = sa_util::trim(h);
                        add(std::move(b));
                        open = -1;
                        listIndents.clear();
                        continue;
                    }
                }
                if (isRule(t))
                {
                    Block b;
                    b.kind = Kind::Rule;
                    add(std::move(b));
                    open = -1;
                    listIndents.clear();
                    continue;
                }
                if (t.find('|') != std::string::npos && i + 1 < lines.size() && isTableRule(lines[i + 1]))
                {
                    Block b;
                    b.kind = Kind::Table;
                    std::vector<std::string> head = tableCells(line);
                    std::vector<Spans> row;
                    for (const std::string &c : head)
                    {
                        Spans sp;
                        parseInline(c, sp, kBold, std::string());
                        row.push_back(std::move(sp));
                    }
                    b.rows.push_back(std::move(row));
                    for (i += 2; i < lines.size() && !sa_util::trim(lines[i]).empty() && lines[i].find('|') != std::string::npos && lines[i][0] != '\x01'; ++i)
                    {
                        std::vector<Spans> r;
                        for (const std::string &c : tableCells(lines[i]))
                        {
                            Spans sp;
                            parseInline(c, sp, 0, std::string());
                            r.push_back(std::move(sp));
                        }
                        b.rows.push_back(std::move(r));
                    }
                    --i;
                    add(std::move(b));
                    open = -1;
                    listIndents.clear();
                    continue;
                }
                std::string marker, itemText;
                if (listItem(line, marker, itemText))
                {
                    const int indent = indentOf(line);
                    while (!listIndents.empty() && listIndents.back() >= indent)
                        listIndents.pop_back();
                    listIndents.push_back(indent);
                    Block b;
                    b.kind = Kind::Item;
                    b.level = std::min(int(listIndents.size()) - 1, 6);
                    b.marker = marker;
                    b.raw = itemText;
                    open = add(std::move(b));
                    continue;
                }
                if (t[0] == '>')
                {
                    std::string q = t;
                    while (!q.empty() && q[0] == '>')
                        q = sa_util::trim(q.substr(1));
                    if (open >= 0 && blocks[size_t(open)].kind == Kind::Quote)
                        blocks[size_t(open)].raw += "\n" + q;
                    else
                    {
                        Block b;
                        b.kind = Kind::Quote;
                        b.raw = q;
                        open = add(std::move(b));
                    }
                    listIndents.clear();
                    continue;
                }
                // a paragraph's line, or the next line of the one above (an item's indented line goes on with the item)
                if (open >= 0 && blocks[size_t(open)].kind != Kind::Quote)
                {
                    blocks[size_t(open)].raw += "\n" + t;
                    continue;
                }
                Block b;
                b.kind = Kind::Para;
                b.raw = t;
                open = add(std::move(b));
                listIndents.clear();
            }
            for (Block &b : blocks)
                if (b.kind != Kind::Table && b.kind != Kind::Code && b.kind != Kind::Rule)
                    parseInline(b.raw, b.spans, b.kind == Kind::Summary ? kBold : 0, std::string());
            // a line that held only tags (<p align="center">, </div>) leaves nothing to show: no empty gap for it
            blocks.erase(std::remove_if(blocks.begin(), blocks.end(), [](const Block &b) { return (b.kind == Kind::Para || b.kind == Kind::Quote) && !hasContent(b.spans); }),
                         blocks.end());
            return blocks;
        }

        // ==== the layout ==========================================================================================
        enum class Ink : uint8_t
        {
            Text,
            Dim,
            Faint,
            Link,
        };
        enum class Fill : uint8_t
        {
            Code,     // behind inline code and code blocks
            Hair,     // a rule, a heading's underline, a table's lines
            Head,     // a table's header row
            Quote,    // the bar beside a quote
        };

        struct Item
        {
            enum class K : uint8_t
            {
                Text,
                Fill,
                Bullet, // r: the dot's box; size > 0: hollow
                Image,
                Toggle, // a <summary>'s arrow and its press area
            } k = K::Text;
            Rect r;               // Text: the word's box on its line
            Font font = kFontBody;
            float size = 0, baseline = 0;
            Ink ink = Ink::Text;
            Fill fill = Fill::Hair;
            uint8_t style = 0;
            int link = -1, image = -1, details = -1;
            std::string text;
        };

        struct ImageRef
        {
            std::string src, alt;
            img::State assumed = img::State::Loading;
        };

        struct Layout
        {
            float width = -1, scale = 0, body = 0;
            uint32_t generation = 0;
            float height = 0;
            std::vector<Item> items;
            std::vector<std::string> links;
            std::vector<ImageRef> images;
        };

        struct View
        {
            size_t hash = 0;
            std::vector<Block> blocks;
            std::vector<bool> open; // per <details>
            uint32_t generation = 1; // bumped when something changes the layout (a picture arrived, a <details> opened)
            Layout layout;
        };
        std::unordered_map<ui::Id, View> g_views;

        // the pictures as RGB over the panel's colour, for render::image (made once per picture and colour)
        struct Rgb
        {
            uint64_t id = 0;
            Color bg = 0;
            std::vector<uint8_t> rgb;
        };
        std::unordered_map<uint64_t, Rgb> g_rgb;

        const Rgb &rgbFor(const img::Picture &p, Color bg)
        {
            Rgb &r = g_rgb[p.serial];
            if (r.id && r.bg == bg)
                return r;
            r.bg = bg;
            r.id = (uint64_t(3) << 60) | (p.serial << 24) | (uint64_t(bg) & 0xFFFFFF);
            const int br = int(bg & 0xFF), bgc = int((bg >> 8) & 0xFF), bb = int((bg >> 16) & 0xFF); // 0xAABBGGRR
            const size_t n = size_t(p.w) * size_t(p.h);
            r.rgb.resize(n * 3);
            for (size_t i = 0; i < n; ++i)
            {
                const int a = p.rgba[i * 4 + 3];
                r.rgb[i * 3 + 0] = uint8_t((p.rgba[i * 4 + 0] * a + br * (255 - a)) / 255);
                r.rgb[i * 3 + 1] = uint8_t((p.rgba[i * 4 + 1] * a + bgc * (255 - a)) / 255);
                r.rgb[i * 3 + 2] = uint8_t((p.rgba[i * 4 + 2] * a + bb * (255 - a)) / 255);
            }
            return r;
        }

        // words and pictures flowed into lines from (x0, y), w wide
        struct Flow
        {
            Layout &L;
            float x0, w, y;
            float size;  // the text's size in pixels
            Font base;   // kFontBody, or kFontSemibold for headings
            Ink ink;
            float step, ascentOff;
            float pen;
            bool lineUsed = false;

            Flow(Layout &l, float x, float width, float top, float sz, Font font, Ink colour)
                : L(l), x0(x), w(std::max(width, px(20))), y(top), size(sz), base(font), ink(colour), pen(x)
            {
                step = std::ceil(size * 1.45f);
                const FontMetrics m = metrics(base, size);
                ascentOff = std::floor((step + m.ascent - m.descent) * 0.5f);
            }

            void newline()
            {
                y += step;
                pen = x0;
                lineUsed = false;
            }

            int linkIndex(const std::string &url)
            {
                if (url.empty())
                    return -1;
                for (size_t i = 0; i < L.links.size(); ++i)
                    if (L.links[i] == url)
                        return int(i);
                L.links.push_back(url);
                return int(L.links.size()) - 1;
            }

            // one piece of text that fits on the current line at pen
            void place(const std::string &piece, float width, Font font, float sz, uint8_t style, int link)
            {
                const Ink colour = link >= 0 ? Ink::Link : ink;
                const float baseline = y + ascentOff;
                // the same look right after the last piece on this line: one item
                if (!L.items.empty())
                {
                    Item &last = L.items.back();
                    if (last.k == Item::K::Text && last.font == font && last.size == sz && last.style == style && last.link == link &&
                        last.ink == colour && last.baseline == baseline && std::fabs(last.r.right() - pen) < 0.5f)
                    {
                        last.text += piece;
                        last.r.w += width;
                        if ((style & kCode) && L.items.size() >= 2 && L.items[L.items.size() - 2].k == Item::K::Fill)
                            L.items[L.items.size() - 2].r.w += width;
                        pen += width;
                        lineUsed = true;
                        return;
                    }
                }
                if (style & kCode)
                {
                    Item f;
                    f.k = Item::K::Fill;
                    f.fill = Fill::Code;
                    f.r = {pen - px(2), y + (step - sz * 1.5f) * 0.5f, width + px(4), sz * 1.5f};
                    L.items.push_back(f);
                }
                Item it;
                it.k = Item::K::Text;
                it.r = {pen, y, width, step};
                it.font = font;
                it.size = sz;
                it.baseline = baseline;
                it.ink = colour;
                it.style = style;
                it.link = link;
                it.text = piece;
                L.items.push_back(std::move(it));
                pen += width;
                lineUsed = true;
            }

            void word(std::string_view wordText, std::string_view spaces, Font font, float sz, uint8_t style, int link)
            {
                float ww = measure(font, sz, wordText);
                if (pen > x0 && pen + ww > x0 + w)
                    newline();
                if (ww > w)
                { // longer than a line (an address, a checksum): cut where it has to be
                    size_t at = 0;
                    while (at < wordText.size())
                    {
                        size_t end = at, fit = at;
                        while (end < wordText.size())
                        {
                            size_t next = end;
                            nextCodepoint(wordText, next);
                            if (pen + measure(font, sz, wordText.substr(at, next - at)) > x0 + w && fit > at)
                                break;
                            fit = end = next;
                        }
                        const std::string piece(wordText.substr(at, fit - at));
                        place(piece, measure(font, sz, piece), font, sz, style, link);
                        at = fit;
                        if (at < wordText.size())
                            newline();
                    }
                }
                else if (!wordText.empty())
                    place(std::string(wordText), ww, font, sz, style, link);
                if (!spaces.empty() && pen > x0)
                {
                    const float sw = measure(font, sz, " ");
                    if (pen + sw <= x0 + w)
                        place(" ", sw, font, sz, style, link);
                }
            }

            void picture(const Span &sp)
            {
                if (lineUsed)
                    newline();
                ImageRef ref;
                ref.src = sp.src;
                ref.alt = sp.text;
                const img::Picture *p = img::allowedUrl(sp.src) ? img::peek(sp.src) : nullptr;
                ref.assumed = !img::allowedUrl(sp.src) ? img::State::Failed : p ? p->state.load(std::memory_order_acquire) : img::State::Loading;
                Item it;
                it.k = Item::K::Image;
                it.image = int(L.images.size());
                it.link = linkIndex(sp.link);
                it.text = sp.text;
                if (ref.assumed == img::State::Failed)
                { // one calm line: a picture sign and the alt text
                    const float tw = sp.text.empty() ? 0.0f : measure(kFontBody, size * 0.92f, sp.text) + px(10);
                    it.r = {x0, y, std::min(w, px(44) + tw), std::ceil(size * 2.3f)};
                }
                else
                {
                    float dw = sp.attrW > 0 ? std::min(w, px(float(sp.attrW))) : w;
                    float aspect = 0.5625f;
                    if (sp.attrW > 0 && sp.attrH > 0)
                        aspect = float(sp.attrH) / float(sp.attrW);
                    else if (ref.assumed == img::State::Ready && p && p->w > 0)
                    {
                        aspect = float(p->h) / float(p->w);
                        if (sp.attrW <= 0)
                            dw = std::min(w, px(float(p->w)));
                    }
                    it.r = {x0, y + px(2), std::floor(dw), std::floor(dw * aspect)};
                }
                L.images.push_back(std::move(ref));
                y = it.r.bottom() + px(8);
                L.items.push_back(std::move(it));
                pen = x0;
                lineUsed = false;
            }

            void spans(const Spans &list)
            {
                for (const Span &sp : list)
                {
                    if (sp.kind == Span::Kind::Break)
                    {
                        newline();
                        continue;
                    }
                    if (sp.kind == Span::Kind::Image)
                    {
                        picture(sp);
                        continue;
                    }
                    const bool code = sp.style & kCode;
                    const Font font = code ? kFontMono : (sp.style & kBold) ? kFontSemibold : base;
                    const float sz = code ? std::round(size * 0.9f) : size;
                    const int link = linkIndex(sp.link);
                    std::string_view t = sp.text;
                    size_t i = 0;
                    if (!lineUsed)
                        while (i < t.size() && t[i] == ' ')
                            ++i;
                    else if (i < t.size() && t[i] == ' ')
                    { // a space between this span and the one before
                        while (i < t.size() && t[i] == ' ')
                            ++i;
                        word("", " ", font, sz, sp.style, link);
                    }
                    while (i < t.size())
                    {
                        size_t e = i;
                        while (e < t.size() && t[e] != ' ')
                            ++e;
                        size_t s2 = e;
                        while (s2 < t.size() && t[s2] == ' ')
                            ++s2;
                        word(t.substr(i, e - i), t.substr(e, s2 - e), font, sz, sp.style, link);
                        i = s2;
                    }
                }
            }

            // the bottom of what was placed (a line in use counts whole)
            float end() const { return lineUsed ? y + step : y; }
        };

        bool hidden(const Block &b, const std::vector<bool> &open)
        {
            for (int d : b.inside)
                if (d < 0 || size_t(d) >= open.size() || !open[size_t(d)])
                    return true;
            return false;
        }

        void layoutGrid(Layout &L, const Block &b, float x0, float w, float &y, float body)
        {
            size_t cols = 0;
            for (const auto &row : b.rows)
                cols = std::max(cols, row.size());
            if (cols == 0)
                return;
            const float padX = px(8), padY = px(5);
            const float size = body * 0.95f;
            // each column's natural width (its longest cell on one line) and its longest word
            std::vector<float> natural(cols, 0.0f), longest(cols, 0.0f);
            for (size_t r = 0; r < b.rows.size(); ++r)
                for (size_t c = 0; c < b.rows[r].size(); ++c)
                {
                    float line = 0;
                    for (const Span &sp : b.rows[r][c])
                    {
                        if (sp.kind != Span::Kind::Text)
                            continue;
                        const Font f = (sp.style & kCode) ? kFontMono : (sp.style & kBold) ? kFontSemibold : kFontBody;
                        line += measure(f, size, sp.text);
                        size_t i = 0;
                        while (i < sp.text.size())
                        {
                            const size_t e = std::min(sp.text.find(' ', i), sp.text.size());
                            longest[c] = std::max(longest[c], measure(f, size, std::string_view(sp.text).substr(i, e - i)));
                            i = e + 1;
                        }
                    }
                    natural[c] = std::max(natural[c], line + padX * 2 + px(2));
                }
            std::vector<float> widths(cols);
            float total = 0;
            for (size_t c = 0; c < cols; ++c)
                total += natural[c];
            if (total <= w)
                widths = natural;
            else
            {
                std::vector<float> least(cols);
                float sumLeast = 0, spare = 0;
                for (size_t c = 0; c < cols; ++c)
                {
                    least[c] = std::min(natural[c], std::min(longest[c] + padX * 2 + px(2), w * 0.45f));
                    sumLeast += least[c];
                    spare += natural[c] - least[c];
                }
                for (size_t c = 0; c < cols; ++c)
                    widths[c] = sumLeast >= w ? least[c] * w / sumLeast
                                              : least[c] + (spare > 0 ? (natural[c] - least[c]) * (w - sumLeast) / spare : 0.0f);
            }
            float tableW = 0;
            for (float cw : widths)
                tableW += std::floor(cw);
            const float top = y;
            for (size_t r = 0; r < b.rows.size(); ++r)
            {
                const size_t first = L.items.size();
                float bottom = y + padY;
                float cx = x0;
                for (size_t c = 0; c < cols; ++c)
                {
                    const float cw = std::floor(widths[c]);
                    if (c < b.rows[r].size())
                    {
                        Flow f(L, cx + padX, cw - padX * 2, y + padY, size, kFontBody, Ink::Text);
                        f.spans(b.rows[r][c]);
                        bottom = std::max(bottom, f.end());
                    }
                    cx += cw;
                }
                const float rowH = std::ceil(bottom + padY - y);
                std::vector<Item> under;
                Item fill;
                fill.k = Item::K::Fill;
                if (r == 0)
                {
                    fill.fill = Fill::Head;
                    fill.r = {x0, y, tableW, rowH};
                    under.push_back(fill);
                }
                fill.fill = Fill::Hair;
                fill.r = {x0, y + rowH - ui::hairline(), tableW, ui::hairline()};
                under.push_back(fill);
                L.items.insert(L.items.begin() + std::ptrdiff_t(first), under.begin(), under.end());
                y += rowH;
            }
            // the frame and the lines between the columns
            Item line;
            line.k = Item::K::Fill;
            line.fill = Fill::Hair;
            float cx = x0;
            for (size_t c = 0; c <= cols; ++c)
            {
                line.r = {std::min(cx, x0 + tableW - ui::hairline()), top, ui::hairline(), y - top};
                L.items.push_back(line);
                if (c < cols)
                    cx += std::floor(widths[c]);
            }
            line.r = {x0, top, tableW, ui::hairline()};
            L.items.push_back(line);
        }

        void layoutView(View &v, float x0, float w, float bodySize)
        {
            Layout &L = v.layout;
            L = Layout();
            L.width = w;
            L.scale = ui::state.scale;
            L.body = bodySize;
            L.generation = v.generation;
            const float body = px(bodySize);
            const float gap = std::round(body * 0.75f);
            float y = 0;
            bool first = true;
            for (size_t bi = 0; bi < v.blocks.size(); ++bi)
            {
                const Block &b = v.blocks[bi];
                if (hidden(b, v.open))
                    continue;
                switch (b.kind)
                {
                case Kind::Heading:
                {
                    static const float sizes[7] = {0, 1.5f, 1.3f, 1.12f, 1.0f, 0.95f, 0.9f};
                    const float size = std::round(body * sizes[std::clamp(b.level, 1, 6)]);
                    if (!first)
                        y += std::round(body * 0.7f);
                    Flow f(L, x0, w, y, size, kFontSemibold, Ink::Text);
                    f.spans(b.spans);
                    y = f.end();
                    if (b.level <= 2)
                    {
                        Item hair;
                        hair.k = Item::K::Fill;
                        hair.fill = Fill::Hair;
                        hair.r = {x0, y + px(2), w, ui::hairline()};
                        L.items.push_back(hair);
                        y += px(8);
                    }
                    y += std::round(body * 0.4f);
                    break;
                }
                case Kind::Para:
                {
                    Flow f(L, x0, w, y, body, kFontBody, Ink::Text);
                    f.spans(b.spans);
                    y = f.end() + gap;
                    break;
                }
                case Kind::Item:
                {
                    const float indent = px(20) * float(b.level);
                    const float markW = b.marker.empty() ? px(18) : std::max(px(18), measure(kFontBody, body, b.marker) + px(6));
                    Flow f(L, x0 + indent + markW, w - indent - markW, y, body, kFontBody, Ink::Text);
                    if (b.marker.empty())
                    {
                        Item dot;
                        dot.k = Item::K::Bullet;
                        const float d = std::max(px(5), std::round(body * 0.36f));
                        dot.r = {x0 + indent + px(4), y + std::round((f.step - d) * 0.5f), d, d};
                        dot.size = (b.level % 2) ? 1.0f : 0.0f; // hollow for every second depth
                        L.items.push_back(dot);
                    }
                    else
                    {
                        Item num;
                        num.k = Item::K::Text;
                        num.text = b.marker;
                        num.size = body;
                        num.ink = Ink::Dim;
                        const float nw = measure(kFontBody, body, b.marker);
                        num.r = {x0 + indent + markW - px(6) - nw, y, nw, f.step};
                        num.baseline = y + f.ascentOff;
                        L.items.push_back(num);
                    }
                    f.spans(b.spans);
                    y = f.end() + px(3);
                    const Block *next = nullptr;
                    for (size_t n = bi + 1; n < v.blocks.size() && !next; ++n)
                        if (!hidden(v.blocks[n], v.open))
                            next = &v.blocks[n];
                    if (!next || next->kind != Kind::Item)
                        y += gap - px(3);
                    break;
                }
                case Kind::Quote:
                {
                    Flow f(L, x0 + px(14), w - px(14), y, body, kFontBody, Ink::Dim);
                    f.spans(b.spans);
                    Item bar;
                    bar.k = Item::K::Fill;
                    bar.fill = Fill::Quote;
                    bar.r = {x0, y, px(3), f.end() - y};
                    L.items.push_back(bar);
                    y = f.end() + gap;
                    break;
                }
                case Kind::Code:
                {
                    const float size = std::round(body * 0.86f);
                    const float pad = px(10);
                    const float step = std::ceil(size * 1.45f);
                    const FontMetrics m = metrics(kFontMono, size);
                    const float off = std::floor((step + m.ascent - m.descent) * 0.5f);
                    const size_t bg = L.items.size();
                    Item box;
                    box.k = Item::K::Fill;
                    box.fill = Fill::Code;
                    L.items.push_back(box);
                    float ly = y + pad;
                    const float inner = w - pad * 2;
                    for (const std::string &raw : b.code)
                    {
                        std::string_view rest = raw;
                        do
                        { // a line too long for the box goes on under it
                            size_t end = 0, fit = 0;
                            while (end < rest.size())
                            {
                                size_t next = end;
                                nextCodepoint(rest, next);
                                if (measure(kFontMono, size, rest.substr(0, next)) > inner && fit > 0)
                                    break;
                                fit = end = next;
                            }
                            Item t;
                            t.k = Item::K::Text;
                            t.font = kFontMono;
                            t.size = size;
                            t.text = std::string(rest.substr(0, fit));
                            t.r = {x0 + pad, ly, inner, step};
                            t.baseline = ly + off;
                            if (!t.text.empty())
                                L.items.push_back(std::move(t));
                            ly += step;
                            rest = rest.substr(fit);
                        } while (!rest.empty());
                    }
                    L.items[bg].r = {x0, y, w, ly + pad - y};
                    y = ly + pad + gap;
                    break;
                }
                case Kind::Rule:
                {
                    Item hair;
                    hair.k = Item::K::Fill;
                    hair.fill = Fill::Hair;
                    hair.r = {x0, y + px(6), w, std::max(ui::hairline(), px(2))};
                    L.items.push_back(hair);
                    y += px(14) + gap * 0.5f;
                    break;
                }
                case Kind::Table:
                    layoutGrid(L, b, x0, w, y, body);
                    y += gap;
                    break;
                case Kind::Summary:
                {
                    const bool isOpen = b.details >= 0 && size_t(b.details) < v.open.size() && v.open[size_t(b.details)];
                    Flow f(L, x0 + px(22), w - px(22), y + px(4), body, kFontSemibold, Ink::Text);
                    Item arrow;
                    arrow.k = Item::K::Toggle;
                    arrow.details = b.details;
                    arrow.size = isOpen ? 1.0f : 0.0f;
                    const size_t at = L.items.size();
                    L.items.push_back(arrow);
                    f.spans(b.spans);
                    L.items[at].r = {x0 - px(4), y, w + px(8), f.end() + px(4) - y};
                    y = f.end() + px(4) + (isOpen ? std::round(gap * 0.6f) : gap);
                    break;
                }
                }
                first = false;
            }
            L.height = std::max(0.0f, y - gap);
        }

        Color inkColour(Ink ink, bool hot)
        {
            switch (ink)
            {
            case Ink::Text: return theme::kText;
            case Ink::Dim: return theme::kDim;
            case Ink::Faint: return theme::kFaint;
            case Ink::Link: return hot ? theme::kPinkHi : theme::kPink;
            }
            return theme::kText;
        }

        Color fillColour(Fill f)
        {
            switch (f)
            {
            case Fill::Code: return theme::ink(0.07f);
            case Fill::Hair: return theme::ink(0.12f);
            case Fill::Head: return theme::ink(0.05f);
            case Fill::Quote: return theme::ink(0.18f);
            }
            return theme::ink(0.1f);
        }

        bool linkOpens(const std::string &url) { return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0; }
    }

    float releaseNotes(std::string_view idLabel, const std::string &markdownIn, Rect r, float bodySize)
    {
        const ui::Id vid = ui::id(idLabel);
        View &v = g_views[vid];
        const size_t hash = std::hash<std::string>()(markdownIn);
        if (v.hash != hash || v.blocks.empty())
        {
            std::string md = markdownIn;
            if (md.size() > kMaxChars)
            {
                const size_t cut = md.rfind('\n', kMaxChars);
                md.resize(cut == std::string::npos ? kMaxChars : cut);
            }
            int detailsCount = 0;
            v.blocks = parseBlocks(md, detailsCount);
            v.open.assign(size_t(detailsCount), false);
            v.hash = hash;
            ++v.generation;
        }
        Layout &L = v.layout;
        if (L.width != r.w || L.scale != ui::state.scale || L.body != bodySize || L.generation != v.generation)
            layoutView(v, 0, r.w, bodySize);

        // drawn at (r.x, r.y); only what is near the visible part
        const Rect clip = render::currentClip();
        const float near = std::max(px(400), clip.h);
        bool changed = false;
        ui::pushId(idLabel);
        for (size_t i = 0; i < L.items.size(); ++i)
        {
            const Item &it = L.items[i];
            const Rect box{r.x + it.r.x, r.y + it.r.y, it.r.w, it.r.h};
            const bool inView = box.bottom() >= clip.y && box.y <= clip.bottom();
            if (it.k == Item::K::Image)
            { // pictures are asked for a little before they come into view
                if (box.bottom() < clip.y - near || box.y > clip.bottom() + near)
                    continue;
                const ImageRef &ref = L.images[size_t(it.image)];
                const img::Picture &p = img::notePicture(ref.src);
                const img::State st = p.state.load(std::memory_order_acquire);
                if (st != ref.assumed)
                    changed = true; // its size or its look changes: laid out again next frame
                if (!inView)
                    continue;
                const ui::Interaction in = ui::interact(ui::id("#pic", int(i)), box, false);
                const std::string target = it.link >= 0 ? L.links[size_t(it.link)] : ref.src;
                if (in.hovered && linkOpens(target))
                    ui::setCursor(platform::Cursor::Hand);
                if (in.clicked && linkOpens(target))
                    launcher::openUrl(target);
                bool drawn = false;
                if (st == img::State::Ready && ref.assumed == img::State::Ready)
                {
                    const Rgb &rgb = rgbFor(p, theme::kSurface);
                    drawn = render::image(box, rgb.id, p.w, p.h, rgb.rgb.data(), 1.0f, px(6));
                    if (!drawn)
                        ui::keepAnimating(); // the atlas was full: it is cleared and the picture placed next frame
                }
                if (drawn)
                    continue;
                rect(box, theme::ink(st == img::State::Failed ? 0.04f : 0.06f), px(6));
                if (ref.assumed == img::State::Failed)
                {
                    drawIcon(kFontIcons, px(16), box.x + px(20), box.cy(), theme::kFaint, theme::icon::kImage);
                    if (!it.text.empty())
                        ui::label(kFontBody, px(bodySize * 0.92f), {box.x + px(38), box.y, box.w - px(44), box.h}, theme::kFaint, it.text);
                }
                else
                {
                    drawIcon(kFontIcons, px(22), box.cx(), box.cy(), theme::ink(0.25f), theme::icon::kImage);
                    ui::wakeAt(ui::state.wall + 0.25); // look again soon: the download is on its way
                }
                continue;
            }
            if (!inView)
                continue;
            switch (it.k)
            {
            case Item::K::Text:
            {
                bool hot = false;
                if (it.link >= 0)
                {
                    const std::string &url = L.links[size_t(it.link)];
                    const ui::Interaction in = ui::interact(ui::id("#link", int(i)), box, false);
                    hot = in.hovered || in.held;
                    if (hot && linkOpens(url))
                        ui::setCursor(platform::Cursor::Hand);
                    if (in.clicked && linkOpens(url))
                        launcher::openUrl(url);
                }
                const Color c = inkColour(it.ink, hot);
                const float baseline = r.y + it.baseline;
                drawText(it.font, it.size, box.x, baseline, c, it.text);
                if (hot)
                    rect({box.x, baseline + std::max(1.0f, px(2)), box.w, std::max(1.0f, px(1))}, core::withAlpha(c, 0.8f));
                if (it.style & kStrike)
                    rect({box.x, baseline - std::round(it.size * 0.3f), box.w, std::max(1.0f, px(1))}, core::withAlpha(c, 0.9f));
                break;
            }
            case Item::K::Fill: rect(box, fillColour(it.fill), it.fill == Fill::Code ? px(4) : 0.0f); break;
            case Item::K::Bullet:
                if (it.size > 0)
                    outline(box, theme::kDim, std::max(1.0f, px(1.2f)), box.w * 0.5f);
                else
                    rect(box, theme::kDim, box.w * 0.5f);
                break;
            case Item::K::Toggle:
            {
                const ui::Interaction in = ui::interact(ui::id("#details", it.details), box, true);
                if (in.hovered || in.held)
                {
                    rect(box, theme::ink(0.05f), px(6));
                    ui::setCursor(platform::Cursor::Hand);
                }
                drawIcon(kFontIcons, px(10), box.x + px(13), box.y + px(4) + std::ceil(px(bodySize) * 1.45f) * 0.5f, theme::kDim,
                         it.size > 0 ? theme::icon::kChevronDown : theme::icon::kChevronRight);
                if (in.clicked && it.details >= 0 && size_t(it.details) < v.open.size())
                {
                    v.open[size_t(it.details)] = !v.open[size_t(it.details)];
                    changed = true;
                }
                break;
            }
            case Item::K::Image: break;
            }
        }
        ui::popId();
        if (changed)
        {
            ++v.generation;
            ui::keepAnimating();
        }
        return L.height;
    }
}
