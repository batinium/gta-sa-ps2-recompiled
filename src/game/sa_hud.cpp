// [sa] See sa_hud.h.
#include "game/sa_hud.h"
#include "game/sa_addr.h" // TheCamera / Players[1] addresses
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/str.h" // splitParts
#include "game/sa_skysprites.h"
#include "game/sa_hudplace.h" // [sa] MINIMAP: where a moved radar and the top-right block go
#include "platform/touch/touch.h" // the touch controls' boxes (the moved HUD keeps clear of them)

#include "game/sa_trainer.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace gtasa::hud
{
    namespace
    {
        enum Elem : uint32_t
        {
            ElNone = 0,
            ElRadar = 1u << 0,     // mask, map tile, ring, blips
            ElWeapon = 1u << 1,    // the weapon icon
            ElHealth = 1u << 2,    // health, armour, breath bars
            ElMoney = 1u << 3,
            ElWanted = 1u << 4,    // the stars
            ElClock = 1u << 5,     // clock and ammo text
            ElText = 1u << 6,      // everything else that is text: subtitles, area / vehicle / radio names, help
            ElCrosshair = 1u << 7, // the aiming marker
            ElOther = 1u << 8,     // 2D of unknown kind (only the whole-HUD hide takes it)
            ElFull = 1u << 9,      // full-width: fades, letterbox bars (never hidden, never moved)
            ElAll = 0xFFFFu,
        };
        struct Name
        {
            const char *name;
            uint32_t bit;
        };
        constexpr Name kNames[] = {{"radar", ElRadar},   {"weapon", ElWeapon}, {"health", ElHealth}, {"money", ElMoney},
                                   {"wanted", ElWanted}, {"clock", ElClock},   {"text", ElText},     {"crosshair", ElCrosshair},
                                   {"all", ElAll}};

        std::atomic<int> g_layout{0};
        std::atomic<bool> g_show{true};
        std::atomic<uint32_t> g_hide{0};
        std::atomic<int> g_log{0};
        const bool g_enabled = sa_env::defaultOn("SA_HUD_CLASSIFY");
        // [sa] the two-player HUD rules (SA_HUD_COOP=0: off, the rectangles as before): player 2's block under player 1's
        // cluster, and the "$" of a nine-digit amount of money
        const bool g_bigTextKept = sa_env::defaultOn("SA_HUD_BIGTEXT");
        std::atomic<bool> g_radarGang{true}; // install(): SA_RADAR_GANG; "hud radargang 0|1"
        std::atomic<bool> g_coop{true}; // install(): SA_HUD_COOP; "hud coop 0|1"
        // [sa] projected sprites (coronas) squeezed about their own middle in the wide view (SA_SPRITE_SQUASH=0: off; "hud sprites 0|1")
        std::atomic<bool> g_seenCb2d{false}; // a cb2d draw reached the classifier (the one-time warning in classify)
        std::atomic<uint32_t> g_nA2f3{0};
        std::atomic<bool> g_sprites{sa_env::defaultOn("SA_SPRITE_SQUASH")};
        // [sa] the sniper scope (SA_SCOPE_FIX=0: off, the scope is squeezed into the 4:3 middle like the rest of the 2D; "hud scope 0|1")
        std::atomic<bool> g_scope{sa_env::defaultOn("SA_SCOPE_FIX")};
        // [sa] HUD layout (sa_hudplace.h): display.hud_layout and the blocks' corners (display.radar, display.hud_<block>; resolved
        // in frame()), the HUD squeeze (applyAspect), whether a block is off its PS2 place (then each block's draws carry its
        // corner's anchor and its own HUD part, moved by gsHwSetHudPart). SA_HUD_LAYOUT=0: never moved, money / stars told
        // apart as before.
        const bool g_layoutOn = sa_env::defaultOn("SA_HUD_LAYOUT");
        std::atomic<int> g_preset{hudplace::PresetAuto};
        std::atomic<int> g_setting[hudplace::kBlocks] = {};
        std::atomic<int> g_corner[hudplace::kBlocks] = {};
        // [sa] a corner chosen by hand goes to the picture's real corner even with HUD Keep 4:3 (SA_HUD_CORNER_EDGES=0: it stays in
        // the 4:3 frame, as before; display.hud_corner_edges; "hud corneredges 0|1")
        std::atomic<bool> g_cornerEdges{sa_env::defaultOn("SA_HUD_CORNER_EDGES")};
        std::atomic<bool> g_edge[hudplace::kBlocks] = {};
        std::atomic<bool> g_moved{false};
        std::atomic<float> g_sx{1.0f}, g_sy{1.0f};
        std::string g_placeNote = "moved=0"; // main thread: `hud place`

        // the HUD block a classified element belongs to (-1: none)
        int hudBlockOf(uint32_t el)
        {
            switch (el)
            {
            case ElRadar: return hudplace::Radar;
            case ElWeapon: return hudplace::Weapon;
            case ElHealth: return hudplace::Bars;
            case ElClock: return hudplace::Clock;
            case ElMoney: return hudplace::Money;
            case ElWanted: return hudplace::Wanted;
            default: return -1;
            }
        }
        // a block's anchor where it is placed: its corner's edges (Screen edges) or the middle, and its HUD part
        uint16_t blockAnchor(int block, bool edges)
        {
            const uint16_t part = block == hudplace::Radar ? GSHwAnchorPartRadar
                                                           : static_cast<uint16_t>((block + 1) << GSHwAnchorPartShift); // parts 2..6
            if (!edges)
                return static_cast<uint16_t>(GSHwAnchorCentre | part);
            const int c = g_corner[block].load(std::memory_order_relaxed);
            const uint16_t across = c == hudplace::TopRight || c == hudplace::BottomRight ? GSHwAnchorRight
                                    : c == hudplace::TopCentre                             ? GSHwAnchorCentre
                                                                                           : GSHwAnchorLeft;
            const uint16_t down = c == hudplace::BottomLeft || c == hudplace::BottomRight ? GSHwAnchorBottom : GSHwAnchorTop;
            return static_cast<uint16_t>(across | down | part);
        }

        // The sniper scope's draws (Im2D, after the 3D, 640x448 units): two black strips (0..110 and 530..640, the full height), the
        // scope texture as four 128x128 quads (110..530 x 14..434) and black bars above / below (full width, never moved). Returns the
        // renderer's anchor for the primitive, or None when it is not part of the scope: the strips and bars go out to the picture's edges
        // (only while the sniper camera is active), the quads keep
        // their place about the middle with a squeeze that makes the circle round (gs_hw.cpp, GSHwAnchorScope).
        // the active camera is the sniper's (TheCamera 0x6FE530: active index at +0x59, the three CCam at +0x174, 0x238 apart, mode int16 at +0xC)
        bool sniperScopeCamera()
        {
            const uint8_t *ram = gtasa::trainer::guestRam();
            if (!ram)
                return false;
            const uint8_t active = ram[::gtasa::addr::kCamActiveIndex];
            if (active > 2)
                return false;
            int16_t mode = 0;
            std::memcpy(&mode, ram + ::gtasa::addr::kCamModes + ::gtasa::addr::kCamStride * active, 2);
            return mode == 7;
        }
        uint16_t scopeAnchor(const GSHwDrawInfo &i, float x0, float y0, float x1, float y1)
        {
            if (!g_scope.load(std::memory_order_relaxed) || !i.had3d || i.program != 0xa2f3u || i.ztst != 1u)
                return GSHwAnchorNone;
            if (!i.tme)
            {
                // black pieces around the scope square: the side strips (0..110, 530..640, the full height) and the bars above and
                // below (the full width, 14 units): each goes out to the picture's edge (GSHwAnchorFill)
                const bool strip = y0 <= 1.0f && y1 >= 447.0f && ((x0 <= 1.0f && x1 >= 40.0f && x1 <= 200.0f) || (x1 >= 639.0f && x0 >= 440.0f && x0 <= 600.0f));
                const bool bar = x0 <= 1.0f && x1 >= 639.0f && ((y0 <= 1.0f && y1 >= 4.0f && y1 <= 40.0f) || (y1 >= 447.0f && y0 >= 408.0f && y0 <= 444.0f));
                return (strip || bar) && sniperScopeCamera() ? GSHwAnchorFill : GSHwAnchorNone;
            }
            const float w = x1 - x0, h = y1 - y0;
            if (i.texW == 128u && i.texH == 128u && std::fabs(w - 210.0f) < 3.0f && std::fabs(h - 210.0f) < 3.0f &&
                (std::fabs(x0 - 110.0f) < 3.0f || std::fabs(x0 - 320.0f) < 3.0f) && (std::fabs(y0 - 14.0f) < 3.0f || std::fabs(y0 - 224.0f) < 3.0f))
                return GSHwAnchorScope;
            return GSHwAnchorNone;
        }

        // CWorld::Players[1].m_pPed (CPlayerInfo is 0x1BC bytes, Players[0].m_pPed at 0x7095D0): set while the game's
        // two-player mode runs. Read on the renderer's thread: a pointer, at worst a frame late.
        bool playerTwo()
        {
            const uint8_t *ram = gtasa::trainer::guestRam();
            if (!ram)
                return false;
            uint32_t ped = 0;
            std::memcpy(&ped, ram + ::gtasa::addr::kPlayer2Ped, 4);
            return ped != 0;
        }

        const char *elemName(uint32_t e)
        {
            for (const Name &n : kNames)
                if (n.bit == e)
                    return n.name;
            return e == ElFull ? "full" : e == ElOther ? "other" : "-";
        }

        // 4:3 pixels (640x448), the bounds of the primitive's vertices (before any squeeze). The rectangles are read from
        // the frame dumps of the PS2 layout (internal notes B2 spec, section 3); text is told from sprites by its program.
        uint32_t elementOf(const GSHwDrawInfo &i, float x0, float y0, float x1, float y1, uint16_t &anchor)
        {
            using namespace std;
            anchor = GSHwAnchorNone;
            if (x0 <= 1.0f && x1 >= 639.0f)
            {
                anchor = GSHwAnchorStretch;
                return ElFull;
            }
            const bool text = i.program == 0xcb88u;
            const bool coop = g_coop.load(std::memory_order_relaxed);
            const bool inRadar = x0 >= 20.0f && x1 <= 192.0f && y0 >= 328.0f && y1 <= 434.0f;
            if (!text && i.ztst == 2u) // depth-tested sprites are coronas, except the radar's map tile (against its mask)
            {
                // [sa] and the gang territory overlay of the radar: flat (untextured) polygons clipped to the radar square, depth-tested
                // against the same mask (CRadar gang zones, 0x26E830 -> 0x26E510 -> 0x2B1E80). They were left out here, so they stayed at the
                // 4:3 spot while the radar moved. SA_RADAR_GANG=0 / `hud radargang 0`: as before.
                if (inRadar && i.zFar && (i.texW >= 64u || (!i.tme && g_radarGang.load(std::memory_order_relaxed))))
                {
                    anchor = GSHwAnchorLeft | GSHwAnchorBottom | GSHwAnchorPartRadar;
                    return ElRadar;
                }
                return ElNone;
            }
            if (i.ztst != 1u)
                return ElNone;
            // top right: icon, clock, ammo, health, money, stars. [sa] Text from x 480: the "$" of a nine-digit amount of money
            // starts at x 485 (it fell out of the cluster and stayed in the middle in widescreen, apart from its digits)
            const bool cluster = x0 >= (text && coop ? 480.0f : 490.0f) && y1 <= 130.0f;
            // [sa] two-player mode: player 2's block is player 1's moved down by 110 px (classifier log of a two-player
            // run: icon (497,128)-(544,182), health bar (499,181)-(608,190); ammo, armour and breath follow at the same
            // offset, up to y ~230) under player 1's cluster: the same corner, anchors and HUD-layout part. Without a
            // player 2 that band is mission timers and counters (below). (The first rule, y 112-172, missed the icon's lower
            // edge and the bars, so the block stayed in the middle.)
            const bool cluster2 = coop && x0 >= 480.0f && y0 >= 108.0f && y1 <= 240.0f && playerTwo();
            if (text)
            {
                if (cluster)
                {
                    anchor = GSHwAnchorRight | GSHwAnchorTop | GSHwAnchorPartCluster;
                    // frame dumps (4:3 px): clock y 18-43 (x 545+); ammo under the icon y 57-72 (x 500-542); money y 69-94
                    // (x 497-615); stars y 90-118
                    // [sa] HUD layout: the money's glyphs are drawn at y0 81, 83 and 85 (its outline), the stars from y0 104: the
                    // split at 84 put a third of the money into the stars (moved apart, the money lost its outline). Now 95.
                    return y1 <= 51.0f ? ElClock : y0 < 64.0f ? ElWeapon : y0 < (g_layoutOn ? 95.0f : 84.0f) ? ElMoney : ElWanted;
                }
                if (cluster2) // player 2's ammo
                {
                    anchor = GSHwAnchorRight | GSHwAnchorTop | GSHwAnchorPartCluster;
                    return ElWeapon;
                }
                if (y1 <= 130.0f) // radio name, help box
                {
                    anchor = GSHwAnchorCentre | GSHwAnchorTop;
                    return ElText;
                }
                if (y0 >= 372.0f) // subtitles, area and vehicle names: the whole band, so a long line is never split
                {
                    anchor = GSHwAnchorCentre | GSHwAnchorBottom;
                    return ElText;
                }
                // [uipolish2] mission timers and counters: small glyphs (21-26 px). The big centred messages ("MISSION PASSED!",
                // reward lines: glyphs 33 px high, drawn one by one) have letters in x >= 440 too, and those jumped to the right edge
                // ("mission passe        d!"); they stay where the renderer's rule puts the rest of the line (SA_HUD_BIGTEXT=0: the old rule)
                if (x0 >= 440.0f && y0 > 130.0f && y1 < 330.0f && (!g_bigTextKept || (y1 - y0) < 29.0f))
                {
                    anchor = GSHwAnchorRight;
                    return ElText;
                }
                return ElOther;
            }
            if (inRadar)
            {
                anchor = GSHwAnchorLeft | GSHwAnchorBottom | GSHwAnchorPartRadar;
                return ElRadar;
            }
            if (cluster || cluster2)
            {
                anchor = GSHwAnchorRight | GSHwAnchorTop | GSHwAnchorPartCluster;
                return i.tme ? ElWeapon : ElHealth;
            }
            if (i.tme && x0 >= 200.0f && x1 <= 440.0f && y0 >= 120.0f && y1 <= 330.0f && (x1 - x0) < 48.0f && (y1 - y0) < 48.0f)
                return ElCrosshair; // the aim marker follows the target, anchor none (middle)
            if (y1 <= 130.0f) // the radio name's dark box, help box
            {
                anchor = GSHwAnchorCentre | GSHwAnchorTop;
                return ElOther;
            }
            return ElOther;
        }

        uint16_t classify(const float *xy, uint32_t count, const GSHwDrawInfo &info)
        {
            // [sa] cb2d: the screen-space sprites (sun, clouds, coronas, particles; guest quads square in the 640x448 frame, so stretched
            // aspect / (4:3) in a wide view): squeezed about their own middle (the quad's, GSHwAnchorSprite). Untextured / render-target ones
            // and a non-square triangle pair are left to the renderer
            if (info.program == 0xcb2du)
            {
                g_seenCb2d.store(true, std::memory_order_relaxed);
                if (!g_sprites.load(std::memory_order_relaxed) || !info.tme || info.texIsRt || count != 3)
                    return GSHwAnchorNone;
                const float abx = xy[2] - xy[0], aby = xy[3] - xy[1], bcx = xy[4] - xy[2], bcy = xy[5] - xy[3];
                const float ab = std::sqrt(abx * abx + aby * aby), bc = std::sqrt(bcx * bcx + bcy * bcy);
                if (ab < 2.0f || bc < 2.0f || std::fabs(ab - bc) > 0.2f * std::max(ab, bc) || std::fabs(abx * bcx + aby * bcy) > 0.25f * ab * bc)
                    return GSHwAnchorNone; // not half of a (turned) square: left to the renderer
                if (g_log.load(std::memory_order_relaxed) > 0 && g_log.fetch_sub(1, std::memory_order_relaxed) > 0)
                    std::fprintf(stderr, "[sa-hud] sprite cb2d tex=%ux%u ztst=%u (%.0f,%.0f) (%.0f,%.0f) (%.0f,%.0f)\n", info.texW, info.texH, info.ztst, xy[0], xy[1],
                                 xy[2], xy[3], xy[4], xy[5]);
                return GSHwAnchorSprite;
            }
            // [sa] the program ids are the runtime's microcode fingerprints (ps2_runtime.cpp saProducerTag): if the HUD (a2f3) is being drawn and
            // no cb2d quad was ever seen, say so once - a different game build would otherwise silently lose the sprite squeeze
            if (info.program == 0xa2f3u && !g_seenCb2d.load(std::memory_order_relaxed) && g_nA2f3.fetch_add(1, std::memory_order_relaxed) == 60000u &&
                !g_seenCb2d.load(std::memory_order_relaxed))
                std::fprintf(stderr, "[sa-hud] warning: no cb2d (sprite) draw seen after 60000 HUD draws: the sprite squeeze (SA_SPRITE_SQUASH) is idle; check the VU1 fingerprint in ps2_runtime.cpp\n");
            if (info.program != 0xa2f3u && info.program != 0xcb88u) // PATH2 and anything else: the renderer's rule
            {
                if (g_log.load(std::memory_order_relaxed) > 0 && g_log.fetch_sub(1, std::memory_order_relaxed) > 0)
                    std::fprintf(stderr, "[sa-hud] other prog=%x ztst=%u tme=%u tex=%ux%u far=%u had3d=%u n=%u xy0=(%.0f,%.0f)\n", info.program, info.ztst,
                                 info.tme, info.texW, info.texH, info.zFar, info.had3d, count, xy[0], xy[1]);
                return GSHwAnchorNone;
            }
            float x0 = xy[0], x1 = xy[0], y0 = xy[1], y1 = xy[1];
            for (uint32_t k = 1; k < count; ++k)
            {
                x0 = std::min(x0, xy[2 * k]);
                x1 = std::max(x1, xy[2 * k]);
                y0 = std::min(y0, xy[2 * k + 1]);
                y1 = std::max(y1, xy[2 * k + 1]);
            }
            if (const uint16_t sc = scopeAnchor(info, x0, y0, x1, y1); sc != GSHwAnchorNone)
            {
                if (g_log.load(std::memory_order_relaxed) > 0 && g_log.fetch_sub(1, std::memory_order_relaxed) > 0)
                    std::fprintf(stderr, "[sa-hud] scope anchor=%02x bbox=(%.0f,%.0f)-(%.0f,%.0f)\n", sc, x0, y0, x1, y1);
                return sc;
            }
            // [sa] The sun and moon discs (glow, disc, mask: PATH1 0xa2f3, ZTST ALWAYS, z not at the far plane, drawn with the sky
            // before the frame's 3D) are placed for the wide view by sa_skysprites.cpp: kept out of the HUD / menu rules (they were
            // marked as a menu and squeezed, and their scissor clipped them at the middle 4:3). SA_SKY_SPRITES=0: as before.
            if (gtasa::skysprites::enabled() && !info.had3d && !info.zFar && info.ztst == 1u && !info.texIsRt)
            {
                if (g_log.load(std::memory_order_relaxed) > 0 && g_log.fetch_sub(1, std::memory_order_relaxed) > 0)
                    std::fprintf(stderr, "[sa-hud] keep(sky) tex=%ux%u n=%u bbox=(%.1f,%.1f)-(%.1f,%.1f)\n", info.texW, info.texH, count, x0, y0, x1, y1);
                return GSHwAnchorKeep;
            }
            // [sa] Coronas, the sun, lamp / headlight glows, lens-flare ghosts: depth-tested textured sprites at a real depth (the radar's map
            // tile is at the far plane). Their centre is projected right in the wide view, their size is in the guest's pixels and came out
            // aspect / (4:3) too wide: the renderer squeezes each about its own middle. SA_SPRITE_SQUASH=0 / `hud sprites 0`: as before.
            if (g_sprites.load(std::memory_order_relaxed) && info.ztst == 2u && info.tme && !info.zFar && !info.texIsRt)
            {
                if (g_log.load(std::memory_order_relaxed) > 0 && g_log.fetch_sub(1, std::memory_order_relaxed) > 0)
                    std::fprintf(stderr, "[sa-hud] sprite prog=%x tex=%ux%u had3d=%u n=%u bbox=(%.1f,%.1f)-(%.1f,%.1f) v0=(%.1f,%.1f) v1=(%.1f,%.1f) v2=(%.1f,%.1f)\n",
                                 info.program, info.texW, info.texH, info.had3d, count, x0, y0, x1, y1, xy[0], xy[1], xy[2], xy[3], count > 2 ? xy[4] : 0.0f,
                                 count > 2 ? xy[5] : 0.0f);
                return GSHwAnchorSprite;
            }
            uint16_t anchor = GSHwAnchorNone;
            const uint32_t el = elementOf(info, x0, y0, x1, y1, anchor);
            uint32_t hide = g_hide.load(std::memory_order_relaxed);
            if (!g_show.load(std::memory_order_relaxed))
                hide = ElAll;
            if (g_log.load(std::memory_order_relaxed) > 0 && g_log.fetch_sub(1, std::memory_order_relaxed) > 0)
                std::fprintf(stderr, "[sa-hud] prog=%x ztst=%u tme=%u tex=%ux%u far=%u had3d=%u n=%u bbox=(%.0f,%.0f)-(%.0f,%.0f) sc=(%u,%u)-(%u,%u) el=%s anchor=%02x\n",
                             info.program, info.ztst, info.tme, info.texW, info.texH, info.zFar, info.had3d, count, x0, y0, x1,
                             y1, info.scx0, info.scy0, info.scx1, info.scy1, elemName(el), anchor);
            // hiding: in-game frames only (3D drawn before the HUD), never the menu, never full-width fades
            const uint32_t need = el == ElOther ? ElAll : el; // 2D of unknown kind: only the whole-HUD hide takes it
            if (info.had3d && el != ElFull && el != ElNone && (hide & need) == need)
                return GSHwAnchorHide;
            // [sa] HUD layout: with a block off its PS2 place every block's draws get their corner's anchor and their own HUD part
            // (in-game frames only: the pause menu's map and texts are never moved)
            constexpr uint16_t kParts = GSHwAnchorPartRadar | GSHwAnchorPartCluster;
            const bool moved = g_moved.load(std::memory_order_relaxed);
            const bool edges = g_layout.load(std::memory_order_relaxed) == 2;
            if (moved && (anchor & kParts))
            {
                const int block = hudBlockOf(el);
                if (!info.had3d || block < 0)
                    anchor &= static_cast<uint16_t>(~kParts);
                else
                    return blockAnchor(block, edges || g_edge[block].load(std::memory_order_relaxed)); // Keep 4:3 / Stretch: about the middle (the renderer's rule) and its move
            }
            if (!edges)
                return GSHwAnchorNone; // Keep 4:3 / Stretch: the renderer's rule for the rest
            if (!info.had3d && el != ElFull)
                anchor |= GSHwAnchorMenu; // 2D without 3D: the menu, shown at 4:3 at once
            return anchor;
        }

        void refresh()
        {
            const bool need = g_enabled && (g_layout.load() == 2 || g_moved.load() || gtasa::skysprites::enabled() || g_scope.load() || g_sprites.load() || g_hide.load() != 0 || !g_show.load() || g_log.load() > 0);
            gsHwSetHudClassifierEx(need ? &classify : nullptr);
        }

        uint32_t parseList(const char *list)
        {
            uint32_t mask = 0;
            std::string s = list ? list : "";
            for (const std::string &tok : sa_util::splitParts(s, ", "))
                for (const Name &n : kNames)
                    if (tok == n.name)
                        mask |= n.bit;
            return mask;
        }
    }

    void setLayoutPreset(int preset) { g_preset = std::clamp(preset, 0, 2); }
    void setBlockCorner(int block, int corner)
    {
        if (block >= 0 && block < hudplace::kBlocks)
            g_setting[block] = std::clamp(corner, 0, 5);
    }

    void setCornerEdges(bool on) { g_cornerEdges = on; }

    void setSqueeze(float across, float down)
    {
        g_sx = across;
        g_sy = down;
    }

    void frame()
    {
        hudplace::Input in;
        int setting[hudplace::kBlocks];
        for (int b = 0; b < hudplace::kBlocks; ++b)
            setting[b] = g_setting[b].load(std::memory_order_relaxed);
        const int preset = g_preset.load(std::memory_order_relaxed);
        hudplace::resolveCorners(preset, touch::active() || touch::touchPrimary(), setting, in.corner);
        if (!g_layoutOn)
            for (int b = 0; b < hudplace::kBlocks; ++b)
                in.corner[b] = hudplace::ps2Corner(b);
        bool movedAny = false;
        for (int b = 0; b < hudplace::kBlocks; ++b)
            movedAny = movedAny || in.corner[b] != hudplace::ps2Corner(b);
        in.layout = g_layout.load(std::memory_order_relaxed);
        for (int b = 0; b < hudplace::kBlocks; ++b)
            in.edge[b] = g_layoutOn && g_cornerEdges.load(std::memory_order_relaxed) && setting[b] != hudplace::FromLayout;
        in.sx = g_sx.load(std::memory_order_relaxed);
        in.sy = g_sy.load(std::memory_order_relaxed);
        // the touch controls and the safe area, in the picture's 640x448 units
        touch::KeepOut ko;
        if (movedAny && touch::hudKeepOut(ko) && ko.picR > ko.picL + 1.0f && ko.picB > ko.picT + 1.0f)
        {
            const float kx = 640.0f / (ko.picR - ko.picL), ky = 448.0f / (ko.picB - ko.picT);
            auto toP = [&](float l, float t, float r, float b) {
                return hudplace::Rect{(l - ko.picL) * kx, (t - ko.picT) * ky, (r - ko.picL) * kx, (b - ko.picT) * ky};
            };
            in.allowed = toP(ko.safeL, ko.safeT, ko.safeR, ko.safeB);
            const float g = 6.0f * touch::uiUnit(); // about 1 mm between a control and the HUD
            for (const touch::KeepOut::Rect &b : ko.boxes)
            {
                const hudplace::Rect p = toP(b.l - g, b.t - g, b.r + g, b.b + g);
                if (hudplace::overlaps(p, {0.0f, 0.0f, 640.0f, 448.0f}))
                    in.keepOut.push_back(p);
            }
        }
        // only when something changed (the search is a few thousand box tests)
        static hudplace::Input last;
        static bool placed = false;
        auto same = [](const hudplace::Rect &a, const hudplace::Rect &b) { return a.l == b.l && a.t == b.t && a.r == b.r && a.b == b.b; };
        bool changed = !placed || in.layout != last.layout || in.sx != last.sx || in.sy != last.sy || !same(in.allowed, last.allowed) ||
                       in.keepOut.size() != last.keepOut.size();
        for (int b = 0; !changed && b < hudplace::kBlocks; ++b)
            changed = in.corner[b] != last.corner[b] || in.edge[b] != last.edge[b];
        for (size_t i = 0; !changed && i < in.keepOut.size(); ++i)
            changed = !same(in.keepOut[i], last.keepOut[i]);
        if (!changed)
            return;
        placed = true;
        last = in;
        const hudplace::Result r = hudplace::placeHud(in);
        // the parts: 0 the radar, 2..6 the blocks (blockAnchor); 1 (the whole cluster) is not used
        for (int b = 0; b < hudplace::kBlocks; ++b)
        {
            const hudplace::Part &p = r.part[b];
            const int part = b == hudplace::Radar ? 0 : b + 1;
            if (r.moved)
                gsHwSetHudPart(part, p.cx, p.cy, p.dx, p.dy, p.k);
            else
                gsHwSetHudPart(part, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
            g_corner[b] = in.corner[b];
            g_edge[b] = in.edge[b] && in.layout == 0;
        }
        if (g_moved.exchange(r.moved) != r.moved)
            refresh();
        static const char *const kNames[] = {"radar", "weapon", "bars", "clock", "money", "wanted"};
        static const char *const kCorners[] = {"-", "bl", "tr", "tl", "br", "tc"};
        std::string note = "moved=" + std::to_string(r.moved ? 1 : 0) + " preset=" + std::to_string(preset) + " layout=" + std::to_string(in.layout);
        char buf[160];
        std::snprintf(buf, sizeof buf, " squeeze=%.3f,%.3f keepout=%zu", in.sx, in.sy, in.keepOut.size());
        note += buf;
        for (int b = 0; b < hudplace::kBlocks; ++b)
        {
            const hudplace::Part &p = r.part[b];
            std::snprintf(buf, sizeof buf, " %s=%s:%.1f,%.1f,%.1f,%.1f:k%.2f%s", kNames[b], kCorners[in.corner[b]], p.box.l, p.box.t, p.box.r, p.box.b, p.k,
                          p.clear ? "" : ":blocked");
            note += buf;
        }
        for (const hudplace::Rect &k : in.keepOut) // the touch controls kept clear (P units), for "hud place"
        {
            std::snprintf(buf, sizeof buf, " ko=%.0f,%.0f,%.0f,%.0f", k.l, k.t, k.r, k.b);
            note += buf;
        }
        g_placeNote = note;
        std::fprintf(stderr, "[sa-hud] layout %s\n", note.c_str());
    }

    void setLayout(int layout)
    {
        g_layout = layout;
        refresh();
    }

    int layout() { return g_layout.load(std::memory_order_relaxed); }
    bool hudShown() { return g_show.load(std::memory_order_relaxed); }

    void setShow(bool show)
    {
        g_show = show;
        refresh();
    }

    void install()
    {
        g_hide = parseList(sa_env::rawValue("SA_HUD_HIDE"));
        if (const auto v = sa_env::optSet("SA_HUD_COOP"))
            g_coop = *v;
        if (const auto v = sa_env::optSet("SA_RADAR_GANG"))
            g_radarGang = *v;
        if (sa_env::isSet("SA_HUD_LOG"))
            g_log = sa_env::intOr("SA_HUD_LOG", 0);
        refresh();
        ps2control::addCommand("hud", [](const std::string &args, ps2control::Reply reply) {
            char verb[16] = {};
            char arg[96] = {};
            std::sscanf(args.c_str(), "%15s %95s", verb, arg);
            if (!std::strcmp(verb, "hide")) // hud hide radar,weapon | none
            {
                g_hide = parseList(arg);
                refresh();
                return reply("ok");
            }
            if (!std::strcmp(verb, "show"))
            {
                g_show = std::atoi(arg) != 0;
                refresh();
                return reply("ok");
            }
            if (!std::strcmp(verb, "scope")) // hud scope 0|1: the sniper scope's round / full-screen treatment (A/B)
            {
                g_scope = std::atoi(arg) != 0;
                refresh();
                return reply("ok");
            }
            if (!std::strcmp(verb, "sprites")) // hud sprites 0|1: corona-like sprites squeezed about their middle (A/B)
            {
                g_sprites = std::atoi(arg) != 0;
                refresh();
                return reply("ok");
            }
            if (!std::strcmp(verb, "coop")) // hud coop 0|1: the two-player rules (A/B)
            {
                g_coop = std::atoi(arg) != 0;
                return reply("ok");
            }
            if (!std::strcmp(verb, "radargang")) // hud radargang 0|1: the minimap's gang territory overlay moves with the radar (A/B)
            {
                g_radarGang = std::atoi(arg) != 0;
                return reply("ok");
            }
            if (!std::strcmp(verb, "corneredges")) // hud corneredges 0|1: corners chosen by hand at the picture's edges in Keep 4:3 (A/B)
            {
                g_cornerEdges = std::atoi(arg) != 0;
                return reply("ok");
            }
            if (!std::strcmp(verb, "place")) // hud place: where the minimap and the top-right block are (640x448 units of the picture)
                return reply("ok " + g_placeNote);
            if (!std::strcmp(verb, "log"))
            {
                g_log = std::atoi(arg);
                refresh();
                return reply("ok");
            }
            uint64_t classified = 0, hidden = 0;
            gsHwHudStats(classified, hidden); // since the last call
            char out[192];
            std::snprintf(out, sizeof(out), "ok layout=%d show=%d hide=%x enabled=%d coop=%d p2=%d classified=%llu hidden=%llu", g_layout.load(),
                          g_show.load() ? 1 : 0, g_hide.load(), g_enabled ? 1 : 0, g_coop.load() ? 1 : 0,
                          playerTwo() ? 1 : 0, static_cast<unsigned long long>(classified),
                          static_cast<unsigned long long>(hidden));
            reply(out);
        });
    }
}
