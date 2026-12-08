// See pad_assign.h.
#include "platform/pad_assign.h"

#include "util/str.h" // sa_util string helpers

#include <algorithm>
#include <cstdio>

namespace padassign
{
    const char *roleName(Role r)
    {
        switch (r)
        {
        case Role::Player1: return "p1";
        case Role::Player2: return "p2";
        case Role::Ignore: return "ignore";
        default: return "auto";
        }
    }

    bool roleFrom(const std::string &text, Role &out)
    {
        const std::string t = sa_util::lower(sa_util::trim(text));
        if (sa_util::isOneOf(t, {"p1", "1", "player1"}))
            out = Role::Player1;
        else if (sa_util::isOneOf(t, {"p2", "2", "player2"}))
            out = Role::Player2;
        else if (sa_util::isOneOf(t, {"ignore", "ignored", "off"}))
            out = Role::Ignore;
        else if (sa_util::isOneOf(t, {"auto", "none", "0"}))
            out = Role::Auto;
        else
            return false;
        return true;
    }

    std::string baseId(const std::string &name, uint16_t vendor, uint16_t product)
    {
        char head[16];
        std::snprintf(head, sizeof head, "%04x:%04x ", vendor, product);
        std::string clean;
        for (unsigned char c : sa_util::trim(name))
            clean += c < 32 || c == ';' || c == '=' || c == 127 ? '_' : static_cast<char>(c);
        return head + (clean.empty() ? std::string("Controller") : clean);
    }

    void fillIds(std::vector<Device> &devices)
    {
        std::vector<std::string> base;
        for (const Device &d : devices)
            base.push_back(baseId(d.name, d.vendor, d.product));
        for (size_t i = 0; i < devices.size(); ++i)
        {
            // how many with the same base id came before this one (connected earlier; the same time: listed earlier)
            int before = 0;
            for (size_t k = 0; k < devices.size(); ++k)
                if (k != i && base[k] == base[i] &&
                    (devices[k].addedNs < devices[i].addedNs || (devices[k].addedNs == devices[i].addedNs && k < i)))
                    ++before;
            devices[i].id = before ? base[i] + "#" + std::to_string(before + 1) : base[i];
        }
    }

    Role Rules::roleOf(const std::string &id) const
    {
        for (const auto &kv : items)
            if (kv.first == id)
                return kv.second;
        return Role::Auto;
    }

    void Rules::set(const std::string &id, Role r)
    {
        items.erase(std::remove_if(items.begin(), items.end(),
                                   [&](const std::pair<std::string, Role> &kv) {
                                       return kv.first == id || ((r == Role::Player1 || r == Role::Player2) && kv.second == r);
                                   }),
                    items.end());
        if (r != Role::Auto && !id.empty())
            items.emplace_back(id, r);
    }

    std::string Rules::format() const
    {
        std::string out = "1";
        for (const auto &kv : items)
            out += ";" + kv.first + "=" + roleName(kv.second);
        return out;
    }

    bool Rules::parse(const std::string &text, Rules &out, std::string &error)
    {
        out.items.clear();
        const std::string t = sa_util::trim(text);
        if (t.empty())
            return true;
        const std::vector<std::string> parts = sa_util::splitParts(t, ';');
        if (parts.empty() || sa_util::trim(parts[0]) != "1")
            return error = "controller choices: version \"" + (parts.empty() ? std::string() : parts[0]) + "\" is not supported (1)", false;
        Rules r;
        for (size_t i = 1; i < parts.size(); ++i)
        {
            const size_t eq = parts[i].rfind('=');
            Role role = Role::Auto;
            if (eq == std::string::npos || eq == 0 || !roleFrom(parts[i].substr(eq + 1), role))
                return error = "controller choices: \"" + parts[i] + "\" is not <id>=p1|p2|ignore", false;
            r.set(parts[i].substr(0, eq), role);
        }
        out = r;
        return true;
    }

    Options phoneOptions(bool frozen, uint32_t heldP1, uint32_t heldP2)
    {
        Options o;
        o.preferRecent = true;
        o.needPress = true;
        o.frozen = frozen;
        o.heldP1 = heldP1;
        o.heldP2 = heldP2;
        return o;
    }

    Presses::Pad &Presses::pad(uint32_t instance)
    {
        for (Pad &p : pads_)
            if (p.instance == instance)
                return p;
        pads_.push_back(Pad{instance, 0, 0});
        return pads_.back();
    }

