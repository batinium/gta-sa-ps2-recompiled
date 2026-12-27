// See touch_slots.h.
#include "platform/touch/touch_slots.h"

#include <algorithm>
#include <cmath>

namespace touch
{
    namespace
    {
        // `s` cut to at most `max` bytes, not inside a UTF-8 character
        std::string cutUtf8(std::string s, size_t max)
        {
            if (s.size() <= max)
                return s;
            size_t n = max;
            while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80)
                --n;
            s.resize(n);
            while (!s.empty() && s.back() == ' ')
                s.pop_back();
            return s;
        }
    }

    std::string cleanName(const std::string &raw)
    {
        std::string out;
        bool space = false;
        for (unsigned char c : raw)
        {
            if (c < 32 || c == 127 || c == '"' || c == '\\')
                continue; // control characters and the two a JSON string escapes
            if (c == ' ')
            {
                space = !out.empty();
                continue;
            }
            if (space)
                out += ' ';
            space = false;
            out += static_cast<char>(c);
        }
        return cutUtf8(out, kNameMax);
    }

    std::string defaultSlotName(int slot) { return "Custom " + std::to_string(slot + 1); }

    std::string slotName(const Slots &s, int slot)
    {
        if (slot < 0 || slot >= kMaxSlots)
            return "";
        return s[slot].name.empty() ? defaultSlotName(slot) : s[slot].name;
    }

    int firstFreeSlot(const Slots &s)
    {
        for (int i = 0; i < kMaxSlots; ++i)
            if (!s[i].used)
                return i;
        return -1;
    }

    std::string uniqueName(const Slots &s, int slot, const std::string &wanted)
    {
        const std::string base = cleanName(wanted);
        if (base.empty())
            return "";
        auto taken = [&](const std::string &n) {
            for (int i = 0; i < kMaxSlots; ++i)
                if (i != slot && s[i].used && slotName(s, i) == n)
                    return true;
            return false;
        };
        std::string name = base;
        for (int k = 2; taken(name) && k < 100; ++k)
        {
            const std::string suffix = " " + std::to_string(k);
            name = cutUtf8(base, kNameMax - suffix.size()) + suffix;
        }
        return name;
    }

    std::string renamedControl(const std::string &oldId)
    {
        static const char *const kRenamed[][2] = {
            {"GAS", "CROSS_CAR"}, {"BRAKE", "SQUARE_CAR"}, {"FIRE_CAR", "CIRCLE_CAR"}, {"EXIT", "TRIANGLE_CAR"}, // version 2 -> 3
        };
        for (const auto &r : kRenamed)
            if (oldId == r[0])
                return r[1];
        return "";
    }

    static uint32_t remapBit(int index) { return index == 14 ? BIT_L2 : index == 15 ? BIT_R2 : 1u << index; }

    json::Value writeRemap(uint64_t map)
    {
        json::Value v = json::Value::makeObject();
        for (int from : kRemapButtons)
            if (const int to = remapped(map, from); to != from)
                v.set(padBitName(remapBit(from)), json::Value::makeString(padBitName(remapBit(to))));
        return v;
    }

    uint64_t readRemap(const json::Value &v)
    {
        uint64_t map = kRemapNone;
        for (int from : kRemapButtons)
            for (int to : kRemapButtons)
                if (v.isArray() ? from < static_cast<int>(v.arr.size()) && v.arr[from].num == to : v.string(padBitName(remapBit(from))) == padBitName(remapBit(to)))
                    map = withRemap(map, from, to);
        return map;
    }

    Edits readEdits(const json::Value &v, const Schema &schema)
    {
        Edits e;
        e.fit(schema);
        auto read = [](const json::Value &a, Adjust &out) {
            if (!a.isArray() || a.arr.size() < 3 || a.arr.size() > 5) // the fourth, when there: 1 = switched off; the fifth: the opacity
                return;
            out.off = a.arr.size() > 3 && a.arr[3].num != 0.0;
            out.opacity = a.arr.size() > 4 ? std::clamp(static_cast<float>(a.arr[4].num), kOpacityMin, kOpacityMax) : 1.0f;
            out.dx = static_cast<float>(a.arr[0].num);
            out.dy = static_cast<float>(a.arr[1].num);
            out.size = std::clamp(static_cast<float>(a.arr[2].num), 0.5f, 2.0f);
        };
        if (const json::Value *g = v.find("groups"))
            for (const auto &kv : g->obj)
                if (const int i = schema.group(kv.first); i >= 0)
                    read(kv.second, e.groups[i]);
        if (const json::Value *t = v.find("top"))
            for (const auto &kv : t->obj)
                if (const int i = schema.topButton(kv.first); i >= 0)
                    read(kv.second, e.tops[i]);
        if (const json::Value *c = v.find("controls"))
            for (const auto &kv : c->obj)
            {
                int i = schema.control(kv.first);
                if (i < 0) // a control of an older layout under its new name (unless the file has that one too)
                    if (const std::string now = renamedControl(kv.first); !now.empty() && !c->find(now))
                        i = schema.control(now);
                if (i >= 0)
                    read(kv.second, e.controls[i]);
            }
        return e;
    }

    json::Value writeEdits(const Edits &e, const Schema &schema)
    {
        auto adj = [](const Adjust &a) {
            json::Value v = json::Value::makeArray();
            v.arr.push_back(json::Value::makeNumber(std::round(a.dx * 100.0f) / 100.0f));
            v.arr.push_back(json::Value::makeNumber(std::round(a.dy * 100.0f) / 100.0f));
            v.arr.push_back(json::Value::makeNumber(std::round(a.size * 100.0f) / 100.0f));
            if (a.off || a.opacity != 1.0f)
                v.arr.push_back(json::Value::makeNumber(a.off ? 1 : 0));
            if (a.opacity != 1.0f)
                v.arr.push_back(json::Value::makeNumber(std::round(a.opacity * 100.0f) / 100.0f));
            return v;
        };
        json::Value groups = json::Value::makeObject(), controls = json::Value::makeObject(), tops = json::Value::makeObject();
        for (size_t g = 0; g < e.groups.size() && g < schema.groups.size(); ++g)
            if (!e.groups[g].isDefault())
                groups.set(schema.groups[g].id, adj(e.groups[g]));
        for (size_t c = 0; c < e.controls.size() && c < schema.controls.size(); ++c)
            if (!e.controls[c].isDefault())
                controls.set(schema.controls[c].id, adj(e.controls[c]));
        for (size_t t = 0; t < e.tops.size() && t < schema.top.size(); ++t)
            if (!e.tops[t].isDefault())
                tops.set(schema.top[t].id, adj(e.tops[t]));
        json::Value v = json::Value::makeObject();
        v.set("groups", groups);
        v.set("controls", controls);
        if (!tops.obj.empty())
            v.set("top", tops);
        return v;
    }

    void readHands(const json::Value *v, const Schema &schema, ClassEdits out[2])
    {
        out[0].clear();
        out[1].clear();
        if (!v || !v->isObject())
            return;
        for (int hand = 0; hand < 2; ++hand)
            if (const json::Value *h = v->find(hand ? "left" : "right"))
                for (const auto &kv : h->obj)
                    if (schema.screenClass(kv.first) >= 0 || schema.classes.empty())
                        out[hand][kv.first] = readEdits(kv.second, schema);
    }

    json::Value writeHands(const ClassEdits in[2], const Schema &schema)
    {
        json::Value v = json::Value::makeObject();
        for (int hand = 0; hand < 2; ++hand)
        {
            json::Value h = json::Value::makeObject();
            for (const auto &kv : in[hand])
                if (!kv.second.empty())
                    h.set(kv.first, writeEdits(kv.second, schema));
            v.set(hand ? "left" : "right", h);
        }
        return v;
    }

    void readSlots(const json::Value *array, const Schema &schema, Slots &out)
    {
        for (Slot &s : out)
            s = Slot{};
        if (!array || !array->isArray())
            return;
        for (size_t i = 0; i < array->arr.size() && i < static_cast<size_t>(kMaxSlots); ++i)
        {
            const json::Value &c = array->arr[i];
            Slot &slot = out[i];
            slot.used = c.isObject();
            if (!slot.used)
                continue;
            slot.name = cleanName(c.string("name"));
            slot.scale = std::clamp(static_cast<int>(c.number("scale", 100)), 70, 140);
            slot.opacity = std::clamp(static_cast<int>(c.number("opacity", 65)), 30, 100);
            slot.leftHanded = c.string("hand", "right") == "left";
            readHands(c.find("edits"), schema, slot.edits);
        }
    }

    json::Value writeSlots(const Slots &in, const Schema &schema)
    {
        json::Value custom = json::Value::makeArray();
        int last = -1;
        for (int i = 0; i < kMaxSlots; ++i)
            if (in[i].used)
                last = i;
        for (int i = 0; i <= last; ++i) // free slots at the end are not written
        {
            const Slot &c = in[i];
            if (!c.used)
            {
                custom.arr.push_back(json::Value{});
                continue;
            }
            json::Value o = json::Value::makeObject();
            if (!c.name.empty())
                o.set("name", json::Value::makeString(c.name));
            o.set("scale", json::Value::makeNumber(c.scale));
            o.set("opacity", json::Value::makeNumber(c.opacity));
            o.set("hand", json::Value::makeString(c.leftHanded ? "left" : "right"));
            o.set("edits", writeHands(c.edits, schema));
            custom.arr.push_back(o);
        }
        return custom;
    }

    void EditHistory::push(const EditStep &before, const std::string &key)
    {
        if (!key.empty() && key == m_key && !m_steps.empty())
            return;
        m_key = key;
        m_steps.push_back(before);
        if (m_steps.size() > kMax)
            m_steps.erase(m_steps.begin());
    }

    bool EditHistory::undo(EditStep &out)
    {
        m_key.clear();
        if (m_steps.empty())
            return false;
        out = m_steps.back();
        m_steps.pop_back();
        return true;
    }

    void EditHistory::start(const EditStep &now)
    {
        m_first = now;
        m_steps.clear();
        m_key.clear();
    }
}
