// [sa] What Lua scripts draw on the HUD (docs/MODS.md "Drawing"): the store the game thread fills and the overlay reads,
// and the mapping from the script's 640 x 448 space to the screen. Header-only standard C++ (no Dear ImGui, no game
// code), so tests/lua_hud checks it without a window. sa_lua_hud.cpp draws it, sa_lua.cpp fills it.
//
// Script coordinates: x 0..640, y 0..448, the console's picture (shown 4:3). A script that draws nothing in a frame has
// nothing on the screen: each mod keeps only what its newest frame submitted, and that for no more than kStaleFrames
// game frames (a mod whose frame handler stops, or a game that is paused for long, shows nothing stale for ever).
#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace gtasa::luahud
{
    constexpr float kW = 640.0f, kH = 448.0f; // the script's space
    constexpr uint32_t kStaleFrames = 3;      // game frames a submission stays on the screen without being submitted again
    constexpr size_t kMaxItems = 256;         // per mod and frame
    constexpr size_t kMaxText = 240;          // bytes of one text
    constexpr size_t kMaxMods = 16;

    enum Anchor : uint8_t { AnchorCentre = 0, AnchorLeft = 1, AnchorRight = 2 };
    enum Align : uint8_t { AlignLeft = 0, AlignCentre = 1, AlignRight = 2 };
    enum Layout : int { KeepPicture = 0, Stretch = 1, ScreenEdges = 2 }; // display.hud, as gtasa::hud::setLayout

    struct Item
    {
        enum Kind : uint8_t { Text, Rect } kind = Text;
        float x = 0, y = 0, w = 0, h = 0; // rect size; text: w = wrap width (0 = one line)
        float size = 18.0f;               // text height; rect: outline thickness (0 = filled), in script units
        float round = 0;                  // rect corner radius, script units
        uint8_t r = 255, g = 255, b = 255, a = 255;
        uint8_t align = AlignLeft, anchor = AnchorCentre;
        bool shadow = true;
        std::string text;
    };

    // A message of hud.print / hud.big / hud.help with free text.
    struct Message
    {
        enum Kind : uint8_t { Print, Big, Help } kind = Print;
        std::string text;
        uint64_t bornMs = 0, ms = 3000;
    };

    // The part of the screen the picture's HUD is placed in: a 4:3 box (the same for Keep 4:3 and Screen edges, which
    // differ in where an element sits), or the whole area for Stretch. Screen edges moves the box to the side the
    // element is anchored to. (sx0, sy0, sx1, sy1) is the screen less the safe area.
    struct Box
    {
        float x = 0, y = 0, w = 0, h = 0;
    };
    inline Box boxFor(float sx0, float sy0, float sx1, float sy1, int layout, int anchor)
    {
        const float W = std::max(1.0f, sx1 - sx0), H = std::max(1.0f, sy1 - sy0);
        if (layout == Stretch)
            return {sx0, sy0, W, H};
        float bw = H * 4.0f / 3.0f, bh = H;
        if (bw > W)
            bw = W, bh = W * 3.0f / 4.0f;
        float x = sx0 + (W - bw) * 0.5f;
        if (layout == ScreenEdges)
            x = anchor == AnchorLeft ? sx0 : anchor == AnchorRight ? sx1 - bw : x;
        return {x, sy0 + (H - bh) * 0.5f, bw, bh};
    }
    inline float mapX(const Box &b, float vx) { return b.x + vx * b.w / kW; }
    inline float mapY(const Box &b, float vy) { return b.y + vy * b.h / kH; }
    inline float mapSize(const Box &b, float v) { return v * b.h / kH; } // sizes follow the height (text stays upright in any layout)

    class Model
    {
    public:
        // Game thread. The first submission of a newer frame drops what the mod drew before. False: refused (limits).
        bool submit(const std::string &mod, uint32_t frame, Item &&item)
        {
            if (item.text.size() > kMaxText)
                item.text.resize(kMaxText);
            std::lock_guard<std::mutex> lock(m_);
            Bucket *b = bucket(mod);
            if (!b)
                return false;
            if (frame != b->tag)
            {
                b->tag = frame;
                b->items.clear();
            }
            if (b->items.size() >= kMaxItems)
                return false;
            b->items.push_back(std::move(item));
            return true;
        }
        // Game thread: a free-text message (the newest of a kind replaces the one before, per mod).
        void say(const std::string &mod, Message::Kind kind, std::string text, uint64_t nowMs, uint64_t ms)
        {
            if (text.size() > kMaxText)
                text.resize(kMaxText);
            std::lock_guard<std::mutex> lock(m_);
            Bucket *b = bucket(mod);
            if (!b)
                return;
            auto it = std::find_if(b->msgs.begin(), b->msgs.end(), [&](const Message &m) { return m.kind == kind; });
            Message msg{kind, std::move(text), nowMs, ms};
            if (it != b->msgs.end())
                *it = std::move(msg);
            else
                b->msgs.push_back(std::move(msg));
        }
        // A message cleared at once (hud.say("", ...)).
        void clearMessages(const std::string &mod)
        {
            std::lock_guard<std::mutex> lock(m_);
            if (Bucket *b = find(mod))
                b->msgs.clear();
        }
        // The mod is unloaded or reloaded: nothing of it stays on the screen.
        void drop(const std::string &mod)
        {
            std::lock_guard<std::mutex> lock(m_);
            buckets_.erase(std::remove_if(buckets_.begin(), buckets_.end(), [&](const Bucket &b) { return b.mod == mod; }), buckets_.end());
        }
        // Draw thread: calls fi(item) for each item that is current at game frame `now`, fm(message, ageMs) for each live message.
        // Expired messages go. The lock is held: the callbacks only draw.
        template <class FI, class FM>
        void forEach(uint32_t now, uint64_t nowMs, FI &&fi, FM &&fm)
        {
            std::lock_guard<std::mutex> lock(m_);
            for (Bucket &b : buckets_)
            {
                if (now - b.tag <= kStaleFrames) // unsigned: a frame counter that restarted shows nothing for a moment, not for ever
                    for (const Item &it : b.items)
                        fi(it);
                b.msgs.erase(std::remove_if(b.msgs.begin(), b.msgs.end(), [&](const Message &m) { return nowMs - m.bornMs > m.ms; }), b.msgs.end());
                for (const Message &m : b.msgs)
                    fm(m, nowMs - m.bornMs);
            }
        }
        // For tests: items / messages held for `mod` (stale or not).
        size_t itemCount(const std::string &mod)
        {
            std::lock_guard<std::mutex> lock(m_);
            const Bucket *b = find(mod);
            return b ? b->items.size() : 0;
        }
        size_t messageCount(const std::string &mod)
        {
            std::lock_guard<std::mutex> lock(m_);
            const Bucket *b = find(mod);
            return b ? b->msgs.size() : 0;
        }

    private:
        struct Bucket
        {
            std::string mod;
            uint32_t tag = 0;
            std::vector<Item> items;
            std::vector<Message> msgs;
        };
        Bucket *find(const std::string &mod)
        {
            for (Bucket &b : buckets_)
                if (b.mod == mod)
                    return &b;
            return nullptr;
        }
        Bucket *bucket(const std::string &mod)
        {
            if (Bucket *b = find(mod))
                return b;
            if (buckets_.size() >= kMaxMods)
                return nullptr;
            buckets_.push_back({mod, 0, {}, {}});
            return &buckets_.back();
        }
        std::mutex m_;
        std::vector<Bucket> buckets_;
    };
}
