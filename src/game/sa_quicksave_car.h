// [sa] The car CJ sits in when a quick save, autosave or mission-retry save is made (docs/SAVES.md "What comes back"). The game's own save has
// no place for it, so it is kept as one line of text next to the save: in the trailer of a quick save's file (key "car"), for one of the
// player's eight slots in quicksaves/slotN.car (with the sum of the game's bytes, so a save the game wrote over it later does not get it).
// Header only, no game access: sa_quicksave.cpp reads the vehicle and puts it back, the check tests/quicksave/quicksave_check.cpp the text.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace gtasa::quicksave::car
{
    struct Record
    {
        int model = 0;
        int type = 0;                  // eVehicleType: 0 car, 1 monster truck, 2 quad, 9 bike, 10 bicycle
        int seat = 0;                  // 0 driver, 1.. passenger (n - 1)
        float m[12] = {0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0}; // right, forward, up, position (3 floats each)
        int colours[4] = {0, 0, 0, 0}; // primary, secondary, tertiary, quaternary
        int paintjob = -1;             // -1 none
        bool hostPaintjob = false;     // a PC mod's paintjob (drawn by the host), not one of the disc car's
        std::vector<int> parts;        // the mod shop's parts (1000..1193), in the order they were fitted
        int nitro = 0;                 // charges left (0: none)
        float health = 1000.0f;
        float dirt = -1.0f;            // < 0: not known
    };

    inline std::string toLine(const Record &r)
    {
        char b[96];
        std::string s = "v1";
        auto add = [&](const char *key, const char *value) { s += std::string(" ") + key + "=" + value; };
        std::snprintf(b, sizeof b, "%d", r.model), add("model", b);
        std::snprintf(b, sizeof b, "%d", r.type), add("type", b);
        std::snprintf(b, sizeof b, "%d", r.seat), add("seat", b);
        std::string m;
        for (int i = 0; i < 12; ++i)
            std::snprintf(b, sizeof b, "%s%.4f", i ? "," : "", static_cast<double>(r.m[i])), m += b;
        add("m", m.c_str());
        std::snprintf(b, sizeof b, "%d,%d,%d,%d", r.colours[0], r.colours[1], r.colours[2], r.colours[3]), add("col", b);
        std::snprintf(b, sizeof b, "%d", r.paintjob), add("paint", b);
        add("host", r.hostPaintjob ? "1" : "0");
        std::string parts;
        for (size_t i = 0; i < r.parts.size(); ++i)
            parts += (i ? "," : "") + std::to_string(r.parts[i]);
        add("parts", parts.empty() ? "-" : parts.c_str());
        std::snprintf(b, sizeof b, "%d", r.nitro), add("nitro", b);
        std::snprintf(b, sizeof b, "%.1f", static_cast<double>(r.health)), add("hp", b);
        std::snprintf(b, sizeof b, "%.3f", static_cast<double>(r.dirt)), add("dirt", b);
        return s;
    }

    // false: not a line of ours, or a model / place that cannot be right. The values are clamped to what the game takes.
    inline bool fromLine(const std::string &line, Record &out)
    {
        Record r;
        if (line.compare(0, 2, "v1") != 0)
            return false;
        auto numbers = [](const std::string &v, std::vector<double> &list) {
            list.clear();
            for (size_t at = 0; at < v.size();)
            {
                char *end = nullptr;
                const double d = std::strtod(v.c_str() + at, &end);
                if (end == v.c_str() + at)
                    return false;
                list.push_back(d);
                at = static_cast<size_t>(end - v.c_str());
                if (at < v.size() && v[at] == ',')
                    ++at;
            }
            return true;
        };
        bool haveModel = false, haveMatrix = false;
        for (size_t at = 2, end; at < line.size(); at = end + 1)
        {
            end = std::min(line.find(' ', at), line.size());
            const std::string tok = line.substr(at, end - at), key = tok.substr(0, tok.find('=')), value = tok.find('=') == std::string::npos ? "" : tok.substr(tok.find('=') + 1);
            std::vector<double> n;
            if (key.empty() || !numbers(value == "-" ? "" : value, n))
                continue;
            if (key == "model" && n.size() == 1)
                r.model = static_cast<int>(n[0]), haveModel = true;
            else if (key == "type" && n.size() == 1)
                r.type = static_cast<int>(n[0]);
            else if (key == "seat" && n.size() == 1)
                r.seat = static_cast<int>(n[0]);
            else if (key == "m" && n.size() == 12)
            {
                haveMatrix = true;
                for (int i = 0; i < 12; ++i)
                    r.m[i] = static_cast<float>(n[static_cast<size_t>(i)]), haveMatrix = haveMatrix && std::isfinite(r.m[i]);
            }
            else if (key == "col" && n.size() == 4)
            {
                for (size_t i = 0; i < 4; ++i)
                    r.colours[i] = std::clamp(static_cast<int>(n[i]), 0, 126);
            }
            else if (key == "paint" && n.size() == 1)
                r.paintjob = std::clamp(static_cast<int>(n[0]), -1, 9);
            else if (key == "host" && n.size() == 1)
                r.hostPaintjob = n[0] != 0;
            else if (key == "parts")
            {
                for (double d : n)
                    if (d >= 1000 && d < 1200 && r.parts.size() < 15)
                        r.parts.push_back(static_cast<int>(d));
            }
            else if (key == "nitro" && n.size() == 1)
                r.nitro = std::clamp(static_cast<int>(n[0]), 0, 100);
            else if (key == "hp" && n.size() == 1 && std::isfinite(n[0]))
                r.health = static_cast<float>(std::clamp(n[0], 260.0, 1000.0));
            else if (key == "dirt" && n.size() == 1 && std::isfinite(n[0]))
                r.dirt = n[0] >= 0.0 && n[0] <= 15.0 ? static_cast<float>(n[0]) : -1.0f;
        }
        if (!haveModel || !haveMatrix || r.model < 400 || r.model > 9999)
            return false;
        out = std::move(r);
        return true;
    }
}