    bool Presses::press(uint32_t instance, int button, uint64_t ns, bool frozen)
    {
        auto apart = [ns](uint64_t t) { return ns > t ? ns - t : t - ns; };
        recent_.erase(std::remove_if(recent_.begin(), recent_.end(), [&](const Recent &r) { return apart(r.ns) > kMirrorNs; }),
                      recent_.end());
        const uint64_t mine = pad(instance).first;
        for (size_t i = 0; i < recent_.size(); ++i)
        {
            const Recent r = recent_[i];
            if (r.instance == instance || r.button != button)
                continue;
            Pad &other = pad(r.instance);
            if (!mine || other.first != r.ns || other.first <= mine)
                return false;
            other.first = other.last = 0; // its first press was the copy of this one
            recent_.erase(recent_.begin() + static_cast<long>(i));
            break;
        }
        Pad &p = pad(instance);
        if (!p.first)
            p.first = ns;
        if (!frozen)
            p.last = ns;
        recent_.push_back(Recent{instance, button, ns});
        return true;
    }

    void Presses::remove(uint32_t instance)
    {
        pads_.erase(std::remove_if(pads_.begin(), pads_.end(), [&](const Pad &p) { return p.instance == instance; }), pads_.end());
        recent_.erase(std::remove_if(recent_.begin(), recent_.end(), [&](const Recent &r) { return r.instance == instance; }),
                      recent_.end());
    }

    void Presses::fill(Device &d) const
    {
        for (const Pad &p : pads_)
            if (p.instance == d.instance)
            {
                d.pressedNs = p.first;
                d.inputNs = p.last;
            }
    }

    void route(int mode, bool seat1, bool seat2, bool chosen1, bool chosen2, int &p1, int &p2, bool pairShares)
    {
        p1 = seat1 ? 0 : -1;
        p2 = seat2 ? 1 : -1;
        if ((seat1 && chosen1) || (seat2 && chosen2) || (pairShares && mode == 1 && seat1 && seat2))
            return;
        if (mode == 1) // the pad is player 2, player 1 has no pad
        {
            p2 = seat1 ? 0 : p2;
            p1 = -1;
        }
        else if (mode == 2) // swapped
        {
            p1 = seat2 ? 1 : -1;
            p2 = seat1 ? 0 : -1;
        }
    }

    Result assign(const std::vector<Device> &devices, const Rules &rules, const Options &opt)
    {
        Result r;
        r.applied.assign(devices.size(), Role::Auto);
        for (size_t i = 0; i < devices.size(); ++i)
            r.applied[i] = rules.roleOf(devices[i].id);
        auto usable = [&](size_t i) { return devices[i].usable && r.applied[i] != Role::Ignore; };
        // the first connected of the pads with role `want` (Auto + preferRecent: the one pressed last), other than `not`
        auto pick = [&](Role want, int not_, bool recent) {
            int best = -1;
            for (size_t i = 0; i < devices.size(); ++i)
            {
                if (!usable(i) || r.applied[i] != want || static_cast<int>(i) == not_)
                    continue;
                if (want == Role::Auto && opt.needPress && !devices[i].pressedNs)
                    continue;
                if (best < 0)
                {
                    best = static_cast<int>(i);
                    continue;
                }
                const Device &d = devices[i], &b = devices[best];
                bool better = d.addedNs < b.addedNs;
                if (recent && d.inputNs != b.inputNs)
                    better = d.inputNs > b.inputNs;
                else if (recent && opt.heldP1 && (d.instance == opt.heldP1 || b.instance == opt.heldP1))
                    better = d.instance == opt.heldP1;
                if (better)
                    best = static_cast<int>(i);
            }
            return best;
        };
        // frozen: the Auto pad seated before, while it is still here and no choice has moved it
        auto held = [&](uint32_t instance) {
            for (size_t i = 0; opt.frozen && instance && i < devices.size(); ++i)
                if (devices[i].instance == instance && usable(i) && r.applied[i] == Role::Auto)
                    return static_cast<int>(i);
            return -1;
        };
        const int held1 = held(opt.heldP1), held2 = held(opt.heldP2);
        r.p1 = pick(Role::Player1, -1, false);
        if (r.p1 < 0)
            r.p1 = held1;
        if (r.p1 < 0)
            r.p1 = pick(Role::Auto, held2, opt.preferRecent); // a held player 2 does not move over
        r.p2 = pick(Role::Player2, r.p1, false);
        if (r.p2 < 0 && held2 != r.p1)
            r.p2 = held2;
        if (r.p2 < 0 && opt.autoSecond)
            r.p2 = pick(Role::Auto, r.p1, opt.preferRecent);
        return r;
    }

    std::string describeAssignment(const std::vector<Device> &devices, const Rules &rules, const Result &r)
    {
        std::string out;
        for (size_t i = 0; i < devices.size(); ++i)
        {
            const int n = static_cast<int>(i);
            out += std::to_string(i) + " " + (n == r.p1 ? "p1" : n == r.p2 ? "p2" : "-") + " " + roleName(rules.roleOf(devices[i].id)) + " " +
                   devices[i].id + (devices[i].usable ? "" : " (unusable)") + "\n";
        }
        return out;
    }
}
