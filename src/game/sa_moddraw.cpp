// [sa] Host-side model drawer for PC-format mod models: see sa_moddraw.h.
#include "game/sa_ramview.h"
#include "game/sa_carlogic_ctl.h"
#include "util/clock.h" // sa_clock::nowNs
#include "game/sa_keygen.h" // the game's model key (CKeyGen)
#include "util/vec3.h" // sa_util::dist3 / dist3Sq
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "game/sa_moddraw.h"
#include "game/sa_addr.h" // [sa] game addresses (stage 4: the named constants of this file)
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)
#include "game/sa_framefix.h" // [sa] CARS9: stand-in pivots back to the disc's when a car mod goes off

#include "game/sa_mod_formats.h"
#include "game/sa_mods.h"
#include "game/sa_imgtxd.h" // [sa] dictionaries inside a mod's .img archive
#include "game/sa_texmod.h" // [sa] TXDFILL: discTextures
#include "game/sa_paintjobs.h"
#include "game/sa_pardraw.h"
#include "game/sa_pedpose.h" // [sa] PC peds posed with their own skeleton
#include "core/rw/rwpc.h"
#include "core/rw/teximage.h" // fitSide
#include "rhi/rhi.h" // maxTextureSide
#include "game/sa_vehfeat.h"
#include "game/sa_hle_vehicles.h" // [sa] CARSHINE: the car program's pass flags (ce54PassFlags)
#include "game/sa_gsreg.h" // one GS register through A+D (shared with sa_hle_vehicles)
#include "core/vu1/vu1_window.h" // [sa] the VU1 setup fold + VcsWorld constants (shared with sa_hle_world / sa_hle_vehicles)
#include "platform/memory.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_backend.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/ps2_chain_async.h"
#include "runtime/ps2_chain_mark.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_hle_survey.h"
#include "util/u8path.h" // u8 / pathOf: a path as UTF-8 text and back
#include "util/settings_rows.h" // [sa] PCLOOK: settings::Rows

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sa::moddraw
{
    namespace
    {
        using namespace core::rw::pc;
        using namespace ::gtasa::addr::worldrender::moddraw; // [sa] its game addresses: src/game/sa_addr.h
        using gtasa::mods::ModDisc;

        // a counter of the state lines (`moddraw`, `moddraw audit`) as printed: %llu of its value
        template <class T>
        unsigned long long ull(const std::atomic<T> &a) { return (unsigned long long)a.load(); }

        gtasa::RamPtr g_ram; // game/sa_ramview.h
        bool g_installed = false; // the chain hooks (game thread)
        std::atomic<bool> g_enabled{true};
        std::atomic<uint64_t> g_rearCoronasDropped{0}; // [sa] DOUBLELAMPS: counted in ownsRearLamps' callers ownsRearLamps
        std::atomic<bool> g_ownRearCoronas{sa_env::defaultOn("SA_MODDRAW_REARCORONA")}; // [sa] DOUBLELAMPS: SA_MODDRAW_REARCORONA=0 / `moddraw rearcorona off`: the game's rear coronas stay with a PC model's lamps
        std::atomic<bool> g_env{true};          // the environment-map pass (car paint shine)
        std::atomic<float> g_envStrength{0.15f}; // times the material's own coefficient
        std::atomic<bool> g_hide{true};         // console body parts the PC model has no counterpart for: not drawn
        bool g_log = false;
        bool g_pedMap = true;              // SA_MODDRAW_PEDS=0: skinned PC models mapped as before (one rigid part, rest pose)
        std::atomic<bool> g_peds{true};    // `moddraw peds off`: the console peds drawn instead (A/B while playing)
        // [sa] PC peds posed through sa_pedpose.h. SA_MODDRAW_PED_FIX / `moddraw pedfix off|on|own`:
        //   1 (on, default): the console bones' matrices, except slots that do not hold this ped's bone (not rigid against
        //     their parent bone, squashed): those bones in their rest pose under their parent, swung to their child;
        //     PC bones the console lacks in their rest pose under their parent
        //   2 (own): as 1, with the console bones' rotations at the PC model's own bone offsets (the PC game's proportions;
        //     a slot that reads rigid but holds another pose then moves the whole limb below it)
        //   0 (off): the console bones' matrices used whole, a PC bone with no console bone up its hierarchy: the PC ped not
        //     drawn, as before (models mapped only thanks to the rig stay posed by it)
        bool g_pedFixMap = true;
        std::atomic<int> g_pedFix{1};
        // [sa] PEDBROKEN: the console ped palette holds HAnim node k's matrix in VU1 slot k + 1 (slot 0 is not a bone: it never
        // changes while the 32 slots 1..32 of a 32-node ped change every frame; read at slot k, every bone whose previous node is
        // not its parent took that node's matrix: clavicles, right thigh, breasts, brows / jaw = the broken PC peds of
        // SA_MODDRAW_PED_PALBASE / `moddraw palbase N`: 1 (default), 0 = before.
        std::atomic<int> g_palBase{1};
        // [sa] PEDTPOSE: every bone with no console-posed bone above it posed (sa_pedpose.h everyTop: the 7 disc peds whose skin
        // does not use the pelvis, e.g. omori / hfori, walked in the T-pose with one leg). SA_MODDRAW_PED_TOPS=0 /
        // `moddraw pedtops off`: only the first, as before
        std::atomic<bool> g_pedTops{true};
        // [sa] console meshes several disc models share: drawn as the part of the car whose chassis they go with
        // (SA_MODDRAW_SHARED=0, `moddraw shared off`: as the first model found, as before)
        std::atomic<bool> g_shareFix{true};
        // [sa] world objects and buildings (map objects drawn by the building programs): SA_MODDRAW_WORLD=0 leaves them to the
        // console (their PC files are not drawn, a model-named PC dictionary is unmatched again); `worldobj off` / `on` while
        // playing
        bool g_worldMap = true;
        std::atomic<bool> g_world{true};

        int64_t nowMs() { return sa_clock::nowNs() / 1000000; } // util/clock.h (steady_clock ns, truncated to ms as before)

        uint64_t fnv(const void *p, size_t n, uint64_t h = 1469598103934665603ull)
        {
            const auto *b = static_cast<const uint8_t *>(p);
            for (size_t i = 0; i < n; ++i)
                h = (h ^ b[i]) * 1099511628211ull;
            return h;
        }

        // the standard material colour tags of vehicle models (CVehicleModelInfo): body colours and lights
        bool isTag(uint32_t rgb)
        {
            switch (rgb)
            {
            case 0x00FF3Cu: // 60,255,0 primary
            case 0xAF00FFu: // 255,0,175 secondary
            case 0xFFFF00u: // 0,255,255 tertiary
            case 0xFF00FFu: // 255,0,255 quaternary
            case 0x00AFFFu: // 255,175,0 left headlight
            case 0xC8FF00u: // 0,255,200 right headlight
            case 0x00FFB9u: // 185,255,0 left taillight
            case 0x003CFFu: // 255,60,0 right taillight
                return true;
            default:
                return false;
            }
        }
        bool isLightTag(uint32_t rgb) { return rgb == 0x00AFFFu || rgb == 0xC8FF00u || rgb == 0x00FFB9u || rgb == 0x003CFFu; }
        inline uint32_t rgbOf(const uint8_t *c) { return uint32_t(c[0]) | (uint32_t(c[1]) << 8) | (uint32_t(c[2]) << 16); }

        // [sa] vehicle features (sa_vehfeat.h): the lamp a PC material is, by its colour. The PC game's four light tags
        // (head / tail, left / right) and the extra tags PC car mods use for the other lamps (brake 184,255,0 / 255,59,0;
        // reverse 255,173,0 / 0,255,198; turn signals front 183,255,0 / 255,58,0, side 182 / 57, rear 181 / 56; fog
        // 255,174,0 / 0,255,199); emergency light segments are (255 - n, 0, 0), n = 0..15, in models that have several.
        enum Lamp : uint8_t
        {
            LAMP_NONE, LAMP_HEAD, LAMP_TAIL, LAMP_BRAKE, LAMP_REVERSE, LAMP_SIGNAL, LAMP_FOG, LAMP_SIREN, LAMP_TAXI
        };
        struct LampOf
        {
            Lamp lamp = LAMP_NONE;
            bool left = false;
            int siren = -1; // segment n
        };
        LampOf lampOf(const uint8_t *c, bool sirenModel)
        {
            const uint32_t rgb = rgbOf(c);
            switch (rgb)
            {
            case 0x00AFFFu: return {LAMP_HEAD, true};
            case 0xC8FF00u: return {LAMP_HEAD, false};
            case 0x00FFB9u: return {LAMP_TAIL, true};
            case 0x003CFFu: return {LAMP_TAIL, false};
            case 0x00FFB8u: return {LAMP_BRAKE, true};
            case 0x003BFFu: return {LAMP_BRAKE, false};
            case 0x00ADFFu: return {LAMP_REVERSE, true};
            case 0xC6FF00u: return {LAMP_REVERSE, false};
            case 0x00FFB7u: case 0x00FFB6u: case 0x00FFB5u: return {LAMP_SIGNAL, true};
            case 0x003AFFu: case 0x0039FFu: case 0x0038FFu: return {LAMP_SIGNAL, false};
            case 0x00AEFFu: return {LAMP_FOG, true};
            case 0xC7FF00u: return {LAMP_FOG, false};
            default: break;
            }
            if (sirenModel && c[1] == 0 && c[2] == 0 && c[0] >= 240)
                return {LAMP_SIREN, false, 255 - c[0]};
            return {};
        }
        bool isSirenColour(const uint8_t *c) { return c[1] == 0 && c[2] == 0 && c[0] >= 240; }
        // a lamp dummy by frame name (cars without lamp materials): the glow goes there
        LampOf lampOfFrame(const std::string &n, float x)
        {
            auto has = [&](const char *p) { return n.rfind(p, 0) == 0; };
            LampOf l;
            l.left = x < 0.0f;
            if (has("indicator_") || has("turnl_"))
                l.lamp = LAMP_SIGNAL;
            else if (has("breaklight") || has("breakl_") || has("brakelight"))
                l.lamp = LAMP_BRAKE;
            else if (has("revlight") || has("revl_") || has("reversinglight"))
                l.lamp = LAMP_REVERSE;
            else if (has("light_em"))
            {
                l.lamp = LAMP_SIREN;
                l.siren = std::max(0, std::atoi(n.c_str() + 8) - 1);
            }
            return l;
        }

        // signature of a mesh packet: its DMA tags' codes (not their addresses) and the first bytes of each tag's data, along the
        // packet's tag chain (up to 8 tags; `_ok` / `_dam` parts often start with the same vertices). `relative`: REF addresses
        // are qword offsets from the packet start (the disc file), else absolute guest addresses
        bool signature(const uint8_t *pkt, size_t pktBytes, bool relative, uint64_t &out)
        {
            uint64_t h = 1469598103934665603ull;
            size_t at = 0;
            int tags = 0;
            bool hashed = false; // (a packet of one RET tag: a weapon's whole mesh after its tag)
            for (; tags < 8; ++tags)
            {
                if (at + 16 > pktBytes)
                    break;
                const uint8_t *t = pkt + at;
                uint32_t lo, addr;
                uint64_t vif;
                std::memcpy(&lo, t, 4);
                std::memcpy(&addr, t + 4, 4);
                std::memcpy(&vif, t + 8, 8);
                const uint32_t id = (lo >> 28) & 7u, qwc = lo & 0xFFFFu;
                // REF (3): the data elsewhere; CNT (1) / RET (6): the data follows the tag (packets without pointers)
                if (id != 3u && id != 1u && id != 6u)
                    return false;
                if (tags == 0 && qwc == 0u)
                    return false;
                const size_t n = std::min<size_t>(size_t(qwc) * 16u, 256u);
                const uint8_t *data = nullptr;
                if (id != 3u)
                {
                    if (at + 16 + n > pktBytes) return false;
                    data = t + 16;
                }
                else if (relative)
                {
                    const size_t o = size_t(addr) * 16u;
                    if (o + n > pktBytes) return false;
                    data = pkt + o;
                }
                else
                {
                    const uint32_t a = addr & PS2_RAM_MASK;
                    if (!g_ram || size_t(a) + n > PS2_RAM_SIZE) return false;
                    data = g_ram + a;
                }
                h = fnv(&lo, 4, h);
                h = fnv(&vif, 8, h);
                h = fnv(data, n, h);
                hashed = true;
                if (id == 6u)
                    break;
                at += 16 + (id == 1u ? size_t(qwc) * 16u : 0u);
            }
            out = h;
            return hashed;
        }

        // [sa] the vertex format of a console mesh packet's first UNPACK (its positions): VIF vn / vl (cmd & 0xF), -1 none found.
        // The building pipelines store positions as 16-bit integers (V3-16 9, V4-16 13); vehicles, peds and weapons as floats
        int firstUnpackFormat(const std::vector<uint8_t> &pkt)
        {
            if (pkt.size() < 16)
                return -1;
            uint32_t lo, addr;
            std::memcpy(&lo, pkt.data(), 4);
            std::memcpy(&addr, pkt.data() + 4, 4);
            const uint32_t id = (lo >> 28) & 7u, qwc = lo & 0xFFFFu;
            // the VIF stream: the tag's upper two words, then its data (after the tag, or at a REF's packet offset)
            std::vector<uint32_t> w(2);
            std::memcpy(w.data(), pkt.data() + 8, 8);
            size_t from = id == 3u ? size_t(addr) * 16u : 16u;
            const size_t n = std::min<size_t>(size_t(qwc) * 16u, 4096u);
            if (id != 1u && id != 3u && id != 6u)
                return -1;
            if (from + n > pkt.size())
                return -1;
            const size_t base = w.size();
            w.resize(base + n / 4);
            std::memcpy(w.data() + base, pkt.data() + from, n & ~size_t(3));
            for (size_t i = 0; i < w.size();)
            {
                const uint32_t code = w[i++];
                const uint32_t cmd = (code >> 24) & 0x7Fu;
                if ((cmd & 0x60u) == 0x60u)
                    return static_cast<int>(cmd & 0x0Fu);
                switch (cmd)
                {
                case 0x20: i += 1; break;                                         // STMASK
                case 0x30: case 0x31: i += 4; break;                              // STROW / STCOL
                case 0x4A: i += size_t(((code >> 16) & 0xFFu) ? ((code >> 16) & 0xFFu) : 256u) * 2u; break; // MPG
                case 0x50: case 0x51: i += size_t((code & 0xFFFFu) ? (code & 0xFFFFu) : 65536u) * 4u; break; // DIRECT(HL)
                default: break;
                }
            }
            return -1;
        }

        std::shared_ptr<const std::vector<uint8_t>> fileBytes(const ModDisc::PcFile &f)
        {
            if (f.data)
                return f.data;
            auto d = std::make_shared<std::vector<uint8_t>>();
            if (!sa::imgtxd::readFileOrRange(f.path, f.offset, f.length, sa::imgtxd::kFormatMax, *d))
                return nullptr;
            return d;
        }

        // ---- textures --------------------------------------------------------------------------------------------
        struct TexRef
        {
            uint64_t key = 0;
            bool alpha = false;
            float lum = -1.0f; // [sa] mean luminance (0..1) of the opaque pixels, -1 unknown (adaptive vehicle light)
        };
        std::atomic<uint32_t> g_texId{1};
        std::atomic<int64_t> g_texBytes{0}; // registered host texture bytes of loaded models (diagnostics)

        // [sa] host memory: a texture read from a PC dictionary file keeps no CPU pixels once the renderer has it on the GPU
        // (the renderer drops them, gsHwRegisterHostTextureReloadable); the file + name are kept so a reload can decode just
        // that texture again (anisotropic filtering toggled, ...). SA_HOST_TEX_DROP=0 keeps the pixels as before.
        struct ReloadSrc
        {
            ModDisc::PcFile file;
            std::string name;
            uint64_t hash = 0; // SA_HOST_TEX_VERIFY=1: FNV-1a of the pixels made at load; a reload must make the same
        };
        std::mutex g_reloadMutex;
        std::unordered_map<uint64_t, ReloadSrc> g_reload; // key -> source (under g_reloadMutex; erased before the key is released)
        std::atomic<uint64_t> g_reloadsDone{0}, g_reloadsFailed{0}, g_reloadsMismatch{0};
        const bool g_verifyReload = sa_env::is1("SA_HOST_TEX_VERIFY");
        uint64_t hashPixels(const std::vector<uint32_t> &px)
        {
            uint64_t h = 1469598103934665603ull;
            for (uint32_t v : px)
                h = (h ^ v) * 1099511628211ull;
            return h;
        }

        void scaleAlphaToPs2(std::vector<uint32_t> &px) // alpha into the PS2's 0..128 scale
        {
            for (uint32_t &v : px)
                v = (v & 0x00FFFFFFu) | (((((v >> 24) * 128u) + 127u) / 255u) << 24);
        }

        TexRef registerTexture(uint32_t w, uint32_t h, std::vector<uint32_t> rgba, bool alpha, const ModDisc::PcFile *src = nullptr,
                               const std::string &name = std::string())
        {
            core::rw::teximage::fitSide(w, h, rgba, rhi::maxTextureSide()); // [sa] a picture bigger than the graphics chip takes
            auto px = std::make_shared<std::vector<uint32_t>>(std::move(rgba));
            double lumSum = 0;
            uint64_t lumN = 0;
            const size_t step = std::max<size_t>(1, px->size() / 65536);
            for (size_t i = 0; i < px->size(); i += step)
            {
                const uint32_t v = (*px)[i];
                if ((v >> 24) < 128u)
                    continue;
                lumSum += 0.299 * double(v & 0xFFu) + 0.587 * double((v >> 8) & 0xFFu) + 0.114 * double((v >> 16) & 0xFFu);
                ++lumN;
            }
            scaleAlphaToPs2(*px);
            const uint64_t key = (0xF2ull << 56) | g_texId.fetch_add(1);
            if (src && !name.empty())
            {
                {
                    std::lock_guard<std::mutex> lock(g_reloadMutex);
                    g_reload[key] = ReloadSrc{*src, name, g_verifyReload ? hashPixels(*px) : 0};
                }
                gsHwRegisterHostTextureReloadable(key, w, h, px);
            }
            else
                gsHwRegisterHostTexture(key, w, h, px);
            TexRef r{key, alpha};
            r.lum = lumN ? float(lumSum / double(lumN) / 255.0) : -1.0f;
            return r;
        }

        // [sa] PLATETEX: a PC car's "carplate" material drew the drawer's made-up plate (no text), or a mod vehicle.txd's blank one.
        // The game writes each car's plate (its text, a script's plate too) into a 64 x 16 texture of its own (CVehicle +0x5C4:
        // the RwTexture; its raster's upload packet holds the pixels, RGBA 5551). That picture is now made a host texture (one per
        // plate text, shared by the cars with the same) and drawn on the PC material, on the city's plate back of the PC vehicle.txd
        // when one is installed (plateback1..3, the back the console car has: its model's plate type, else the map region's).
        // The console game gives the cars of a model one plate (CVehicle 0x168D60: its own texture only for a script's text), so
        // these do too. A car without one: as before.
        // SA_MODDRAW_PLATETEX=0 / `moddraw platetex off`: the made-up plate
        std::atomic<bool> g_plateTex{sa_env::defaultOn("SA_MODDRAW_PLATETEX")};
        std::atomic<uint64_t> g_plateDraws{0}, g_plateMade{0}, g_plateBad{0};
        // [sa] PLATETEX: the PC vehicle.txd's plate backs (plateback1..3: San Fierro, Las Venturas, Los Santos), kPlateW x kPlateH,
        // set by sharedDict (empty: no PC vehicle.txd); g_plateBackGen changes with them
        constexpr uint32_t kPlateW = 128, kPlateH = 64;
        std::array<std::vector<uint32_t>, 3> g_plateBacks; // (g_plateMutex)
        uint64_t g_plateBackGen = 0;
        // [sa] PLATETEX: the host texture of the plate the game wrote for the car at guest address `car` (0: none / not a plate
        // picture this reads). The raster (RwTexture +0) is 64 x 16, 16 bits; its upload packet (raster +0x24) carries the
        // pixels behind the image GIF tag, in rows, RGBA 5551. Keyed by the pixels: a plate seen before costs one hash.
        struct PlateTex
        {
            uint64_t key = 0;
            bool alpha = false;
            uint64_t used = 0;
        };
        std::mutex g_plateMutex;
        std::unordered_map<uint64_t, PlateTex> g_plates; // pixel hash -> texture (g_plateMutex)
        uint64_t g_plateClock = 0;
        constexpr size_t kMaxPlates = 128; // 4 KB (plain) or 32 KB (on a plate back) each on the GPU
        uint64_t plateTexture(uint32_t car, int model, bool &alpha)
        {
            auto rd = [](uint32_t a) {
                uint32_t v = 0;
                if (g_ram && uint64_t(a) + 4u <= PS2_RAM_SIZE)
                    std::memcpy(&v, g_ram + a, 4);
                return v;
            };
            const uint32_t tex = car ? rd(car + ::gtasa::addr::kVehPlateTexture) : 0u, ras = tex ? rd(tex) : 0u;
            if (!ras)
                return 0;
            constexpr uint32_t kW = 64, kH = 16, kBytes = kW * kH * 2;
            constexpr uint32_t kSearch = 0x200u; // the picture's GIF tag: inline (+0xB0) or after a DMA REF to +0xC0 and its registers (+0x110)
            const uint32_t pkt = rd(ras + 0x24u);
            if (rd(ras + 12u) != kW || rd(ras + 16u) != kH || rd(ras + 20u) != 16u || !pkt || uint64_t(pkt) + kSearch + 16u + kBytes > PS2_RAM_SIZE)
            {
                g_plateBad.fetch_add(1, std::memory_order_relaxed);
                return 0;
            }
            const uint8_t *data = nullptr;
            for (uint32_t q = 0; q < kSearch && !data; q += 16u)
            {
                uint64_t lo;
                std::memcpy(&lo, g_ram + pkt + q, 8);
                if (((lo >> 58) & 3u) == 2u && (lo & 0x7FFFu) * 16u == kBytes) // FLG IMAGE, NLOOP = the picture
                    data = g_ram + pkt + q + 16u;
            }
            if (!data)
            {
                g_plateBad.fetch_add(1, std::memory_order_relaxed);
                return 0;
            }
            uint8_t copy[kBytes];
            std::memcpy(copy, data, kBytes);
            // the plate back the console car has: its model's plate type, or the one of the map region (as the game picks it)
            int design = -1;
            if (model >= 0 && uint32_t(model) < ::gtasa::wideids::kModelSlots)
                if (const uint32_t mi = rd(::gtasa::wideids::kModelInfoPtrs + 4u * uint32_t(model)); mi && uint64_t(mi) + 0x40u <= PS2_RAM_SIZE)
                {
                    design = g_ram[mi + ::gtasa::addr::kMiPlateType];
                    if (design == 255)
                    {
                        int16_t region;
                        std::memcpy(&region, g_ram + ::gtasa::addr::kPlateRegion, 2);
                        design = region == 1 ? 2 : (region == 3 || region == 4) ? 1 : 0;
                    }
                    if (design > 2)
                        design = -1;
                }
            std::lock_guard<std::mutex> lock(g_plateMutex);
            const bool back = design >= 0 && !g_plateBacks[size_t(design)].empty();
            const uint64_t h = fnv(copy, kBytes, back ? (g_plateBackGen * 4u + uint64_t(design) + 1u) * 0x9E3779B97F4A7C15ull : 1469598103934665603ull);
            if (auto it = g_plates.find(h); it != g_plates.end())
            {
                it->second.used = ++g_plateClock;
                alpha = it->second.alpha;
                return it->second.key;
            }
            std::vector<uint32_t> px(kW * kH);
            bool see = false;
            for (uint32_t i = 0; i < kW * kH; ++i)
            {
                const uint32_t v = uint32_t(copy[i * 2]) | (uint32_t(copy[i * 2 + 1]) << 8);
                const auto c8 = [](uint32_t c) { return (c << 3) | (c >> 2); };
                const bool a = (v & 0x8000u) != 0;
                see |= !a;
                px[i] = c8(v & 31u) | (c8((v >> 5) & 31u) << 8) | (c8((v >> 10) & 31u) << 16) | (a ? 0xFF000000u : 0u);
            }
            uint32_t outW = kW, outH = kH;
            if (back)
            {
                // as the PC game's plate: the city's plate back with the text below its heading. The console picture is the
                // text on a plain plate colour (its most common colour): each texel darker than that lays the text colour (its
                // darkest texel) over the back by how much darker it is
                const auto lum = [](uint32_t c) { return 0.299f * float(c & 0xFFu) + 0.587f * float((c >> 8) & 0xFFu) + 0.114f * float((c >> 16) & 0xFFu); };
                std::unordered_map<uint32_t, int> count;
                uint32_t plain = px[0], ink = px[0];
                int best = 0;
                for (uint32_t c : px)
                {
                    if (++count[c] > best)
                        best = count[c], plain = c;
                    if (lum(c) < lum(ink))
                        ink = c;
                }
                const float lp = lum(plain), li = lum(ink);
                std::vector<uint32_t> out = g_plateBacks[size_t(design)];
                constexpr uint32_t x0 = 8, x1 = kPlateW - 8, y0 = 24, y1 = kPlateH - 6; // the text box on the back
                for (uint32_t y = y0; y < y1; ++y)
                    for (uint32_t x = x0; x < x1; ++x)
                    {
                        const uint32_t sx = std::min(kW - 1, (x - x0) * kW / (x1 - x0)), sy = std::min(kH - 1, (y - y0) * kH / (y1 - y0));
                        const float w = lp > li + 1.0f ? std::clamp((lp - lum(px[sy * kW + sx])) / (lp - li), 0.0f, 1.0f) : 0.0f;
                        uint32_t &o = out[size_t(y) * kPlateW + x];
                        uint32_t r = 0;
                        for (int c = 0; c < 3; ++c)
                        {
                            const float bv = float((o >> (8 * c)) & 0xFFu), iv = float((ink >> (8 * c)) & 0xFFu);
                            r |= uint32_t(std::lround(bv + (iv - bv) * w)) << (8 * c);
                        }
                        o = r | (o & 0xFF000000u);
                    }
                px = std::move(out);
                outW = kPlateW;
                outH = kPlateH;
                see = false;
                for (uint32_t c : px)
                    see |= (c >> 24) < 255u;
            }
            if (g_plates.size() >= kMaxPlates)
            {
                auto old = g_plates.begin();
                for (auto it = g_plates.begin(); it != g_plates.end(); ++it)
                    if (it->second.used < old->second.used)
                        old = it;
                gsHwReleaseHost({old->second.key}, {});
                g_plates.erase(old);
            }
            const TexRef r = registerTexture(outW, outH, std::move(px), see);
            g_plates[h] = PlateTex{r.key, see, ++g_plateClock};
            g_plateMade.fetch_add(1, std::memory_order_relaxed);
            alpha = see;
            return r.key;
        }

        // a set of host textures owned together (released from the renderer with the last user)
        struct TexDict
        {
            std::unordered_map<std::string, TexRef> map;
            std::vector<uint64_t> keys;
            int64_t bytes = 0;
            void add(const std::string &name, Texture &t, const ModDisc::PcFile *src = nullptr)
            {
                if (map.count(name))
                    return;
                bytes += int64_t(t.width) * t.height * 4;
                const TexRef r = registerTexture(t.width, t.height, std::move(t.rgba), t.hasAlpha, src, t.name);
                map[name] = r;
                keys.push_back(r.key);
            }
            ~TexDict()
            {
                g_texBytes -= bytes;
                if (!keys.empty())
                {
                    {
                        std::lock_guard<std::mutex> lock(g_reloadMutex); // a reload in flight must not register a released key
                        for (uint64_t k : keys)
                            g_reload.erase(k);
                    }
                    gsHwReleaseHost(keys, {});
                }
            }
        };

        // Fallbacks for the PC game's shared vehicle dictionary (models/generic/vehicle.txd) when no mod ships it in PC form:
        // small made-up textures, so plates, lights, tyres and chrome are not drawn as flat white
        void addFallbackTextures(TexDict &d)
        {
            auto make = [&](const char *name, uint32_t w, uint32_t h, auto fn) {
                if (d.map.count(name))
                    return;
                Texture t;
                t.name = name;
                t.width = w;
                t.height = h;
                t.rgba.resize(size_t(w) * h);
                for (uint32_t y = 0; y < h; ++y)
                    for (uint32_t x = 0; x < w; ++x)
                        t.rgba[size_t(y) * w + x] = fn(x, y);
                d.add(name, t);
            };
            auto rgb = [](int r, int g, int b) { return uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | 0xFF000000u; };
            const auto lens = [&](uint32_t x, uint32_t y, int base) {
                const float dx = (x - 15.5f) / 16.0f, dy = (y - 15.5f) / 16.0f;
                const int v = std::clamp(int(base + 40.0f * (1.0f - std::sqrt(dx * dx + dy * dy))), 0, 255);
                return rgb(v, v, v);
            };
            make("vehiclelights128", 32, 32, [&](uint32_t x, uint32_t y) { return lens(x, y, 200); });
            make("vehiclelightson128", 32, 32, [&](uint32_t x, uint32_t y) { return lens(x, y, 230); });
            const auto plate = [&](uint32_t x, uint32_t y) {
                if (x < 2 || x > 61 || y < 2 || y > 29)
                    return rgb(40, 40, 40);
                if (y >= 10 && y <= 22 && x >= 8 && x <= 56 && ((x - 8) % 7) < 5)
                    return rgb(30, 30, 60);
                return rgb(235, 235, 225);
            };
            make("carplate", 64, 32, plate);
            make("carpback", 64, 32, [&](uint32_t x, uint32_t y) { return (x < 2 || x > 61 || y < 2 || y > 29) ? rgb(40, 40, 40) : rgb(220, 220, 210); });
            make("vehiclegeneric256", 16, 16, [&](uint32_t, uint32_t) { return rgb(200, 200, 200); });
            make("vehiclegrunge256", 16, 16, [&](uint32_t, uint32_t) { return rgb(225, 225, 225); });
            make("vehicletyres128", 32, 32, [&](uint32_t x, uint32_t) { return ((x / 4) & 1) ? rgb(38, 38, 38) : rgb(52, 52, 52); });
            make("vehiclespecdot64", 32, 32, [&](uint32_t x, uint32_t y) { return lens(x, y, 0); });
            make("vehicleenvmap128", 64, 64, [&](uint32_t, uint32_t y) {
                const float t = y / 63.0f; // sky above, a dark horizon band, ground below
                if (t < 0.5f)
                    return rgb(int(150 + 90 * t), int(170 + 70 * t), int(200 + 40 * t));
                if (t < 0.56f)
                    return rgb(60, 60, 60);
                return rgb(90, 85, 80);
            });
        }

        // The reload of a dropped texture: asked for by the renderer's GS thread (the hook only queues), done on its own thread
        // (a file read + one texture decoded), registered under the same key. The guest thread is never involved; the draw that
        // needs the texture is skipped by the renderer until it is back.
        std::mutex g_rlMutex;
        std::condition_variable g_rlCv;
        std::deque<uint64_t> g_rlQueue;
        bool g_rlStarted = false;

        void reloadWorker()
        {
            for (;;)
            {
                uint64_t key;
                {
                    std::unique_lock<std::mutex> lock(g_rlMutex);
                    g_rlCv.wait(lock, [] { return !g_rlQueue.empty(); });
                    key = g_rlQueue.front();
                    g_rlQueue.pop_front();
                }
                ReloadSrc src;
                {
                    std::lock_guard<std::mutex> lock(g_reloadMutex);
                    const auto it = g_reload.find(key);
                    if (it == g_reload.end())
                        continue; // released meanwhile
                    src = it->second;
                }
                bool ok = false;
                try
                {
                    const auto bytes = fileBytes(src.file);
                    std::vector<Texture> ts;
                    std::string err;
                    const std::unordered_set<std::string> only{src.name};
                    if (bytes && parseTxd(bytes->data(), bytes->size(), ts, err, nullptr, &only) && !ts.empty())
                    {
                        core::rw::teximage::fitSide(ts[0].width, ts[0].height, ts[0].rgba, rhi::maxTextureSide());
                        scaleAlphaToPs2(ts[0].rgba);
                        if (g_verifyReload && hashPixels(ts[0].rgba) != src.hash)
                            ++g_reloadsMismatch;
                        const uint32_t w = ts[0].width, h = ts[0].height;
                        auto px = std::make_shared<std::vector<uint32_t>>(std::move(ts[0].rgba));
                        std::lock_guard<std::mutex> lock(g_reloadMutex);
                        if (g_reload.count(key)) // still wanted: registered under the lock the release waits for
                            gsHwRegisterHostTextureReloadable(key, w, h, px);
                        ok = true;
                    }
                }
                catch (const std::exception &)
                {
                }
                if (ok)
                    ++g_reloadsDone;
                else
                {
                    if (++g_reloadsFailed == 1)
                        std::fprintf(stderr, "[moddraw] a dropped texture could not be read again (%s / %s): its draws stay skipped\n",
                                     sa_util::u8(src.file.path).c_str(), src.name.c_str());
                }
            }
        }

        void reloadHook(uint64_t key) // GS stage thread: must not block
        {
            std::lock_guard<std::mutex> lock(g_rlMutex);
            if (!g_rlStarted)
            {
                g_rlStarted = true;
                std::thread(reloadWorker).detach();
            }
            g_rlQueue.push_back(key);
            g_rlCv.notify_one();
        }

        // the shared dictionary: the mods' PC vehicle.txd (when one is installed), then the fallbacks
        std::mutex g_sharedMutex;
        std::shared_ptr<TexDict> g_shared;
        std::string g_sharedId;
        std::string g_sharedNote;

        std::shared_ptr<TexDict> sharedDict(const std::unordered_map<std::string, ModDisc::PcFile> &pcs)
        {
            std::string id = "none";
            const ModDisc::PcFile *src = nullptr;
            if (auto it = pcs.find("vehicle.txd"); it != pcs.end())
            {
                src = &it->second;
                id = src->id() + "|" + std::to_string(src->stamp);
            }
            // [sa] paintjobs: a PC vehshare.txd (the shared dictionary under its other name) adds its textures to it
            const ModDisc::PcFile *share = nullptr;
            if (auto it = pcs.find("vehshare.txd"); it != pcs.end() && sa::paintjobs::on())
            {
                share = &it->second;
                id += "|" + share->id() + "|" + std::to_string(share->stamp);
            }
            std::lock_guard<std::mutex> lock(g_sharedMutex);
            if (g_shared && g_sharedId == id)
                return g_shared;
            auto d = std::make_shared<TexDict>();
            g_sharedNote = "fallback textures only";
            const auto keepPlateBacks = [](const std::vector<Texture> &ts) // [sa] PLATETEX: the plate backs, for the plates the drawer makes
            {
                std::array<std::vector<uint32_t>, 3> backs;
                for (const auto &t : ts)
                    for (int i = 0; i < 3; ++i)
                        if (t.name == "plateback" + std::to_string(i + 1) && t.width && t.height && t.rgba.size() == size_t(t.width) * t.height)
                        {
                            core::rw::teximage::Image in, out;
                            in.width = t.width;
                            in.height = t.height;
                            in.rgba = t.rgba;
                            core::rw::teximage::resample(in, kPlateW, kPlateH, out);
                            backs[size_t(i)] = std::move(out.rgba);
                        }
                std::lock_guard<std::mutex> pl(g_plateMutex);
                g_plateBacks = std::move(backs);
                ++g_plateBackGen;
            };
            {
                std::lock_guard<std::mutex> pl(g_plateMutex); // [sa] PLATETEX: no plate backs unless this dictionary has them
                g_plateBacks = {};
                ++g_plateBackGen;
            }
            if (src)
            {
                std::vector<Texture> ts;
                std::string err;
                const auto bytes = fileBytes(*src);
                if (bytes && parseTxd(bytes->data(), bytes->size(), ts, err))
                {
                    keepPlateBacks(ts);
                    for (auto &t : ts)
                        d->add(t.name, t, src);
                    g_sharedNote = "vehicle.txd of " + src->mod + " (" + std::to_string(ts.size()) + " textures) + fallbacks";
                }
                else
                    g_sharedNote = "vehicle.txd of " + src->mod + " not readable (" + err + "): fallback textures only";
            }
            if (share)
            {
                std::vector<Texture> ts;
                std::string err;
                const auto bytes = fileBytes(*share);
                if (bytes && parseTxd(bytes->data(), bytes->size(), ts, err))
                {
                    for (auto &t : ts)
                        d->add(t.name, t, share);
                    g_sharedNote += " + vehshare.txd of " + share->mod + " (" + std::to_string(ts.size()) + " textures)";
                }
            }
            // [sa] DISCVEH: the player's disc has the shared dictionary too (MODELS/GENERIC/VEHICLE.TXD, the same names and layouts): its
            // pictures stand in for what the mods do not bring, the made-up ones only for what is left. Not its env map: the env pass is
            // tuned to the PC's or the drawer's own sky. SA_MODDRAW_DISCVEH=0: made-up pictures, as before
            if (static const bool discVeh = sa_env::defaultOn("SA_MODDRAW_DISCVEH"); discVeh)
                if (const ModDisc *mods = gtasa::mods::current())
                {
                    std::vector<Texture> ts;
                    if (sa::texmod::discTextures(*mods, "MODELS/GENERIC/VEHICLE.TXD", {}, ts))
                    {
                        if (!src)
                            keepPlateBacks(ts);
                        size_t n = 0;
                        for (auto &t : ts)
                            if (const std::string name = t.name; name != "vehicleenvmap128" && !d->map.count(name))
                                d->add(name, t), ++n;
                        g_sharedNote += " + " + std::to_string(n) + " of the disc's vehicle.txd";
                    }
                }
            addFallbackTextures(*d);
            g_texBytes += d->bytes;
            g_shared = d;
            g_sharedId = id;
            return d;
        }

        // ---- models ----------------------------------------------------------------------------------------------
        // one PC geometry mesh, ready for the renderer: 48-byte VcsLit vertices (in the console atomic's object space), a strip
        struct DrawMesh
        {
            uint64_t key = 0;
            std::vector<float> verts; // 12 floats per vertex
            uint32_t count = 0;
            uint32_t material = 0;
            int geometry = 0; // the PC geometry (materials)
            LampOf lamp;      // [sa] vehicle features: the lamp its material is
            bool steer = false;                    // [sa] a steering wheel part: turned about its frame's y axis
            float pivot[3] = {0, 0, 0}, axis[3] = {0, 1, 0}, steerFactor = 1.0f; // (in the geometry's vertex space)
            // [sa] world objects: floats 9 / 10 of each vertex hold its day / night colour (RGBA bytes); `dn`: they differ
            bool dn = false;
            // [sa] distance LOD: the bounding sphere of the mesh in the geometry's vertex space (see g_lod)
            float center[3] = {0, 0, 0}, radius = 0.0f;
        };
        // [sa] vehicle features: a glow sprite on a lamp (the centre of its lamp material, or a lamp dummy), in the console
        // geometry's PC vertex space
        struct Glow
        {
            LampOf lamp;
            float pos[3] = {0, 0, 0};
            float radius = 0.2f;
        };

        struct Part // a PC atomic drawn with a console atomic
        {
            int pcAtomic = -1;
            Mat correction; // its vertices into the geometry's vertex space (GeomMap::pcRef)
        };
        struct GeomMap // a console geometry: drawn as PC atomics (the one of its frame name, and PC atomics no console part
        {              // has - an interior, extra glass - whose frame hangs below it), hidden, or left to the game
            int pcAtomic = -1;
            std::vector<Part> parts;
            bool hide = false;        // a console part the PC model has no counterpart for
            bool sharedWheel = false; // the console "wheel" the game draws at every wheel dummy
            Mat ps2Ltm, pcRef;        // rest poses (relative to the clump root): the console part's frame, the PC vertex space
            Mat fallback;             // console part space -> PC vertex space when no chassis is drawn to place it against
            bool wheelConv = false;   // [sa] wheelpc: a shared wheel whose PC frame hangs below a wheel dummy
            Mat wheelLocalInv;        // [sa] wheelpc: inverse of the PC "wheel" frame's local matrix (the PC game ignores it)
            std::vector<int> instances; // [sa] WHEELZ bogies: extra geometry entries, further rest poses the game draws this geometry at
            float spin[3] = {0, 0, 0}; // [sa] a bike wheel whose mesh is not centred on its frame: the mesh's centre, turned about
        };
        struct WheelDummy
        {
            Mat ps2, pc; // rest poses of wheel_lf_dummy ... in both models (pc = ps2 when the PC model has none)
            int geom = -1; // a PC model with a wheel of its own per dummy (wheel_lf ...): its extra geometry entry
            Mat pcParentLin; // [sa] wheelpc: the linear part (no translation) of the PC dummy's parent frame (scalerf, wscale_rf ...)
            bool ownOnce = false; // [sa] a corner mesh beside the shared wheel (below): drawn once, not again as the inner of a double wheel
            bool pcLacks = false; // [sa] multiwheel: the PC file has no frame of this name while it has other wheel dummies (no wheel drawn here)
        };
        struct SlotDef
        {
            int geom = 0, mesh = 0, numMeshes = 0;
            uint64_t sig = 0;
            uint32_t tag = 0;
            uint8_t matColor[4] = {255, 255, 255, 255};
            bool hide = false;
            bool ped = false;
        };

        // A skinned PC model (a ped) drawn with the console ped's bones. The game uploads, per ped atomic, one matrix per bone
        // of its skeleton to the VU1 (the palette at data[716 + 4 * node index]: the bone's live pose times the inverse of
        // its rest pose, in the atomic's space). The PC vertex of bone b goes through that console bone's matrix
        // after a fixed correction: the PC bone's inverse rest pose, then the console bone's rest pose
        // (corr = inverse(consoleInverseBind[slot]) * pcInverseBind[b]); so the PC mesh moves as the console skeleton does.
        constexpr uint32_t kPaletteQ = 716; // VU1 data qword of palette slot 0 (VU1 0x1e8..0x348)
        constexpr uint32_t kMaxPaletteSlots = (1008 - kPaletteQ) / 4;
        struct PedMap
        {
            bool active = false;
            int ps2Geom = -1;                         // the console's skinned geometry (its meshes are replaced)
            std::vector<std::pair<int, Mat>> corrs;   // (console palette slot, correction)
            std::vector<std::vector<int>> atomicCorr; // per PC atomic: per PC bone (skinned) / [0] (rigid): index into corrs, -1 none
            std::vector<bool> atomicSkinned;
            std::vector<Mat> ps2InvBind, ps2Rest;     // per console node (diagnostics: `moddraw pedcheck`)
            std::vector<int> ps2Nodes;
            std::vector<uint8_t> ps2Used;
            int remapped = 0;                         // PC bones the console skeleton lacks: on their nearest mapped ancestor
            // [sa] the PC skeleton posed as the PC game poses it (sa_pedpose.h): the console bones' rotations at the PC
            // model's own offsets. Per corrs entry: (PC frame, its skin-to-bone matrix or identity for a rigid part)
            sa::pedpose::Rig rig;
            std::vector<std::pair<int, Mat>> fixCorrs;
            std::vector<int> liveSlots; // the console palette slots the rig reads
            bool fixOnly = false;       // mapped only thanks to the rig (PC bones with no console bone up their hierarchy)
        };

        // what a model needs to be drawn, made on the worker the first time the game draws the model
        struct Loaded
        {
            std::vector<std::vector<DrawMesh>> meshes; // per console geometry
            std::vector<std::vector<Glow>> glows;      // [sa] per console geometry: lamp glows (vehicle features)
            bool sirenModel = false;                   // [sa] several emergency light segments
            bool brakeMat = false, brakeGlow = false;  // [sa] brake lamps of their own (else the tail lamps brighten)
            bool ownRear = false;                      // [sa] DOUBLELAMPS: the model has rear (tail / brake) lamps of its own: the game's rear coronas are not drawn
            std::shared_ptr<TexDict> own, shared;
            std::vector<std::shared_ptr<TexDict>> borrowed; // [sa] COPLAND: textures of other dictionaries, shared with every model that uses them (g_dictTex)
            std::unordered_map<std::string, TexRef> textures;
            std::unordered_map<std::string, TexRef> envTextures; // [sa] env textures of a non-vehicle model: own dictionary, then shared
            // [sa] paintjobs (sa_paintjobs.h): per paintjob number, the textures of the PC paintjob dictionary that replace the
            // car's "remap" textures (material texture name -> texture)
            std::map<int, std::shared_ptr<TexDict>> paintDicts;
            std::map<int, std::unordered_map<std::string, TexRef>> paint;
            std::vector<uint64_t> meshKeys;
            int64_t bytes = 0;
            std::vector<std::string> notes;
            // a ped: the PC vertices with their bones (corrs indices), and per mesh of meshes[ped geometry] its vertex order
            struct PedVert
            {
                float pos[3], nrm[3], uv[2];
                int16_t c[4];
                float w[4];
            };
            std::vector<PedVert> pedVerts;
            std::vector<std::vector<uint32_t>> pedOrder;
            // [sa] world objects with day / night colours: the key each mesh was sent under, per day / night balance (processing thread)
            std::map<std::pair<uint64_t, uint32_t>, uint64_t> worldKeys; // mesh key, balance steps -> key at the renderer
            ~Loaded()
            {
                if (!meshKeys.empty())
                    gsHwReleaseHost({}, meshKeys);
                if (!worldKeys.empty())
                {
                    std::vector<uint64_t> keys;
                    for (const auto &kv : worldKeys)
                        keys.push_back(kv.second);
                    gsHwReleaseHost({}, keys);
                }
            }
        };

        // [sa] COPLAND: a texture a model takes from another PC dictionary (a map object's .txd named in its IDE line, shared by
        // tens of models) is made once and shared by every loaded model that uses it: key "dictionary file and stamp\ntexture" -> the one-texture
        // dictionary while a model holds it. Each model was making its own copy of the same textures (a whole PC map: the renderer
        // held 12000 host textures, ~1.1 GB, and private memory kept growing). SA_MODDRAW_SHARE_TEX=0: a copy per model, as before
        std::mutex g_dictTexMutex;
        std::unordered_map<std::string, std::weak_ptr<TexDict>> g_dictTex;
        std::atomic<uint64_t> g_dictTexShared{0}, g_dictTexMade{0};
        std::atomic<uint32_t> g_reloadGen{0}; // [sa] `moddraw reload`: every model made again (a part-matching switch changed)
        std::atomic<uint32_t> g_reloadSeen{0};
        struct Model
        {
            std::string name; // "cadrona"
            std::string mod;
            ModDisc::PcFile file;
            bool hasTxd = false;
            ModDisc::PcFile txd;
            std::vector<std::string> dicts; // [sa] IDETXD: a map model's dictionaries, the nearest first (ModDisc::dictionariesOf)
            std::string dictsId;            // which files the mods have for them
            std::shared_ptr<const std::vector<ModDisc::PcFile>> below; // [sa] TXDFILL: the dictionaries of its name that lost to another mod's
            Clump pc, ps2; // frames / atomics / materials only (vertex data dropped after the mapping)
            std::vector<GeomMap> geoms; // per console geometry
            int chassisGeom = -1;       // the console chassis' geometry (mapped): the reference every other part is placed by
            int chassisVloGeom = -1;    // [sa] the low-detail chassis geometry (drawn directly at its own placement)
            bool consoleCar = false;    // [sa] CARLIT: the console model has a "chassis" frame (a vehicle), whether or not a PC part matched it
            Mat ps2Chassis;             // its rest pose
            float radius = 3.0f;        // the console chassis' bounding radius
            std::vector<WheelDummy> wheels;
            std::vector<std::string> wheelNames; // [sa] per `wheels` entry (`moddraw bounds`)
            float fitZ = 0.0f;                   // [sa] metres the drawn PC model is lowered (+ raised) to stand on the console wheels
            // [sa] `moddraw bounds NAME`: the PC body's box in the vehicle's space, the PC file's COL chunk (unused by the game),
            // the console chassis' bounding sphere (the console car is what the game's physics and hitbox follow)
            bool pcBody = false, pcCol = false;
            float pcMin[3] = {}, pcMax[3] = {};
            float colMin[3] = {}, colMax[3] = {}, colRadius = 0;
            char colTag[5] = {};
            float ps2Sphere[4] = {};
            std::vector<SlotDef> slots;
            std::vector<std::string> notes;
            size_t pcTris = 0, ps2Tris = 0;
            PedMap ped;
            std::atomic<bool> pedFallback{false}; // the palette never read sane: the console ped is drawn instead
            std::atomic<uint32_t> pedGood{0}, pedBad{0};
            // [sa] a world object / building (no chassis, no skin, the console mesh's positions 16-bit as the building
            // pipelines store them): drawn prelit with the game's day / night balance; `worldobj` lists them
            bool world = false;
            // [sa] CARS8: its console model is the CARLOGIC stand-in the game is served (frames moved to the PC file's places).
            // The console parts of such a car sit at the PC pivots: drawn natively they stick out (a bumper 2 m beside the car)
            bool standIn = false;
            // [sa] HOTSWAP: mapped onto the disc's model (not the stand-in) because the game still has the disc's model in memory
            // after the mod was turned on at runtime; replaced by the stand-in mapping when the game loads the car again
            bool discRef = false;
            // [sa] CUTCAR: a cutscene car of CUTSCENE.IMG (`name` = csgreenwood) drawn with this PC vehicle's file (greenwoo); empty: none
            std::string aliasOf;
            std::atomic<uint64_t> worldDraws{0}, otherDraws{0};
            std::atomic<int> lastProg{-1};
            std::atomic<int> state{0}; // 0 not loaded, 1 queued / loading, 2 ready, 3 failed
            std::atomic<uint32_t> key{0}; // [sa] car identity: the game's model key of `name` (set when a registry is made)
            std::atomic<bool> noTex{false}; // [sa] state 3 because no mod has its textures (tried again when the mods change)
            std::shared_ptr<Loaded> loaded; // std::atomic_load / store
            std::atomic<int64_t> lastUse{0};
            std::atomic<uint32_t> demand{0}; // [sa] not-ready marks since it was queued (load order: most wanted per triangle first)
            std::atomic<int64_t> reqMs{0};   // [sa] when it was queued (ready latency)
            const uint32_t made = g_reloadGen.load(); // [sa] the `moddraw reload` count it was made under
            std::string identity() const { return (aliasOf.empty() ? std::string() : name + "<") + mod + "|" + file.id() + "|" + std::to_string(file.stamp) + "|" + (hasTxd ? txd.id() + "|" + std::to_string(txd.stamp) : "") + "|" + belowId() + dictsId + std::to_string(made); }
            std::string belowId() const // which dictionaries are in line behind its own
            {
                ModDisc::PcFile f;
                f.below = below;
                return f.belowId();
            }
        };

        bool isWheel(const std::string &n) { return n == "wheel" || n.rfind("wheel_", 0) == 0; }

        // [sa] PC car models often keep a part's damaged variant (door_lf_dam) beside the car in the file (frame offset by a
        // few metres); the PC game shows it where the intact one (door_lf_ok) is. The drawer takes the intact frame's place
        // for it, and for the frames below it. SA_MODDRAW_DAMREST=0: the file's own frame (as before)
        bool g_damRest = true;
        // [sa] HD vehicle packs (PC models drawn on the console car): SA_MODDRAW_CARFIX=0 brings the old behaviour back for
        // all of: tertiary / quaternary colour tags tinted like the primary (tyres, window glass), the env map shine at the
        // material's full coefficient and unlit, extra1..N and damaged-branch parts with no console part drawn all the time
        bool g_carFix = true;
        // [sa] a console model whose one wheel part is called wheel2 (Buccaneer: the console "wheel" the game draws at every
        // dummy): taken as that wheel (the PC model's wheel at each dummy), not kept as a console part drawn beside the
        // PC wheels (black blobs ahead of the car, doubled wheels). SA_MODDRAW_WHEELN=0 / `moddraw wheeln off`: kept as before
        bool g_wheelN = true;
        // [sa] a console door / bonnet part the PC file spells another way (bonet_ok for bonnet_ok, or any other name): taken
        // as the PC part of the same state whose hinge sits nearest, so it follows its hinge and is not hung on the chassis
        // (a bonnet hanging open in front of the car). SA_MODDRAW_HINGE=0 / `moddraw hinge off`: as before
        // (2: only the hinge-position match, the bonet spelling not tried: a test mode)
        int g_hinge = 1;
        // [sa] HINGEKIND: the hinge match takes only a PC part of the same kind (door, bonnet, boot, bumper, windscreen ...) or of no
        // known kind (another spelling). SA_MODDRAW_HINGEKIND=0 / `moddraw hingekind off` (at model load: a reload follows): any part
        bool g_hingeKind = true;
        // [sa] DAMOK (mapModel): a damaged console part takes the PC part's intact variant when the PC model has no damaged one
        std::atomic<bool> g_damOk{sa_env::defaultOn("SA_MODDRAW_DAMOK")};
        // [sa] CARPARTS: the PC car drawn the way the PC game draws its clump, for console parts whose name the PC file lacks
        // (sa::carlogic::pcPartAlias): the body atomic chassis_ok (Audi R8 over cheetah: before, no PC body matched, the console
        // cheetah body was drawn with the R8's doors, bumpers and wheels on it, the R8 body and its 15 parts below it not at all), a
        // wheel of any name below wheel_rf_dummy (wh: before, the console wheels were kept). With the body matched, every other PC
        // atomic rides on its nearest matched parent (else the body) and the console parts the PC file lacks are hidden, as before
        // for files with a plain "chassis". Lamp glows come only from lamp frames without a mesh (the R8's "headlights" mesh at the
        // car's centre is no lamp dummy). SA_MODDRAW_CARPARTS=0 / `moddraw carparts off` (at model load: a reload follows): as before
        std::atomic<bool> g_carParts{true};
        // [sa] light on a PC vehicle model: the game's car light (ambient, no sun by day in the vehicle packet) was written for
        // the console's textures and drew HD cars far darker than the console car. litK scales the packet's ambient / sun colours of
        // PC vehicle models only (night stays darker by the same ratio). SA_MODDRAW_LITK=1 / `moddraw litk 1` = as before (default 3: about the console car / the PC game's bright paint)
        std::atomic<float> g_litK{3.0f};
        // [sa] a vehicle part whose packet carries no light (bus, fire truck: the VU data of the mark has ambient scale 0 and
        // material scale 0, the console lights them another way) takes the last light a part of any vehicle had, so the PC model
        // is not drawn black. SA_MODDRAW_AMBFB=0 / `moddraw ambfb off`: black, as before
        bool g_ambFallback = true;
        float g_lastVehAmb[3] = {0, 0, 0};
        // [sa] soft knee on the scaled vehicle light (see the draw); SA_MODDRAW_KNEE=0 / `moddraw knee off`: as before
        bool g_litKnee = true;
        // [sa] consistent ambient/diffuse lighting across all parts of a PC vehicle (ignore per-part console mesh 0 d1020);
        // SA_MODDRAW_MATLIT=0 / `moddraw matlit off`: as before
        std::atomic<bool> g_vehMatLit{true};
        // [sa] draw chassis_vlo directly instead of queuing in g_waiting / counting as unplaced;
        // SA_MODDRAW_CHASSIS_VLO=0 / `moddraw vlo off`: as before
        std::atomic<bool> g_chassisVloFix{true};
        // [sa] the vehicle found for a chassis must be of its model (`moddraw modelcheck off`: any, as before)
        bool g_carModelCheck = true;
        std::atomic<uint64_t> g_kneeDraws{0};
        // [sa] CARSHINE: a PC vehicle part over a CVCarPipe car (ce54) gets the console car's own shine passes, as the native car path
        // draws them (sa_hle_vehicles.cpp): the environment map (pass A / C: the game's env texture from the state at data 960, its
        // mapping of the normal by data 972..975, strength 192 x d973.w x d974.w) and the sun's specular highlight (pass B: state
        // 957, highlight from data 968..971, 96 x d973.w x d968.w), when the console mesh's flags (data 969.w) ask for them.
        // Before, the PC car had a made-up sky gradient at about 5 % (min(coef, 0.35) x 0.15) and no highlight at all: matte paint
        // next to the shining console cars, whatever the time of day. Materials with a MatFX env map (the env pass) or with San
        // Andreas' specular plugin / an env map (the highlight; level < 1 dims it). The highlight's vertices are made on the CPU, so
        // only parts nearer than g_specFar metres get it. Default OFF for now (0.1.3): no visible gain was shown at noon and one
        // 12 MB car cost about 420 k CPU vertices a frame; SA_MODDRAW_CARSHINE=1 / `moddraw carshine on` turns it on;
        // SA_MODDRAW_SPEC_FAR / `moddraw specfar M`
        std::atomic<bool> g_carShine{false};
        std::atomic<float> g_specFar{sa_env::isSet("SA_MODDRAW_SPEC_FAR") ? float(sa_env::doubleOr("SA_MODDRAW_SPEC_FAR", 40.0)) : 40.0f};
        std::atomic<uint64_t> g_shineEnvDraws{0}, g_shineSpecDraws{0}, g_shineSpecVerts{0}, g_shineParts{0};
        // [sa] CARLIGHTS: a vehicle's light list holds up to 8 directional lights (night: the street lamps the game turns into
        // directional lights for the car, 5 or more; the native car path takes 8), the drawer's shader 4: the first four were kept,
        // the rest dropped (PC cars darker than the console cars next to them under the lamps). Now the four strongest are kept and
        // the others added to the ambient at a quarter of their colour (a directional light's mean over a closed body).
        // SA_MODDRAW_LIGHTFOLD=0 / `moddraw lightfold off`: the first four, as before
        std::atomic<bool> g_lightFold{true};
        // [sa] CARLIT: a PC car whose body frame matches no console part (the "chassis_ok" of some mods: no PC atomic called
        // chassis / body / bodyshell) had no chassis geometry and was lit as a weapon or object: none of the PC car light (litk x3,
        // the knee, one material weight for all parts, the light of the last vehicle part), its env map unlimited with its own
        // texture, no CARSHINE - a dark, flat grey Audi R8 beside the bright console Infernus. Now every model whose console clump
        // has a chassis frame is lit as a car. SA_MODDRAW_CARLIT=0 / `moddraw carlit off`: only models with a mapped chassis
        std::atomic<bool> g_carLit{true};
        // [sa] CARSHINE: a console pass whose colour is under this (of 128 = the texture as it is) adds nothing to see and is not
        // drawn (night: the highlight's 96 x d973.w x d968.w is about 1.4, the CPU work of every vertex for nothing)
        constexpr float kShineMin = 2.0f;
        // [sa] PCLOOK: "Car mods look" (graphics.car_mods_look, SA_MODDRAW_PCLOOK): 1 PC, 0 Console. PC: a PC vehicle part's shine as
        // the PC game gives it - an env map on every material with a MatFX env effect at the material's coefficient (the
        // reflection plugin's intensity scales it, 0.5 = as is), brighter at grazing angles (Fresnel), and the sun's highlight
        // (the strongest directional light of the car's light list) on materials with San Andreas' specular plugin or an env map.
        // Both are extra additive passes of the cached meshes, made per vertex in the shader (gs_draw.hlsl nativeLit, constants
        // 25-28); no vertex is touched on the CPU. They replace CARSHINE and the old capped env pass on those parts. Console: as
        // before (the matte look of the console cars). Texture: the game's own env texture (state 960 of a CVCarPipe part
        // whose console mesh has an env pass), else the drawer's sky gradient. `moddraw pclook ...` tunes it for tests
        std::atomic<int> g_carLook{1};
        std::atomic<float> g_pcEnvK{0.6f}, g_pcSpecK{3.0f}, g_pcSpecPow{40.0f}, g_pcFresBase{0.55f}, g_pcFresK{0.45f};
        // [sa] PCENVHOST: the game's env texture is gone by then: state 960 names it by its address in the GS, and the game puts it
        // in another place every frame (texture cache); the drawer replays that state when the part is drawn, often after other
        // uploads (parts that wait for their chassis), so a car could reflect another texture (dark, with bright stripes) while
        // its neighbours of the same model looked even. Now the drawer's own env texture (the PC vehicle.txd's vehicleenvmap128,
        // else its sky gradient), as `gametex off` did. SA_MODDRAW_PCGAMETEX=1 / `moddraw pclook gametex on`: the game's, as before
        std::atomic<bool> g_pcGameTex{sa_env::is1("SA_MODDRAW_PCGAMETEX")};
        // [sa] ENVOWN: a PC material's own env texture weakens the env pass by its mean luminance against this one (the PC
        // vehicle.txd's vehicleenvmap128, about 0.27)
        std::atomic<bool> g_envOwn{sa_env::defaultOn("SA_MODDRAW_ENVOWN")};
        constexpr float kEnvRefLum = 0.27f;
        // [sa] PASSALPHA (the PCLOOK passes of a see-through material at its alpha)
        std::atomic<bool> g_passAlpha{sa_env::defaultOn("SA_MODDRAW_PASSALPHA")};
        // [sa] SPECFAR: the sun highlight with the eye far away along the camera's axis (one view direction for the whole car),
        // as the PC game's fixed-function lighting has it (no local viewer). With the eye at its place, a flat glass close to the
        // camera (the R8's rear window) had a bright patch where the reflected sun met the eye; PC shows none there.
        // SA_MODDRAW_SPECFAR=0 / `moddraw pclook viewer local`: the eye at its place, as before
        std::atomic<bool> g_specFarEye{sa_env::defaultOn("SA_MODDRAW_SPECFAR")};
        std::atomic<uint64_t> g_pcParts{0}, g_pcEnvDraws{0}, g_pcSpecDraws{0}, g_pcGameTexDraws{0};
        // the eye in a draw's mesh space: the point the window matrix sends to x = y = w = 0 (Mt[input][output]). false: none
        bool eyeOf(const float Mt[4][4], float eye[3])
        {
            const int rows[3] = {0, 1, 3};
            double a[3][3], b[3];
            for (int r = 0; r < 3; ++r)
            {
                for (int i = 0; i < 3; ++i)
                    a[r][i] = Mt[i][rows[r]];
                b[r] = -Mt[3][rows[r]];
            }
            const double det = core::vu1win::det3d(a); // Cramer's rule
            if (!(std::fabs(det) > 1e-12))
                return false;
            for (int c = 0; c < 3; ++c)
            {
                double m[3][3];
                for (int r = 0; r < 3; ++r)
                    for (int i = 0; i < 3; ++i)
                        m[r][i] = i == c ? b[r] : a[r][i];
                eye[c] = float(core::vu1win::det3d(m) / det);
            }
            return std::isfinite(eye[0]) && std::isfinite(eye[1]) && std::isfinite(eye[2]);
        }
        std::atomic<uint64_t> g_lightsFolded{0};
        int g_lightLogLeft = 0;
        std::vector<std::string> g_lightLog;
        // the middle of a round wheel mesh across its axle (local x): y and z of its box, when that is off the mesh's origin.
        // The console turns the wheel about the origin, so such a mesh went round in a circle (the Batpod's rear: 7 cm)
        void axleCentre(const Geometry &g, float *out)
        {
            if (g.positions.size() < 9)
                return;
            float lo[3], hi[3];
            for (int c = 0; c < 3; ++c)
                lo[c] = hi[c] = g.positions[size_t(c)];
            for (size_t i = 3; i + 2 < g.positions.size(); i += 3)
                for (int c = 0; c < 3; ++c)
                {
                    lo[c] = std::min(lo[c], g.positions[i + size_t(c)]);
                    hi[c] = std::max(hi[c], g.positions[i + size_t(c)]);
                }
            const float y = 0.5f * (lo[1] + hi[1]), z = 0.5f * (lo[2] + hi[2]), dy = hi[1] - lo[1], dz = hi[2] - lo[2];
            if (std::fabs(dy - dz) < 0.1f * std::max(dy, dz) && std::hypot(y, z) > 0.01f)
                out[1] = y, out[2] = z;
        }
        bool isNumberedWheel(const std::string &n)
        {
            if (n.size() < 6 || n.compare(0, 5, "wheel") != 0)
                return false;
            for (size_t i = 5; i < n.size(); ++i)
                if (n[i] < '0' || n[i] > '9')
                    return false;
            return true;
        }
        // [sa] weapons / held / world PC models: the env pass uses the material's own env texture and its coefficient as given (not
        // the car cap and ambient scaling). SA_MODDRAW_ENVOBJ=0 / `moddraw envobj off`: the old look for them
        bool g_envObj = true;
        // [sa] omit TME from env/glow prim so buildState does not bind stale TEX0_1 (prog 2 sets TEX0_1=0 -> FBP 0 -> texIsRt=1)
        // before hostTextureState sets the host texture. SA_MODDRAW_ENV_TME=0 / `moddraw envtme off`: old behaviour
        std::atomic<bool> g_envTmeFix{true};
        // [sa] UVANIM: moving textures of PC models. A PC model file may start with UV animation dictionaries (fairy lights,
        // signs, fireworks, scrolling screens); a material with the MatFX UV transform effect and the UV animation plugin moves
        // its texture coordinates by the animation's matrix (rwpc.h UvAnim), looped on the time since the game started. The
        // matrix is the draw's texture matrix (constants 16..27: u, v, 1 columns), so the cached meshes stay as they are.
        // SA_MODDRAW_UVANIM=0 / `moddraw uvanim off`: they stand still, as before. `moddraw uvanim` counts the moved draws.
        std::atomic<bool> g_uvAnim{sa_env::defaultOn("SA_MODDRAW_UVANIM")};
        std::atomic<uint64_t> g_uvAnimDraws{0};
        double uvAnimClock()
        {
            static const int64_t t0 = sa_clock::nowNs();
            return double(sa_clock::nowNs() - t0) * 1e-9;
        }
        // the material's animated texture matrix into the draw's constants (kk[16..27], set by windowTex): false = none
        bool uvAnimConstants(const Clump &pc, const Material &mat, float *kk)
        {
            if (mat.uvAnim < 0 || !mat.uvTransform || size_t(mat.uvAnim) >= pc.uvAnims.size() || !g_uvAnim.load(std::memory_order_relaxed))
                return false;
            float m[6];
            if (!uvAnimMatrix(pc.uvAnims[size_t(mat.uvAnim)], uvAnimClock(), m))
                return false;
            kk[16] = m[0]; kk[17] = m[1];
            kk[20] = m[2]; kk[21] = m[3];
            kk[24] = m[4]; kk[25] = m[5];
            g_uvAnimDraws.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        // [sa] the game's ALPHA_1 / ZBUF_1 put back after the env / glow passes as the GS held them when it reached the
        // passes (GS::keepContext1, in order on the GS stage), not as getContextAlpha / Zbuf read them on the render worker -
        // the GS stage's state some packets earlier: an older blend restored over the game's newer one (additive foliage,
        // square coronas, white peds, broken car shadows with HD vehicle packs). SA_MODDRAW_REGFIX=0 / `moddraw regfix off`:
        // the value read, as before (the count of stale reads still kept: `moddraw` regs_stale)
        std::atomic<bool> g_regFix{true};
        // [sa] every host draw writes PRIM (GS::submitNative: TME off, CTXT 0, its own ABE / FGE); the game's draws after the
        // replaced console mesh found that PRIM instead of the one the GS held before. Kept before a part's host draws and put
        // back after them, in order on the GS stage. SA_MODDRAW_PRIMFIX=0 / `moddraw primfix off`: left as the last host draw set it
        std::atomic<bool> g_primFix{true};
        // [sa] the same for the texture bind: the console state packet the drawer replays (sendState) sets TEX0_1 / TEX1_1 / CLAMP_1 /
        // MIPTBP and loads that part's CLUT; the game's next draw (an occupant ped drawn after the HD car: the game's texture cache
        // skips a TEX0 write for a texture it believes still bound) found the car's bind and CLUT - a ped skin drawn flat green.
        // Kept before the part's host draws and written back after them, in order on the GS stage (paletted: CLD 1, the game's CLUT
        // loaded again). SA_MODDRAW_TEXFIX=0 / `moddraw texfix off`: left as the last host draw set it
        std::atomic<bool> g_texFix{true};
        // [sa] DOORS: the env-map pass of a material whose texture has alpha (the vehiclescratch64 scratch layer of a damaged
        // `_dam` door / bonnet / boot / bumper, HD packs: env coefficient 1.0) is weighted by that texture's alpha per pixel, as
        // the PC car pipeline does (its env stage keeps the base texture's alpha and the frame blends by it). Drawn right after
        // the mesh's own draw, which leaves its alpha in the frame: the env colour times the destination alpha
        // (ALPHA_1 (Cs - 0) * Ad + Cd). Before, the pass added the env map over every texel of the layer, the transparent ones
        // too: a pale patch the size of the scratch layer over a damaged door (PC: none). SA_MODDRAW_ENVDECAL=0 /
        // `moddraw envdecal off`: as before. `moddraw` env_decal_draws=
        std::atomic<bool> g_envDecal{true};
        std::atomic<uint64_t> g_envDecalDraws{0};
        // [sa] DOORSEE: a PC part is drawn with depth writes on, as the PC game draws vehicle atomics. The console part takes
        // the game's ZBUF_1 as the draw before it left it; in the sorted alpha list (the car's glass-carrying door / windscreen,
        // its place in the list set by the camera) that can be a no-write draw (tyre smoke and other particles). A console part
        // does not care; an HD door is two shells (painted outside, trim inside, drawn in that order): without depth writes the
        // trim, drawn second, covers the paint and the door looks see-through from outside. ZBUF_1's write mask cleared
        // for the part's draws and put back after them, in order on the GS stage. SA_MODDRAW_ZWRITE=0 / `moddraw zwrite off`:
        // the game's mask, as before. `moddraw nozw NAME|off` (test): parts whose PC frames include NAME get the mask SET
        // first (the state the user's F9 implies), to reproduce / A-B. `moddraw` parts_nozwrite= counts parts that found
        // the mask set (read on the render worker: approximate).
        std::atomic<bool> g_zwrite{true};
        // [sa] WHEELZ: a PC vehicle part is drawn with the depth test on (ZTE 1, ZTST GEQUAL: the game's own state for its car
        // atomics). A part whose chassis never came in its frame (the rear bogie of each train car, whose console mesh the
        // front bogie shares; far cars whose only chassis is the low-detail one) is drawn unplaced at the END of a later
        // chain, where the GS holds the 2D / alpha tail's state: depth writes off and no depth test that hides it. Those parts
        // were drawn over every wall in front of them (train bogies above the Ganton backyard walls, far traffic tyres
        // through buildings). TEST_1's depth bits set for the part's draws, the game's TEST_1 put back after them in GS order
        // (exact). SA_MODDRAW_ZTEST=0 / `moddraw ztest off`: the game's TEST_1, as before. `moddraw` ztest_kept_off= counts
        // parts that found the depth test off (exact, GS order).
        std::atomic<bool> g_ztest{true};
        // [sa] LAMPBAND: ... and with the alpha test the game's cars are drawn with: GEQUAL 64, a pixel under it drawn without depth
        // (FB_ONLY). The console's car packets do not carry TEST_1, so the part took what the object before it had left: GREATER 8
        // or no test after a transparent thing or the sky. A lamp's glass (thin alpha) then wrote its depth, and the red lamp behind
        // it, drawn after it, failed the depth test: the tail lights were gone, you saw the road through the car, for single frames.
        // SA_MODDRAW_ATEST=0 / `moddraw atest off`: the alpha test found in the register, as before.
        std::atomic<bool> g_atest{true};
        constexpr uint64_t kCarAlphaTest = 1ull | (5ull << 1) | (64ull << 4) | (1ull << 12); // ATE, ATST GEQUAL, AREF 64, AFAIL FB_ONLY
        std::atomic<bool> g_noZDebug{false};
        std::string g_noZPart; // g_noZMutex
        std::mutex g_noZMutex;
        constexpr uint64_t kAlphaAddByDest = 0x0ull | (2ull << 2) | (1ull << 4) | (1ull << 6); // A Cs, B 0, C Ad, D Cd
        struct PrimKeep
        {
            GS *gs = nullptr;
            explicit PrimKeep(GS *g) : gs(g_primFix.load(std::memory_order_relaxed) ? g : nullptr)
            {
                if (gs)
                    gs->keepContext1();
            }
            ~PrimKeep()
            {
                if (gs)
                    gs->restoreContext1(0, 0, GS::kRestorePrim | (g_texFix.load(std::memory_order_relaxed) ? GS::kRestoreTex : 0u), true);
            }
        };
        // [sa] DOORSEE: ZBUF_1's write mask for one part's draws (SA_MODDRAW_ZWRITE), the game's ZBUF_1 put back after them in
        // GS order. `seen`: ZBUF_1 as read here (its buffer and format; the mask is what changes). forceOff: the test state first.
        // [sa] WHEELZ: `ztest`: TEST_1 = the seen value's alpha / destination-alpha test bits with ZTE 1, ZTST GEQUAL; the
        // game's TEST_1 put back after (kRestoreTest, exact). The ZBUF_1 restore only when the mask was touched.
        struct ZwriteKeep
        {
            GS *gs = nullptr;
            uint64_t seen = 0;
            uint32_t what = 0;
            ZwriteKeep(GS *g, uint64_t seenZbuf, bool forceOff, bool on, uint64_t seenTest = 0, bool ztest = false) : seen(seenZbuf)
            {
                if (!forceOff && !on && !ztest)
                    return;
                gs = g;
                gs->keepContext1();
                const uint64_t buffer = seen & ~(1ull << 32);
                if (forceOff)
                    sa::gsreg::writeAD(0x4E, buffer | (1ull << 32));
                if (on)
                    sa::gsreg::writeAD(0x4E, buffer);
                if (forceOff || on)
                    what |= GS::kRestoreZbuf;
                if (ztest)
                {
                    const uint64_t kept = g_atest.load(std::memory_order_relaxed) ? (seenTest & 0xC000ull) | kCarAlphaTest : seenTest & 0xFFFFull;
                    sa::gsreg::writeAD(0x47, kept | (1ull << 16) | (2ull << 17)); // TEST_1: ZTE, ZTST GEQUAL
                    what |= GS::kRestoreTest;
                }
            }
            ~ZwriteKeep()
            {
                if (gs)
                    gs->restoreContext1(0, seen, what, true);
            }
            ZwriteKeep(const ZwriteKeep &) = delete;
            ZwriteKeep &operator=(const ZwriteKeep &) = delete;
        };
        // [sa] The game's physics keep the console car (wheel dummies, suspension, ground contact); the PC model is drawn on it.
        // An HD model whose wheel dummies sit higher or lower than the console ones hovered above the road or sank into it:
        // the drawn model is shifted along the car's up axis by the mean wheel dummy height difference (visual only: nothing
        // the game's physics read changes). SA_MODDRAW_FIT=0 / `moddraw fit off`: the model's own origin, as before
        std::atomic<bool> g_fit{true};
        // [sa] a PC wheel of its own for a console wheel the game turned half round (left side): its spin runs the other way
        // round in the PC wheel's unturned frame. SA_MODDRAW_WHEELSPIN=0 / `moddraw wheelspin off`: as before (left wheels rolled backwards)
        std::atomic<bool> g_wheelSpin{true};
        // [sa] HDPARTS: the shared wheel the way the PC game draws it. The game sets each wheel dummy's matrix itself (rotation =
        // spin and steer, the dummy's own rotation / scale dropped) and puts the wheel atomic ON the dummy frame (the PC file's
        // "wheel" frame offset is not used); so a parent frame above the dummy (HD packs: scalerf / wscale_rf / birdierf, 75 of
        // 130 HD cars) scales the wheel, and the wheel frame's offset (turismo -0.15 m, sultan -0.10, majestic -0.07) is not
        // there. Before: the HD wheel drawn at its file size (majestic 12 % taller, 28 % wider than on PC: it filled the arch and
        // its corners swung out of the body when steering) and up to 15 cm low. SA_MODDRAW_WHEELPC=0 / `moddraw wheelpc off`: as before
        std::atomic<bool> g_wheelPc{true};
        std::atomic<uint64_t> g_wheelPcDraws{0};
        // [sa] HDCARS4 multiwheel (at model load): a PC model with a "wheel" atomic of its own below each wheel dummy (HD bus:
        // four frames all named "wheel", front single / rear dual tyres) draws each at its own dummy, and no wheel at a console
        // wheel dummy the PC file lacks (the disc bus's middle wheel_lm / wheel_rm). Before: the first "wheel" was the shared wheel
        // at all six console dummies and the other three hung on the chassis as static tyres ("extra tyres").
        // SA_MODDRAW_MULTIWHEEL=0 / `moddraw multiwheel off` + `moddraw reload`: as before
        std::atomic<bool> g_multiWheel{true};
        // [sa] WHEELZ bogies (at model load): a train car has ONE bogie atomic (bogie_front) and a bogie_rear frame without
        // one (console and PC files alike); the game draws the bogie_front geometry at both frames every frame, as it draws the
        // one wheel at every wheel dummy. moddraw allowed one draw of it a car: the rear one failed the "near its rest pose"
        // test (10 m from bogie_front), waited for a chassis and was drawn unplaced (the front bogie's PC offset at the console
        // draw's matrix: beside / above the locomotive, over the walls before the depth-test fix). Now bogie_rear is a second
        // rest pose of that geometry (an extra geometry entry: console bogie_rear frame, the PC file's bogie_rear frame with the
        // part's own offset), placed() takes the rest pose nearest the drawn one, and two draws a car are placed.
        // SA_MODDRAW_BOGIES=0 / `moddraw bogies off` + `moddraw reload`: as before. `moddraw` bogie_rear_draws= counts the draws
        // placed on bogie_rear.
        std::atomic<bool> g_bogies{true};
        std::atomic<uint64_t> g_bogieRearDraws{0};
        std::atomic<uint64_t> g_multiWheelSkips{0}; // wheel draws skipped at a console dummy the PC model lacks
        bool g_skipAtomic = false;                  // (processing thread) placed() decided the atomic is not drawn
        using sa::carlogic::okSibling; // the `_ok` sibling of a `_dam` frame (sa_carlogic.h), -1 none
        // the PC part hangs below a `_dam` frame that has an `_ok` sibling (a scratch / rust layer of a damaged panel)
        bool inDamBranch(const Clump &c, int f)
        {
            for (int x = f; x >= 0; x = c.frames[size_t(x)].parent)
                if (okSibling(c, x) >= 0)
                    return true;
            return false;
        }
        bool isExtraFrame(const std::string &n) { return n.rfind("extra", 0) == 0 && n.size() > 5 && n[5] >= '0' && n[5] <= '9'; }
        void damagedAtOk(Clump &c)
        {
            bool any = false;
            std::vector<Mat> local(c.frames.size());
            for (size_t i = 0; i < c.frames.size(); ++i)
            {
                const int ok = okSibling(c, static_cast<int>(i));
                local[i] = ok >= 0 ? c.frames[size_t(ok)].local : c.frames[i].local;
                any |= ok >= 0;
            }
            if (!any)
                return;
            for (size_t i = 0; i < c.frames.size(); ++i) // (a parent comes before its children)
            {
                const int p = c.frames[i].parent;
                c.frames[i].ltm = p < 0 ? Mat{} : mul(c.frames[size_t(p)].ltm, local[i]); // (as parseDff: relative to the root)
            }
        }
        // console parts a PC model with its own chassis does not hide when it lacks them: wheels (drawn from the console
        // model), the low-detail chassis (the console model's LOD), and moving parts of special vehicles (rotors,
        // propellers, a tow truck's arm, a boat's moving parts)
        bool keepConsolePart(const std::string &n)
        {
            static const char *pre[] = {"wheel", "chassis_vlo", "moving_", "static_", "prop", "misc_", "boat_", "rotor", "ladder", "forks"};
            for (const char *p : pre)
                if (n.rfind(p, 0) == 0)
                    return true;
            return n.find("rotor") != std::string::npos;
        }

        void stripGeometry(Clump &c, bool keepPackets)
        {
            for (Geometry &g : c.geometries)
            {
                std::vector<uint8_t>().swap(g.skin.indices);
                std::vector<float>().swap(g.skin.weights);
                std::vector<float>().swap(g.positions);
                std::vector<float>().swap(g.normals);
                std::vector<float>().swap(g.uv[0]);
                std::vector<float>().swap(g.uv[1]);
                std::vector<uint8_t>().swap(g.prelit);
                std::vector<uint8_t>().swap(g.nightPrelit);
                std::vector<Geometry::Tri>().swap(g.triangles);
                std::vector<Mesh>().swap(g.meshes);
                if (!keepPackets)
                    std::vector<std::vector<uint8_t>>().swap(g.nativePackets);
            }
        }

        int skinnedAtomic(const Clump &c, bool needWeights)
        {
            for (size_t i = 0; i < c.atomics.size(); ++i)
            {
                const Geometry &g = c.geometries[size_t(c.atomics[i].geometry)];
                if (g.skinned && g.skin.numBones > 0 && !g.skin.inverseBind.empty() && (!needWeights || !g.skin.weights.empty()))
                    return static_cast<int>(i);
            }
            return -1;
        }

        // a ped: the PC bones onto the console skeleton's palette slots (by HAnim node id; a PC bone the console lacks takes
        // its nearest ancestor that has one), the slots of the console's skinned meshes. false + log: not drawn (the
        // console ped stays)
        bool mapPed(Model &m, int pcSkin, int ps2Skin, std::string &log)
        {
            PedMap &pm = m.ped;
            const Clump &pc = m.pc, &ps2 = m.ps2;
            const int ps2Geom = ps2.atomics[size_t(ps2Skin)].geometry;
            const Skin &ks = ps2.geometries[size_t(ps2Geom)].skin;
            auto fail = [&](const std::string &why) {
                log += m.name + ".dff (" + m.mod + "): PC ped not drawn: " + why + "\n";
                return false;
            };
            if (ps2.hanimNodes.empty() || pc.hanimNodes.empty())
                return fail("no bone hierarchy (HAnim) in the " + std::string(ps2.hanimNodes.empty() ? "disc" : "PC") + " model");
            if (ks.inverseBind.size() != ps2.hanimNodes.size())
                return fail("the disc skin has " + std::to_string(ks.inverseBind.size()) + " bones, its hierarchy " + std::to_string(ps2.hanimNodes.size()));
            if (ks.inverseBind.size() + size_t(g_palBase.load(std::memory_order_relaxed)) > kMaxPaletteSlots)
                return fail("more bones than the palette holds");
            pm.ps2Geom = ps2Geom;
            pm.ps2Nodes = ps2.hanimNodes;
            pm.ps2InvBind = ks.inverseBind;
            pm.ps2Used = ks.usedBones;
            pm.ps2Rest.assign(ps2.hanimNodes.size(), Mat{});
            for (size_t k = 0; k < ps2.hanimNodes.size(); ++k)
                for (const Frame &f : ps2.frames)
                    if (f.hanimId == ps2.hanimNodes[k])
                        pm.ps2Rest[k] = f.ltm;
            // console slot of a node id (a slot the console skin uses: the game uploads only those)
            auto slotOf = [&](int id) {
                for (size_t k = 0; k < ps2.hanimNodes.size(); ++k)
                    if (ps2.hanimNodes[k] == id)
                    {
                        if (!ks.usedBones.empty() && std::find(ks.usedBones.begin(), ks.usedBones.end(), uint8_t(k)) == ks.usedBones.end())
                            return -1;
                        return static_cast<int>(k);
                    }
                return -1;
            };
            auto pcNodeOf = [&](int id) {
                for (size_t k = 0; k < pc.hanimNodes.size(); ++k)
                    if (pc.hanimNodes[k] == id)
                        return static_cast<int>(k);
                return -1;
            };
            // from a PC frame up: the first frame whose node id the console skeleton has; (slot, PC node)
            auto anchor = [&](int frame, int &slot, int &pcNode) {
                for (int f = frame; f >= 0; f = pc.frames[size_t(f)].parent)
                {
                    const int id = pc.frames[size_t(f)].hanimId;
                    if (id < 0)
                        continue;
                    slot = slotOf(id);
                    pcNode = pcNodeOf(id);
                    if (slot >= 0 && pcNode >= 0)
                        return true;
                }
                return false;
            };
            // [sa] the rig (sa_pedpose.h): PC frames posed with the console bones' rotations at the PC offsets
            sa::pedpose::buildRig(pc, ps2, ks.inverseBind, slotOf, pm.rig);
            for (size_t k = 0; k < ps2.hanimNodes.size(); ++k)
                if (slotOf(ps2.hanimNodes[k]) == static_cast<int>(k))
                    pm.liveSlots.push_back(static_cast<int>(k));
            auto frameOfId = [&](int id) {
                for (size_t i = 0; i < pc.frames.size(); ++i)
                    if (pc.frames[i].hanimId == id)
                        return static_cast<int>(i);
                return -1;
            };
            auto addCorr = [&](int slot, const Mat &c, int fixFrame, const Mat &fixPost) {
                pm.corrs.emplace_back(slot, c);
                pm.fixCorrs.emplace_back(fixFrame, fixPost);
                return static_cast<int>(pm.corrs.size() - 1);
            };
            pm.atomicCorr.resize(pc.atomics.size());
            pm.atomicSkinned.assign(pc.atomics.size(), false);
            std::string missing;
            for (size_t a = 0; a < pc.atomics.size(); ++a)
            {
                const Atomic &at = pc.atomics[a];
                const Geometry &g = pc.geometries[size_t(at.geometry)];
                const std::string &fn = pc.frames[size_t(at.frame)].name;
                if (g.skinned && g.skin.numBones > 0 && !g.skin.weights.empty())
                {
                    const Skin &s = g.skin;
                    if (s.inverseBind.size() != pc.hanimNodes.size())
                        return fail("PC skin of " + fn + " has " + std::to_string(s.inverseBind.size()) + " bones, its hierarchy " +
                                    std::to_string(pc.hanimNodes.size()));
                    // the bones the vertices use
                    std::vector<bool> used(s.numBones, false);
                    for (size_t v = 0; v < s.indices.size(); ++v)
                        if (s.weights[v] > 0.0f)
                            used[s.indices[v]] = true;
                    pm.atomicSkinned[a] = true;
                    pm.atomicCorr[a].assign(s.numBones, -1);
                    for (uint32_t b = 0; b < s.numBones; ++b)
                    {
                        if (!used[b])
                            continue;
                        const int id = pc.hanimNodes[b];
                        int slot = slotOf(id), pcNode = static_cast<int>(b);
                        const int f = frameOfId(id);
                        if (slot < 0)
                        {
                            if (f < 0 || !anchor(f, slot, pcNode))
                            {
                                if (g_pedFixMap && f >= 0) // [sa] the rig poses it (rest pose under its parent, or rigid with the pelvis)
                                {
                                    pm.fixOnly = true;
                                    m.notes.push_back("PC bone " + std::to_string(id) + " (" + pc.frames[size_t(f)].name + ") kept in its rest pose under its parent");
                                    pm.atomicCorr[a][b] = addCorr(-1, Mat{}, f, s.inverseBind[b]);
                                    continue;
                                }
                                missing += (missing.empty() ? "" : ", ") + std::to_string(id);
                                continue;
                            }
                            ++pm.remapped;
                            m.notes.push_back("PC bone " + std::to_string(id) + " (" + pc.frames[size_t(f)].name + ") moves with console bone " +
                                              std::to_string(ps2.hanimNodes[size_t(slot)]));
                        }
                        pm.atomicCorr[a][b] = addCorr(slot, mul(inverse(ks.inverseBind[size_t(slot)]), s.inverseBind[size_t(pcNode)]), f, s.inverseBind[b]);
                    }
                }
                else
                {
                    // a rigid part (a hat, glasses) below a bone frame: with that bone
                    const Skin &s = pc.geometries[size_t(pc.atomics[size_t(pcSkin)].geometry)].skin;
                    int slot = -1, pcNode = -1;
                    if (!anchor(at.frame, slot, pcNode) || size_t(pcNode) >= s.inverseBind.size())
                    {
                        m.notes.push_back("PC part not drawn (below no bone): " + fn);
                        continue;
                    }
                    pm.atomicCorr[a].assign(1, addCorr(slot, mul(inverse(ks.inverseBind[size_t(slot)]), mul(s.inverseBind[size_t(pcNode)], pc.frames[size_t(at.frame)].ltm)),
                                                       at.frame, Mat{}));
                    m.notes.push_back("PC part " + fn + " drawn with console bone " + std::to_string(ps2.hanimNodes[size_t(slot)]));
                }
            }
            if (!missing.empty())
                return fail("PC bones with no console bone to follow: " + missing);
            // the console's skinned meshes: replaced as one
            GeomMap &gm = m.geoms[size_t(ps2Geom)];
            gm.pcAtomic = pcSkin;
            const Geometry &pg = ps2.geometries[size_t(ps2Geom)];
            m.ps2Tris = pg.numTriangles;
            for (size_t a = 0; a < pc.atomics.size(); ++a)
                if (!pm.atomicCorr[a].empty())
                {
                    gm.parts.push_back(Part{static_cast<int>(a), Mat{}});
                    m.pcTris += pc.geometries[size_t(pc.atomics[a].geometry)].numTriangles;
                }
            for (size_t k = 0; k < pg.nativePackets.size(); ++k)
            {
                SlotDef s;
                if (!signature(pg.nativePackets[k].data(), pg.nativePackets[k].size(), true, s.sig))
                    return fail("console mesh " + std::to_string(k) + " not recognisable");
                s.geom = ps2Geom;
                s.mesh = static_cast<int>(k);
                s.numMeshes = static_cast<int>(pg.nativePackets.size());
                s.ped = true;
                const uint32_t mat = k < pg.nativeMeshMaterial.size() ? pg.nativeMeshMaterial[k] : 0u;
                if (mat < pg.materials.size())
                    std::memcpy(s.matColor, pg.materials[mat].color, 4);
                m.slots.push_back(s);
            }
            if (m.slots.empty())
                return fail("the disc ped has no meshes");
            pm.active = true;
            return true;
        }

        // [sa] numbers for `moddraw bounds`: the PC body box (every non-wheel, intact-state atomic, in the vehicle's space), the
        // COL chunk of the PC file (RenderWare extension 0x253F2FA holding a COL2 / COL3 / COLL record) and the console
        // chassis' sphere. Read-only: nothing here changes what is drawn or what the game's physics uses.
        void recordBounds(Model &m, const std::vector<uint8_t> &file)
        {
            bool any = false;
            for (const auto &a : m.pc.atomics)
            {
                const Frame &f = m.pc.frames[size_t(a.frame)];
                const std::string &n = f.name;
                auto has = [&](const char *s) { return n.find(s) != std::string::npos; };
                if (n.rfind("wheel", 0) == 0 || has("_dummy") || has("_dam") || has("_vlo") || has("lod") || n.rfind("extra", 0) == 0)
                    continue;
                const Geometry &g = m.pc.geometries[size_t(a.geometry)];
                if (g.numVertices == 0 || g.meshes.empty())
                    continue;
                for (int c = 0; c < 8; ++c)
                {
                    const float p[3] = {(c & 1 ? g.boundsMax : g.boundsMin)[0], (c & 2 ? g.boundsMax : g.boundsMin)[1], (c & 4 ? g.boundsMax : g.boundsMin)[2]};
                    float o[3];
                    apply(f.ltm, p, o);
                    for (int i = 0; i < 3; ++i)
                    {
                        m.pcMin[i] = any ? std::min(m.pcMin[i], o[i]) : o[i];
                        m.pcMax[i] = any ? std::max(m.pcMax[i], o[i]) : o[i];
                    }
                    any = true;
                }
            }
            m.pcBody = any;
            const Frame *cf = nullptr;
            for (const auto &a : m.ps2.atomics)
                if (m.ps2.frames[size_t(a.frame)].name == "chassis")
                    cf = &m.ps2.frames[size_t(a.frame)];
            if (cf)
            {
                const Geometry &pg = m.ps2.geometries[size_t(m.chassisGeom)];
                apply(cf->ltm, pg.sphere, m.ps2Sphere);
                m.ps2Sphere[3] = pg.sphere[3];
            }
            // the COL chunk: type 0x0253F2FA, then its record ("COL3" size name[22] modelId, then min max center radius)
            for (size_t i = 0; i + 12 + 4 + 8 + 24 + 40 <= file.size(); ++i)
            {
                uint32_t type;
                std::memcpy(&type, &file[i], 4);
                if (type != 0x0253F2FAu)
                    continue;
                const uint8_t *r = &file[i + 12];
                const bool v1 = std::memcmp(r, "COLL", 4) == 0;
                if (!v1 && std::memcmp(r, "COL2", 4) != 0 && std::memcmp(r, "COL3", 4) != 0)
                    continue;
                std::memcpy(m.colTag, r, 4);
                const uint8_t *b = r + 4 + 4 + 22 + 2;
                float v[10];
                std::memcpy(v, b, sizeof(v));
                if (v1) // COLL: radius, center, min, max
                {
                    m.colRadius = v[0];
                    for (int k = 0; k < 3; ++k)
                    {
                        m.colMin[k] = v[4 + k];
                        m.colMax[k] = v[7 + k];
                    }
                }
                else // COL2 / COL3: min, max, center, radius
                {
                    for (int k = 0; k < 3; ++k)
                    {
                        m.colMin[k] = v[k];
                        m.colMax[k] = v[3 + k];
                    }
                    m.colRadius = v[9];
                }
                m.pcCol = true;
                break;
            }
        }

        // [sa] IDETXD: a map model's textures come from the dictionary its IDE line names and that one's parents, as in the game. They were
        // looked for by their own name in every dictionary of the mods, and the first one that had it was taken: with Proper Fixes 9590 of 13733
        // models use a name that stands for different pictures (the Gant Bridge's girders closed, its cables full of holes).
        // SA_MODDRAW_IDETXD=0: by name in any dictionary, as before
        void findDicts(const ModDisc &mods, const std::unordered_map<std::string, ModDisc::PcFile> &pcs, const std::string &base, Model &m)
        {
            static const bool on = sa_env::defaultOn("SA_MODDRAW_IDETXD");
            m.dicts.clear();
            m.dictsId.clear();
            if (on)
                m.dicts = mods.dictionariesOf(base, m.mod);
            for (const std::string &d : m.dicts)
                if (const auto it = pcs.find(d + ".txd"); it != pcs.end())
                    m.dictsId += it->second.id() + "|" + std::to_string(it->second.stamp) + "|" + it->second.belowId();
        }

        // [sa] TXDFILL: the dictionaries that lost their name to another mod's (PcFile::below): the ones of the model's own .txd, or, for a
        // model that has none, of the dictionary the IDE files give it (para_collision uses parachute.txd). `any`: some mod lost one
        std::shared_ptr<const std::vector<ModDisc::PcFile>> dictsBelow(const ModDisc &mods, const std::unordered_map<std::string, ModDisc::PcFile> &pcs,
                                                                      const std::string &base, const Model &m, bool any)
        {
            if (!any)
                return nullptr;
            auto it = pcs.find(base + ".txd");
            for (size_t i = 0; it == pcs.end() && i < m.dicts.size(); ++i)
                it = pcs.find(m.dicts[i] + ".txd");
            if (it == pcs.end())
                it = pcs.find(mods.discDictionaryOf(base) + ".txd");
            return it == pcs.end() ? nullptr : it->second.below;
        }

        // the mapping of a PC model onto the disc's model (the worker, at a scan): which console parts it replaces, hides or keeps
        std::shared_ptr<Model> mapModel(ModDisc &mods, const std::string &base, const ModDisc::PcFile &dff,
                                        const std::unordered_map<std::string, ModDisc::PcFile> &pcs, std::string &log, bool discRef = false)
        {
            auto m = std::make_shared<Model>();
            m->discRef = discRef; // [sa] HOTSWAP
            m->name = base;
            m->mod = dff.mod;
            m->file = dff;
            if (auto it = pcs.find(base + ".txd"); it != pcs.end())
            {
                m->hasTxd = true;
                m->txd = it->second;
            }
            std::string err;
            const auto bytes = fileBytes(dff);
            if (!bytes || !parseDff(bytes->data(), bytes->size(), m->pc, err))
            {
                log += base + ".dff (" + dff.mod + "): PC file not readable: " + (bytes ? err : "read error") + "\n";
                return nullptr;
            }
            if (g_damRest)
                damagedAtOk(m->pc);
            std::vector<uint8_t> disc; // [sa] a cutscene.img model (cs*.dff) too
            // [sa] CARLOGIC S3: a vehicle's logic stand-in (the entry the game is served) is the console model: its frames sit where the PC file's do
            m->standIn = !discRef && sa::carlogic::enabled() && mods.logicStandIn(base + ".dff", disc);
            if (!m->standIn && !mods.discImgEntry(base + ".dff", disc, true))
            {
                log += base + ".dff: the disc's model not readable\n";
                return nullptr;
            }
            if (!parseDff(disc.data(), disc.size(), m->ps2, err))
            {
                log += base + ".dff: the disc's model not readable: " + err + "\n";
                return nullptr;
            }
            m->geoms.resize(m->ps2.geometries.size());
            // a skinned PC model of a skinned disc model (a ped): drawn with the console skeleton's bones
            if (g_pedMap)
            {
                const int pcSkin = skinnedAtomic(m->pc, true), ps2Skin = skinnedAtomic(m->ps2, false);
                if (pcSkin >= 0 && ps2Skin >= 0)
                {
                    if (!mapPed(*m, pcSkin, ps2Skin, log))
                        return nullptr;
                    stripGeometry(m->pc, false);
                    stripGeometry(m->ps2, false);
                    return m;
                }
                if (pcSkin >= 0 || ps2Skin >= 0)
                {
                    log += base + ".dff (" + dff.mod + "): not drawn: " + (pcSkin >= 0 ? "a skinned PC model for a disc model without skin"
                                                                                       : "a PC model without skin for a skinned disc model (a ped)") + "\n";
                    return nullptr;
                }
            }
            // atomics by frame name; a PC file with one atomic and no name in common is the console model's biggest atomic
            int bestPs2 = -1;
            uint32_t bestTris = 0;
            bool anyName = false;
            for (size_t i = 0; i < m->ps2.atomics.size(); ++i)
            {
                const auto &a = m->ps2.atomics[i];
                const std::string &fn = m->ps2.frames[size_t(a.frame)].name;
                if (m->ps2.geometries[size_t(a.geometry)].numTriangles > bestTris)
                {
                    bestTris = m->ps2.geometries[size_t(a.geometry)].numTriangles;
                    bestPs2 = static_cast<int>(i);
                }
                for (size_t j = 0; j < m->pc.atomics.size(); ++j)
                    if (m->pc.frames[size_t(m->pc.atomics[j].frame)].name == fn)
                        anyName = true;
            }
            // PC atomics by frame name, and by the names other PC models use for the same part (a "body" atomic below a
            // "chassis" dummy, "bonnet_hi_ok")
            auto pcAtomicOf = [&](const std::string &n) {
                for (size_t j = 0; j < m->pc.atomics.size(); ++j)
                    if (m->pc.frames[size_t(m->pc.atomics[j].frame)].name == n)
                        return static_cast<int>(j);
                return -1;
            };
            // [sa] such a bike with only a token front wheel mesh (wheel_front_org under half the rear's size): the wheel seen is
            // part of the body, so the front forks stay with the body too (turned with the handlebars they swung away from it)
            const int frontW = pcAtomicOf("wheel_front_org"), rearW = pcAtomicOf("wheel_rear_org");
            auto meshRadius = [&](int j) { return m->pc.geometries[size_t(m->pc.atomics[size_t(j)].geometry)].sphere[3]; };
            const bool frontInBody = frontW >= 0 && rearW >= 0 && meshRadius(frontW) < 0.5f * meshRadius(rearW);
            auto alias = [&](const std::string &n) {
                int j = pcAtomicOf(n);
                if (j < 0 && n == "chassis")
                    j = pcAtomicOf("body");
                if (j < 0 && n == "chassis")
                    j = pcAtomicOf("bodyshell");
                if (j < 0 && n == "chassis_vlo")
                    j = pcAtomicOf("body_vlo");
                // [sa] the mesh on a sibling named <part>_org, the part's own frame left empty (PC bikes: chassis_org,
                // forks_front_org, wheel_rear_org ...). Before: nothing matched, the disc bike was drawn with its parts pulled to
                // the PC file's places (a gap in front of the rear wheel)
                if (j < 0 && m->pc.findFrame(n) >= 0 && !(n == "forks_front" && frontInBody))
                    j = pcAtomicOf(n + "_org");
                if (j < 0 && n == "wheel") // one wheel of another name (wheel001, wheel_new, a lone wheel_rf)
                {
                    int found = -1, count = 0;
                    for (size_t a = 0; a < m->pc.atomics.size(); ++a)
                    {
                        const std::string &fn = m->pc.frames[size_t(m->pc.atomics[a].frame)].name;
                        if (fn.rfind("wheel", 0) == 0 && fn.find("steer") == std::string::npos && fn.find("_dummy") == std::string::npos)
                        {
                            found = static_cast<int>(a);
                            ++count;
                        }
                    }
                    if (count == 1)
                        return found;
                }
                if (j < 0) // bonnet_ok -> bonnet_hi_ok, chassis -> chassis_hi
                {
                    const size_t u = n.rfind('_');
                    const bool state = u != std::string::npos && (n.compare(u, 3, "_ok") == 0 || n.compare(u, 4, "_dam") == 0);
                    j = pcAtomicOf(state ? n.substr(0, u) + "_hi" + n.substr(u) : n + "_hi");
                }
                if (j < 0 && g_hinge == 1) // [sa] a PC file that spells the frame bonet_ok / bonet_dummy (one n): the bonnet
                {
                    const size_t at = n.find("bonnet");
                    if (at != std::string::npos)
                    {
                        const std::string alt = n.substr(0, at) + "bonet" + n.substr(at + 6);
                        j = pcAtomicOf(alt);
                        if (j < 0)
                        {
                            const size_t u = alt.rfind('_');
                            const bool state = u != std::string::npos && (alt.compare(u, 3, "_ok") == 0 || alt.compare(u, 4, "_dam") == 0);
                            j = pcAtomicOf(state ? alt.substr(0, u) + "_hi" + alt.substr(u) : alt + "_hi");
                        }
                    }
                }
                if (j < 0 && g_carParts.load(std::memory_order_relaxed)) // [sa] CARPARTS
                    j = sa::carlogic::pcPartAlias(m->pc, n);
                return j;
            };
            bool ps2Chassis = false;
            for (const auto &a : m->ps2.atomics)
                ps2Chassis |= m->ps2.frames[size_t(a.frame)].name == "chassis";
            const bool pcChassis = alias("chassis") >= 0;
            bool ps2PlainWheel = false;
            for (const auto &a : m->ps2.atomics)
                ps2PlainWheel |= m->ps2.frames[size_t(a.frame)].name == "wheel";
            int numberedWheels = 0;
            for (const auto &a : m->ps2.atomics)
                numberedWheels += isNumberedWheel(m->ps2.frames[size_t(a.frame)].name) ? 1 : 0;
            // the one console wheel part with a number in its name (wheel2) and no plain "wheel" part: that is the wheel
            const bool wheelN = g_wheelN && !ps2PlainWheel && numberedWheels == 1;
            auto ps2Name = [&](const std::string &n) { return wheelN && isNumberedWheel(n) ? std::string("wheel") : n; };
            // [sa] console parts the PC file has no frame of that name for (a door / bonnet / boot under another spelling): the
            // unclaimed PC atomic with the same state (_ok / _dam) whose hinge (its dummy frame, else itself) sits nearest the
            // console part's hinge, so the part follows its own hinge instead of hanging on the chassis
            std::unordered_map<size_t, int> hingeMatch; // console atomic index -> PC atomic index
            if (g_hinge && ps2Chassis)
            {
                std::vector<bool> claimed(m->pc.atomics.size(), false);
                for (const auto &a : m->ps2.atomics)
                {
                    const int c = alias(ps2Name(m->ps2.frames[size_t(a.frame)].name));
                    if (c >= 0)
                        claimed[size_t(c)] = true;
                }
                auto stateOf = [](const std::string &n) -> int {
                    return n.size() > 3 && n.compare(n.size() - 3, 3, "_ok") == 0 ? 1 : (n.size() > 4 && n.compare(n.size() - 4, 4, "_dam") == 0 ? 2 : 0);
                };
                auto hingePos = [](const Clump &s, int frame, float *out) {
                    int h = s.frames[size_t(frame)].parent;
                    const Frame &fr = h >= 0 ? s.frames[size_t(h)] : s.frames[size_t(frame)];
                    for (int c = 0; c < 3; ++c)
                        out[c] = fr.ltm.pos[c];
                };
                struct Pair
                {
                    float d;
                    size_t ci;
                    int pj;
                };
                std::vector<Pair> pairs;
                for (size_t i = 0; i < m->ps2.atomics.size(); ++i)
                {
                    const Frame &f2 = m->ps2.frames[size_t(m->ps2.atomics[i].frame)];
                    const int st = stateOf(f2.name);
                    if (!st || alias(ps2Name(f2.name)) >= 0 || f2.name.rfind("wheel", 0) == 0)
                        continue;
                    float cp[3];
                    hingePos(m->ps2, m->ps2.atomics[i].frame, cp);
                    for (size_t j = 0; j < m->pc.atomics.size(); ++j)
                    {
                        const std::string &pn = m->pc.frames[size_t(m->pc.atomics[j].frame)].name;
                        if (claimed[j] || stateOf(pn) != st || pn.rfind("wheel", 0) == 0)
                            continue;
                        // [sa] HINGEKIND: never a PC part of another kind (the RSQ's exhaust_ok sat 0.71 m from the hotring's
                        // bonnet hinge and was drawn as its bonnet)
                        if (g_hingeKind && sa::carlogic::partKind(pn) != sa::carlogic::partKind(f2.name) &&
                            sa::carlogic::partKind(pn) != sa::carlogic::PartKind::Other)
                            continue;
                        float pp[3];
                        hingePos(m->pc, m->pc.atomics[j].frame, pp);
                        const float d = sa_util::dist3(cp, pp);
                        if (d < 0.9f)
                            pairs.push_back({d, i, int(j)});
                    }
                }
                std::sort(pairs.begin(), pairs.end(), [](const Pair &a, const Pair &b) { return a.d < b.d; });
                std::vector<bool> usedPc(m->pc.atomics.size(), false);
                for (const Pair &p : pairs)
                    if (!hingeMatch.count(p.ci) && !usedPc[size_t(p.pj)])
                    {
                        hingeMatch[p.ci] = p.pj;
                        usedPc[size_t(p.pj)] = true;
                        m->notes.push_back("console part " + m->ps2.frames[size_t(m->ps2.atomics[p.ci].frame)].name + " matched to PC part " +
                                           m->pc.frames[size_t(m->pc.atomics[size_t(p.pj)].frame)].name + " by its hinge position (" + std::to_string(p.d) + " m)");
                    }
            }
            const bool hideMode = g_hide.load();
            // [sa] a one-part console model of a map object / building: the whole PC model is drawn with
            // it, whatever the PC file's frame names (its biggest atomic in the console part's place, the others hanging on it)
            // [sa] a world object: the building pipelines' 16-bit positions in its console meshes
            if (!ps2Chassis)
                for (const Geometry &pg : m->ps2.geometries)
                    for (const auto &pkt : pg.nativePackets)
                    {
                        const int f = firstUnpackFormat(pkt);
                        m->world |= f == 9 || f == 13;
                    }
            const bool singleConsole = m->ps2.atomics.size() == 1 && m->world && g_worldMap;
            auto skipForWorld = [&](size_t j) {
                const std::string &n = m->pc.frames[size_t(m->pc.atomics[j].frame)].name;
                const bool vlo = n.size() > 4 && n.compare(n.size() - 4, 4, "_vlo") == 0;
                return vlo || (g_damRest && okSibling(m->pc, m->pc.atomics[j].frame) >= 0);
            };
            for (size_t i = 0; i < m->ps2.atomics.size(); ++i)
            {
                const auto &a = m->ps2.atomics[i];
                const Frame &f2 = m->ps2.frames[size_t(a.frame)];
                const std::string f2name = ps2Name(f2.name);
                int pj = alias(f2name);
                if (pj < 0)
                    if (auto hm = hingeMatch.find(i); hm != hingeMatch.end())
                        pj = hm->second;
                // [sa] DAMOK: a damaged console part (door_lf_dam) of a PC model with no damaged variant of it (the Audi R8 has
                // only _ok parts): the PC part's intact variant, as the PC game keeps showing it, instead of no part at all (a
                // bonnet, door or bumper vanished at the first knock). SA_MODDRAW_DAMOK=0 / `moddraw damok off` (at the next registry)
                if (pj < 0 && ps2Chassis && g_damOk.load(std::memory_order_relaxed) && f2name.size() > 4 &&
                    f2name.compare(f2name.size() - 4, 4, "_dam") == 0)
                {
                    pj = alias(f2name.substr(0, f2name.size() - 4) + "_ok");
                    if (pj >= 0)
                        m->notes.push_back("console part " + f2.name + " drawn with the PC part " +
                                           m->pc.frames[size_t(m->pc.atomics[size_t(pj)].frame)].name + " (the PC model has no damaged one)");
                }
                if (pj < 0 && singleConsole && m->pc.atomics.size() > 1)
                {
                    uint32_t most = 0;
                    for (size_t j = 0; j < m->pc.atomics.size(); ++j)
                    {
                        const uint32_t t = m->pc.geometries[size_t(m->pc.atomics[j].geometry)].numTriangles;
                        if (!skipForWorld(j) && (pj < 0 || t > most))
                        {
                            pj = static_cast<int>(j);
                            most = t;
                        }
                    }
                }
                if (pj < 0 && singleConsole && m->pc.atomics.size() == 1)
                    pj = 0;
                // a one-part PC model (a weapon, an upgrade part) with no name in common: the console model's biggest part
                if (pj < 0 && !anyName && !ps2Chassis && m->pc.atomics.size() == 1 && static_cast<int>(i) == bestPs2)
                    pj = 0;
                // an upgrade part whose PC frames carry another part's name (copied from another car: fbmp_a_l in
                // fbmp_a_f.dff): the intact part to the intact part, the damaged to the damaged
                if (pj < 0 && !anyName && !ps2Chassis && m->pc.atomics.size() == 2)
                {
                    auto dam = [](const std::string &n) { return n.size() > 4 && n.compare(n.size() - 4, 4, "_dam") == 0; };
                    const bool d0 = dam(m->pc.frames[size_t(m->pc.atomics[0].frame)].name), d1 = dam(m->pc.frames[size_t(m->pc.atomics[1].frame)].name);
                    if (d0 != d1)
                        pj = (dam(f2.name) == d0) ? 0 : 1;
                }
                GeomMap &g = m->geoms[size_t(a.geometry)];
                if (pj < 0)
                {
                    if (pcChassis && g.pcAtomic < 0 && hideMode && (!keepConsolePart(f2name) || (frontInBody && f2name == "forks_front")))
                    {
                        g.hide = true;
                        m->notes.push_back("console part hidden (the PC model has none): " + f2.name);
                    }
                    else
                        m->notes.push_back("console part kept: " + f2.name);
                    continue;
                }
                if (g.pcAtomic >= 0)
                    continue; // a geometry two console atomics share: the first name wins
                g.hide = false;
                g.pcAtomic = pj;
                const Frame &f1 = m->pc.frames[size_t(m->pc.atomics[size_t(pj)].frame)];
                g.ps2Ltm = f2.ltm;
                if (f2name == "wheel")
                {
                    // the game draws this one geometry at every wheel dummy: the PC wheel in its dummy's space
                    g.sharedWheel = true;
                    const int parent = f1.parent;
                    const bool dummy = parent >= 0 && m->pc.frames[size_t(parent)].name.size() > 6 &&
                                       m->pc.frames[size_t(parent)].name.compare(m->pc.frames[size_t(parent)].name.size() - 6, 6, "_dummy") == 0;
                    g.pcRef = dummy ? m->pc.frames[size_t(parent)].ltm : f1.ltm;
                    g.fallback = Mat{};
                    if (dummy)
                    {
                        g.wheelConv = true;
                        g.wheelLocalInv = inverse(f1.local);
                    }
                }
                else
                {
                    g.pcRef = f1.ltm;
                    g.fallback = mul(inverse(f2.ltm), f1.ltm); // the PC part's rest pose relative to the console part's
                }
                g.parts.push_back(Part{pj, mul(inverse(g.pcRef), f1.ltm)});
                if (f2name == "wheel_front" || f2name == "wheel_rear")
                    axleCentre(m->pc.geometries[size_t(m->pc.atomics[size_t(pj)].geometry)], g.spin);
                if (f2.name == "chassis")
                {
                    m->chassisGeom = a.geometry;
                    m->ps2Chassis = f2.ltm;
                    m->radius = std::max(1.0f, m->ps2.geometries[size_t(a.geometry)].sphere[3]);
                }
                if (f2.name == "chassis_vlo")
                    m->chassisVloGeom = a.geometry;
            }
            for (const auto &f : m->ps2.frames) // [sa] CARLIT
                if (f.name == "chassis")
                    m->consoleCar = true;
            // [sa] WHEELZ bogies: the bogie_front geometry also at the bogie_rear frame (see g_bogies)
            if (g_bogies.load(std::memory_order_relaxed) && ps2Chassis)
                for (const auto &a : m->ps2.atomics)
                {
                    if (m->ps2.frames[size_t(a.frame)].name != "bogie_front" || size_t(a.geometry) >= m->geoms.size())
                        continue;
                    const int r2 = m->ps2.findFrame("bogie_rear");
                    bool rearOwn = false;
                    for (const auto &b : m->ps2.atomics)
                        rearOwn |= b.frame == r2;
                    const GeomMap &g = m->geoms[size_t(a.geometry)];
                    if (r2 < 0 || rearOwn || g.pcAtomic < 0 || g.hide || g.sharedWheel || !g.instances.empty())
                        continue;
                    GeomMap v;
                    v.ps2Ltm = m->ps2.frames[size_t(r2)].ltm;
                    const int f1 = m->pc.findFrame("bogie_front"), r1 = m->pc.findFrame("bogie_rear");
                    int rearAtomic = -1;
                    for (size_t j = 0; j < m->pc.atomics.size() && r1 >= 0; ++j)
                        if (m->pc.atomics[j].frame == r1)
                            rearAtomic = static_cast<int>(j);
                    if (rearAtomic >= 0)
                    {
                        // a PC file with a rear bogie of its own
                        v.pcAtomic = rearAtomic;
                        v.pcRef = m->pc.frames[size_t(r1)].ltm;
                        v.parts.push_back(Part{rearAtomic, Mat{}});
                    }
                    else
                    {
                        // the front bogie's PC part at the rear frame, with its offset from its own frame
                        const Mat pcFront = f1 >= 0 ? m->pc.frames[size_t(f1)].ltm : g.pcRef;
                        const Mat pcRear = r1 >= 0 ? m->pc.frames[size_t(r1)].ltm : mul(v.ps2Ltm, mul(inverse(g.ps2Ltm), pcFront));
                        v.pcAtomic = g.pcAtomic;
                        v.pcRef = mul(pcRear, mul(inverse(pcFront), g.pcRef));
                        v.parts = g.parts;
                    }
                    v.fallback = mul(inverse(v.ps2Ltm), v.pcRef);
                    m->notes.push_back(std::string("bogies: bogie_front also drawn at bogie_rear (") + (r1 >= 0 ? "PC frame" : "console offset") +
                                       (rearAtomic >= 0 ? ", PC part of its own)" : ")"));
                    const int vi = static_cast<int>(m->geoms.size());
                    m->geoms.push_back(std::move(v));
                    m->geoms[size_t(a.geometry)].instances.push_back(vi);
                    break;
                }
            // the wheel dummies, for the console wheel drawn at each of them; a PC model with one wheel per dummy (wheel_lf,
            // wheel_lb02 ...) gets each drawn at its own dummy (extra geometry entries after the console's)
            int ps2Wheel = -1;
            for (const auto &a : m->ps2.atomics)
                if (ps2Name(m->ps2.frames[size_t(a.frame)].name) == "wheel")
                    ps2Wheel = a.geometry;
            // [sa] HDCARS4 multiwheel: PC "wheel" atomics each below a wheel dummy of its own (2 or more), and the PC file's four
            // corner wheel dummies (a console dummy beyond them gets no wheel)
            const bool multiOn = g_multiWheel.load(std::memory_order_relaxed);
            auto wheelBelow = [&](int dummyFrame) {
                for (size_t j = 0; j < m->pc.atomics.size(); ++j)
                {
                    const Frame &fr = m->pc.frames[size_t(m->pc.atomics[j].frame)];
                    if (fr.name == "wheel" && fr.parent == dummyFrame)
                        return static_cast<int>(j);
                }
                return -1;
            };
            int pcWheelsBelowDummies = 0, pcCorners = 0;
            for (const char *c : {"wheel_lf_dummy", "wheel_rf_dummy", "wheel_lb_dummy", "wheel_rb_dummy"})
                if (const int pf = m->pc.findFrame(c); pf >= 0)
                {
                    ++pcCorners;
                    pcWheelsBelowDummies += wheelBelow(pf) >= 0 ? 1 : 0;
                }
            const bool multiWheel = multiOn && ps2Wheel >= 0 && pcWheelsBelowDummies >= 2;
            if (multiWheel)
                m->notes.push_back("multiwheel: " + std::to_string(pcWheelsBelowDummies) + " PC wheels each drawn at its own dummy");
            for (const Frame &f : m->ps2.frames)
                if (f.name.rfind("wheel_", 0) == 0 && f.name.size() > 6 && f.name.compare(f.name.size() - 6, 6, "_dummy") == 0)
                {
                    const int pf = m->pc.findFrame(f.name);
                    WheelDummy w{f.ltm, pf >= 0 ? m->pc.frames[size_t(pf)].ltm : f.ltm};
                    if (multiOn && pf < 0 && pcCorners == 4 && ps2Wheel >= 0)
                    {
                        w.pcLacks = true;
                        m->notes.push_back("multiwheel: no wheel at " + f.name + " (the PC model has no such dummy)");
                    }
                    if (multiWheel && pf >= 0)
                        if (const int j = wheelBelow(pf); j >= 0)
                        {
                            GeomMap v;
                            v.pcAtomic = j;
                            v.ps2Ltm = f.ltm;
                            v.pcRef = m->pc.frames[size_t(m->pc.atomics[size_t(j)].frame)].ltm;
                            v.fallback = Mat{};
                            v.parts.push_back(Part{j, Mat{}});
                            w.geom = static_cast<int>(m->geoms.size());
                            m->geoms.push_back(std::move(v));
                        }
                    if (pf >= 0 && m->pc.frames[size_t(pf)].parent >= 0)
                    {
                        w.pcParentLin = m->pc.frames[size_t(m->pc.frames[size_t(pf)].parent)].ltm;
                        for (int k = 0; k < 3; ++k)
                            w.pcParentLin.pos[k] = 0.0f;
                    }
                    const std::string own = f.name.substr(0, f.name.size() - 6); // wheel_lf
                    if (ps2Wheel >= 0 && alias("wheel") < 0)
                        for (size_t j = 0; j < m->pc.atomics.size() && w.geom < 0; ++j)
                        {
                            const Frame &pfr = m->pc.frames[size_t(m->pc.atomics[j].frame)];
                            if (pfr.name.rfind(own, 0) == 0 && pfr.name.find("_dummy") == std::string::npos)
                            {
                                GeomMap v;
                                v.pcAtomic = static_cast<int>(j);
                                v.ps2Ltm = f.ltm;
                                v.pcRef = pfr.ltm;
                                v.fallback = Mat{};
                                v.parts.push_back(Part{static_cast<int>(j), Mat{}});
                                w.geom = static_cast<int>(m->geoms.size());
                                m->geoms.push_back(std::move(v));
                                if (m->geoms[size_t(ps2Wheel)].pcAtomic < 0)
                                {
                                    // the console wheel is replaced by these (unplaced: the first of them)
                                    GeomMap &g = m->geoms[size_t(ps2Wheel)];
                                    g.pcAtomic = static_cast<int>(j);
                                    g.sharedWheel = true;
                                    g.hide = false;
                                    g.ps2Ltm = f.ltm;
                                    g.pcRef = pfr.ltm;
                                    g.fallback = Mat{};
                                    g.parts.push_back(Part{static_cast<int>(j), Mat{}});
                                    m->notes.push_back("console wheel drawn as the PC model's own wheel at each dummy");
                                }
                            }
                        }
                    // [sa] a mesh named for its corner below that dummy, of tyre size, beside the one shared "wheel" (a front left
                    // wheel, a pair of rear tyres of its own): that corner's wheel, turning with it. Before: the shared wheel there
                    // too, and this mesh hung still on the chassis (switch: multiwheel)
                    if (multiOn && pf >= 0 && ps2Wheel >= 0 && w.geom < 0 && m->geoms[size_t(ps2Wheel)].sharedWheel)
                        for (size_t j = 0; j < m->pc.atomics.size() && w.geom < 0; ++j)
                        {
                            const Frame &pfr = m->pc.frames[size_t(m->pc.atomics[j].frame)];
                            auto radius = [&](int atomic) { return m->pc.geometries[size_t(m->pc.atomics[size_t(atomic)].geometry)].sphere[3]; };
                            if (pfr.parent != pf || pfr.name != own || radius(static_cast<int>(j)) < 0.85f * radius(m->geoms[size_t(ps2Wheel)].pcAtomic))
                                continue;
                            GeomMap v;
                            v.pcAtomic = static_cast<int>(j);
                            v.ps2Ltm = f.ltm;
                            v.pcRef = pfr.ltm;
                            v.fallback = Mat{};
                            v.parts.push_back(Part{static_cast<int>(j), Mat{}});
                            w.geom = static_cast<int>(m->geoms.size());
                            w.ownOnce = true;
                            m->geoms.push_back(std::move(v));
                            m->notes.push_back("wheel of its own at " + f.name + ": " + pfr.name);
                        }
                    m->wheels.push_back(w);
                    m->wheelNames.push_back(f.name);
                }
            {
                // [sa] the PC model's wheel dummies' mean height against the console's (only dummies the PC file has)
                float sum = 0;
                int n = 0;
                for (const Frame &f : m->ps2.frames)
                    if (f.name.rfind("wheel_", 0) == 0 && f.name.size() > 6 && f.name.compare(f.name.size() - 6, 6, "_dummy") == 0)
                        if (const int pf = m->pc.findFrame(f.name); pf >= 0)
                        {
                            sum += f.ltm.pos[2] - m->pc.frames[size_t(pf)].ltm.pos[2];
                            ++n;
                        }
                const float dz = n ? sum / float(n) : 0.0f;
                m->fitZ = std::fabs(dz) >= 0.02f && std::fabs(dz) <= 0.8f ? dz : 0.0f;
            }
            // PC atomics without a console part: drawn with the mapped part whose PC frame is their nearest ancestor (else the
            // chassis), placed by their rest position relative to it
            for (size_t j = 0; j < m->pc.atomics.size(); ++j)
            {
                bool used = false;
                for (const auto &g : m->geoms)
                    used |= g.pcAtomic == static_cast<int>(j);
                if (used)
                    continue;
                const int fj = m->pc.atomics[j].frame;
                if (g_damRest && okSibling(m->pc, fj) >= 0)
                {
                    // [sa] a damaged variant the console model has no part for: never shown (its intact one is)
                    m->notes.push_back("PC part not drawn (a damaged variant the console model lacks): " + m->pc.frames[size_t(fj)].name);
                    continue;
                }
                int host = -1;
                for (int f = fj; f >= 0 && host < 0; f = m->pc.frames[size_t(f)].parent)
                    for (size_t g = 0; g < m->geoms.size() && host < 0; ++g)
                        if (m->geoms[g].pcAtomic >= 0 && m->pc.atomics[size_t(m->geoms[g].pcAtomic)].frame == f)
                            host = static_cast<int>(g);
                std::string hostName;
                for (size_t i = 0; i < m->ps2.atomics.size(); ++i)
                {
                    const auto &a = m->ps2.atomics[i];
                    const std::string &fn = m->ps2.frames[size_t(a.frame)].name;
                    if (host < 0 && fn == "chassis" && m->geoms[size_t(a.geometry)].pcAtomic >= 0)
                        host = a.geometry;
                    if (host < 0 && singleConsole && m->geoms[size_t(a.geometry)].pcAtomic >= 0)
                    {
                        if (skipForWorld(j))
                            break;
                        host = a.geometry; // [sa] the one console part of a map object
                    }
                    if (a.geometry == host && hostName.empty())
                        hostName = fn;
                }
                if (g_carFix && host >= 0 && hostName.size() > 4 && hostName.compare(hostName.size() - 4, 4, "_dam") != 0 && inDamBranch(m->pc, fj))
                {
                    // [sa] a layer of a damaged panel (rust_rf_dam under wing_rf_dam) on an intact console part: it would
                    // draw over the intact panel's own layer all the time
                    m->notes.push_back("PC part not drawn (below a damaged panel, the console part is intact): " + m->pc.frames[size_t(fj)].name);
                    continue;
                }
                if (g_carFix && ps2Chassis && isExtraFrame(m->pc.frames[size_t(fj)].name))
                {
                    // [sa] extraN: one of the variations the game picks per car; the console model has no such part, so the
                    // game never chose it: not drawn (it sat on every car of the model)
                    m->notes.push_back("PC part not drawn (a variation part the console model lacks): " + m->pc.frames[size_t(fj)].name);
                    continue;
                }
                if (host < 0)
                {
                    m->notes.push_back("PC part not drawn (no console part to hang it on): " + m->pc.frames[size_t(fj)].name);
                    continue;
                }
                m->geoms[size_t(host)].parts.push_back(Part{static_cast<int>(j), mul(inverse(m->geoms[size_t(host)].pcRef), m->pc.frames[size_t(fj)].ltm)});
                m->notes.push_back("PC part " + m->pc.frames[size_t(fj)].name + " drawn with the console part " + hostName);
                // [sa] DAMOK: the console part's twin (bump_rear_ok beside bump_rear_dam) draws the same PC part, so it takes the
                // hanging parts too; only the first of the two had them (the Audi R8's plate, rear window and door glass showed
                // with a damaged console part only)
                const auto base = [](const std::string &n) {
                    for (const char *suf : {"_ok", "_dam"})
                        if (const size_t l = std::strlen(suf); n.size() > l && n.compare(n.size() - l, l, suf) == 0)
                            return n.substr(0, n.size() - l);
                    return std::string();
                };
                if (const std::string hb = base(hostName); !hb.empty())
                    for (const auto &a : m->ps2.atomics)
                    {
                        const std::string &fn = m->ps2.frames[size_t(a.frame)].name;
                        if (a.geometry != host && fn != hostName && base(fn) == hb && m->geoms[size_t(a.geometry)].pcAtomic == m->geoms[size_t(host)].pcAtomic)
                        {
                            GeomMap &tw = m->geoms[size_t(a.geometry)];
                            if (std::none_of(tw.parts.begin(), tw.parts.end(), [&](const Part &pt) { return pt.pcAtomic == static_cast<int>(j); }))
                            {
                                tw.parts.push_back(Part{static_cast<int>(j), mul(inverse(tw.pcRef), m->pc.frames[size_t(fj)].ltm)});
                                m->notes.push_back("PC part " + m->pc.frames[size_t(fj)].name + " drawn with the console part " + fn + " too");
                            }
                        }
                    }
            }
            // the console meshes the drawer recognises at draw time
            for (size_t g = 0; g < m->ps2.geometries.size(); ++g)
            {
                const GeomMap &gm = m->geoms[g];
                if (gm.pcAtomic < 0 && !gm.hide)
                    continue;
                const Geometry &pg = m->ps2.geometries[g];
                if (gm.pcAtomic >= 0)
                {
                    m->ps2Tris += pg.numTriangles;
                    for (const Part &pt : gm.parts)
                        m->pcTris += m->pc.geometries[size_t(m->pc.atomics[size_t(pt.pcAtomic)].geometry)].numTriangles;
                }
                for (size_t k = 0; k < pg.nativePackets.size(); ++k)
                {
                    SlotDef s;
                    if (!signature(pg.nativePackets[k].data(), pg.nativePackets[k].size(), true, s.sig))
                    {
                        m->notes.push_back("console mesh not recognisable: geometry " + std::to_string(g) + " mesh " + std::to_string(k));
                        continue;
                    }
                    s.geom = static_cast<int>(g);
                    s.mesh = static_cast<int>(k);
                    s.numMeshes = static_cast<int>(pg.nativePackets.size());
                    s.hide = gm.hide;
                    const uint32_t mat = k < pg.nativeMeshMaterial.size() ? pg.nativeMeshMaterial[k] : 0u;
                    if (mat < pg.materials.size())
                    {
                        std::memcpy(s.matColor, pg.materials[mat].color, 4);
                        if (isTag(rgbOf(s.matColor)))
                            s.tag = rgbOf(s.matColor);
                    }
                    m->slots.push_back(s);
                }
            }
            if (m->chassisGeom >= 0)
                recordBounds(*m, *bytes);
            stripGeometry(m->pc, false);
            stripGeometry(m->ps2, false);
            return m;
        }

        // ---- the registry: every PC model of the current scan, swapped whole after a rescan ---------------------------
        // [sa] the game's model key (CKeyGen::GetUppercaseKey: CRC-32 of the upper-case name, no final xor): CBaseModelInfo +4
        uint32_t modelKey(const std::string &name) { return ::gtasa::keygen::uppercaseKey(name); } // src/game/sa_keygen.h
        struct Slot
        {
            Model *model = nullptr; // owned by the registry
            int modelIndex = 0;
            int geom = 0, mesh = 0, numMeshes = 0;
            uint32_t tag = 0;
            uint8_t matColor[4] = {255, 255, 255, 255};
            bool hide = false;
            bool ped = false;
            uint64_t sig = 0; // [sa] its console mesh's signature (several disc models can share a mesh)
            bool shared = false; // [sa] car identity: another model of the registry has a console mesh with this signature
        };
        std::atomic<uint64_t> g_regUidNext{1}; // [sa] a registry's unique id (the chain walk's cache must not trust a reused address)
        struct Registry
        {
            const uint64_t uid = g_regUidNext.fetch_add(1, std::memory_order_relaxed);
            uint32_t parity = 0; // the mark imm's bit kSlotBits: the registry its slot index belongs to
            uint64_t modsGen = 0;
            std::vector<std::shared_ptr<Model>> models;
            std::vector<Slot> slots;
            std::unordered_multimap<uint64_t, int> bySig;
            std::unordered_map<uint32_t, int> byKey; // [sa] car identity: the game's model key (hash of the upper-case name) -> models index
            std::unordered_map<std::string, ModDisc::PcFile> pcs; // every PC file of the scan (texture fallbacks)
            std::mutex indexMutex;
            bool indexed = false;
            std::unordered_map<std::string, std::string> texIndex; // texture name -> dictionary (pcs key), made when first needed
            int64_t buildMs = 0;
            // [sa] CARS8 resident hold: a rescan changed a car's CARLOGIC stand-in (mod turned off / on / replaced) while the game
            // had the model in memory. The game keeps the model it was served until it lets it go, so the drawer keeps drawing as
            // it was served: the old PC model (held), or the console car without the new one (suppressed). Released when the
            // model is no longer in memory or its loaded data changed (collision box + vehicle dummies, `guestStateOf`)
            struct Hold
            {
                std::string name;
                int id = -1;
                uint64_t state = 0; // guestStateOf when the hold began
                bool suppress = false; // true: the new PC model waits; false: the old one is still drawn
                bool discRef = false;  // [sa] HOTSWAP: (suppress) the new PC model is drawn now, mapped onto the disc's model
            };
            std::vector<Hold> holds;
            // [sa] HOTSWAP: cars whose stand-in the game still had when their mod went off (name -> guestStateOf then). Turned on
            // again before the game let the model go: the game has the stand-in, so the PC model is mapped onto it (no disc_ref)
            std::unordered_map<std::string, uint64_t> standInKept;
            // [sa] CARS9 frame fix (sa_framefix.h): of those cars, the frame layout the frame fix gave the game (the disc's)
            std::unordered_map<std::string, std::shared_ptr<const std::vector<Frame>>> framesKept;
        };
        // [sa] CARS8: SA_MODDRAW_HOLD=0 / `moddraw hold off`: a rescan swaps every car at once, as before (a car the game still
        // holds as the stand-in then shows its console parts at the PC pivots: bumpers sticking out like wings)
        std::atomic<bool> g_hold{sa_env::defaultOn("SA_MODDRAW_HOLD")};
        // [sa] HOTSWAP: a car mod turned off / on at runtime changes the cars at once (the CARS8 hold kept the old look until the
        // game loaded the model again, i.e. while any such car existed: the user saw no change). Off: the old PC model is dropped
        // (no old_pc hold). On while the game has the disc's model: the new PC model is mapped onto the disc's model and drawn,
        // and mapped onto the stand-in when the game loads the car again. SA_MODDRAW_HOTSWAP=0 / `moddraw hotswap off`: CARS8 hold
        std::atomic<bool> g_hotSwap{sa_env::defaultOn("SA_MODDRAW_HOTSWAP")};
        // [sa] CUTCAR: a cutscene shows its cars as models of CUTSCENE.IMG (csgreenwood, cscopcarla92, cstaxi92: clump objects of
        // the cutscene, not the game's vehicle models), so a PC car mod (greenwoo.dff) did not reach them: the cutscene drew the
        // console car. Each cutscene car whose name leads to a car the mods draw (cs + the name, a trailing number left out, or
        // the vehicle's name as its start: greenwoo for csgreenwood) gets that PC file mapped onto its own disc model, unless a
        // PC cs*.dff of it is installed. The models of CUTSCENE.IMG are known to the car identity by their keys (g_cutKeys), so
        // a mesh they share with a game vehicle (the cutscene police car's wheels are feltzer's) is theirs, not that vehicle's
        // HD part. SA_MODDRAW_CUTCAR=0 / `moddraw cutcar off` + `moddraw reload`: as before.
        std::atomic<bool> g_cutCar{sa_env::defaultOn("SA_MODDRAW_CUTCAR")};
        std::atomic<uint64_t> g_cutAliases{0}; // cutscene cars drawn with a PC vehicle's file (the last registry)
        std::shared_ptr<const std::unordered_set<uint32_t>> g_cutKeys; // std::atomic_load / store: the keys of CUTSCENE.IMG's models
        // the car of the mods a cutscene car stands for ("" none): `cars` = the names of the PC car models
        std::string cutCarVehicle(const std::string &cs, const std::unordered_set<std::string> &cars)
        {
            if (cs.size() < 4 || cs.compare(0, 2, "cs") != 0)
                return {};
            std::string s = cs.substr(2);
            if (cars.count(s))
                return s;
            while (!s.empty() && std::isdigit(static_cast<unsigned char>(s.back())))
                s.pop_back();
            if (cars.count(s))
                return s;
            std::string best;
            for (const std::string &c : cars)
                if (c.size() >= 5 && c.size() > best.size() && s.size() > c.size() && s.compare(0, c.size(), c) == 0)
                    best = c;
            return best;
        }
        std::atomic<uint64_t> g_holdsMade{0}, g_holdsReleased{0};
        // [sa] CARS9: the game's first car of a loaded model (CAutomobile::SetupSuspensionLines) lowers the model's collision box
        // min z and grows its sphere radius to take in the suspension lines. A car held as the stand-in whose first car came after
        // the hold began (a model streamed in with no car yet: voodoo, picador, police) then looked "loaded again", the hold ended
        // and its console parts showed at the PC pivots (wings). On: those two floats are left out of the state.
        // SA_MODDRAW_HOLDSTABLE=0 / `moddraw holdstable off`: the whole box and sphere, as before
        std::atomic<bool> g_holdStable{sa_env::defaultOn("SA_MODDRAW_HOLDSTABLE")};
        // what the game holds for the vehicle model with this name: 0 = not in memory, else a hash of what the loaded DFF
        // decided (the collision box and the vehicle dummies: lamps, seats, exhaust, which a stand-in moves). Not the clump's
        // address: an unload and a load again often get the same block (seen with `trainer modreload`). Model info: +4 key,
        // +0x14 collision model (+0 box, sphere: 0x28 bytes), +0x1C clump, +0x5C vehicle struct (dummies: 0xC0 bytes)
        uint64_t guestStateOf(const std::string &name, int &id)
        {
            auto rd = [](uint32_t a) {
                uint32_t v = 0;
                if (g_ram && uint64_t(a) + 4u <= PS2_RAM_SIZE)
                    std::memcpy(&v, g_ram + a, 4);
                return v;
            };
            const uint32_t key = modelKey(name);
            if (id < 0)
                for (uint32_t i = 0; i < ::gtasa::wideids::kModelSlots && id < 0; ++i)
                {
                    const uint32_t mi = rd(::gtasa::wideids::kModelInfoPtrs + 4u * i);
                    if (mi && uint64_t(mi) + 0x20u <= PS2_RAM_SIZE && rd(mi + 4u) == key)
                        id = int(i);
                }
            if (id < 0)
                return 0u;
            const uint32_t mi = rd(::gtasa::wideids::kModelInfoPtrs + 4u * uint32_t(id));
            if (!mi || uint64_t(mi) + 0x60u > PS2_RAM_SIZE || rd(mi + 4u) != key || !rd(mi + 0x1Cu))
                return 0u;
            const uint32_t col = rd(mi + 0x14u), vs = rd(mi + 0x5Cu);
            uint64_t h = fnv(&key, 4);
            if (col && uint64_t(col) + 0x28u <= PS2_RAM_SIZE)
            {
                if (g_holdStable.load(std::memory_order_relaxed)) // [sa] CARS9: box min x y, max xyz, sphere centre (not min z +8, radius +0x24)
                    h = fnv(g_ram + col + 0x0Cu, 0x18, fnv(g_ram + col, 8, h));
                else
                    h = fnv(g_ram + col, 0x28, h);
            }
            if (vs && uint64_t(vs) + 0xC0u <= PS2_RAM_SIZE)
                h = fnv(g_ram + vs, 0xC0, h);
            return h ? h : 1u;
        }
        // a mark's imm: the registry's slot index (kSlotBits) and, above it, the registry's parity. The slot count is bounded
        // by the console meshes of the disc models that have a PC model (about 120 bytes each here); the width only has to
        // exceed that (15 bits did not: an HD total conversion left half the vehicles as the disc's)
        constexpr uint32_t kSlotBits = 24;
        constexpr uint32_t kMaxSlots = (1u << kSlotBits) - 1u; // also "no slot": a mark that only hides its mesh
        static_assert(kSlotBits < ps2chain::kMarkImmBits, "slot and parity must fit a mark's imm");
        std::shared_ptr<Registry> g_cur;     // std::atomic_load / store
        std::shared_ptr<Registry> g_regs[2]; // by parity: marks already in the stream may name the previous registry
        std::mutex g_regsMutex;
        std::atomic<uint64_t> g_builtGen{0};
        std::atomic<uint64_t> g_keptRegs{0}; // rescans that left the registry as it was
        std::atomic<uint64_t> g_asked{0}; // the scan a rebuild was last asked for
        std::atomic<int64_t> g_lastSwapMs{0};
        std::atomic<uint64_t> g_swaps{0};

        std::shared_ptr<Registry> current() { return std::atomic_load(&g_cur); }

        // ---- the worker thread: scans and model loads ---------------------------------------------------------
        std::mutex g_workMutex;
        std::condition_variable g_workCv;
        std::deque<std::shared_ptr<Model>> g_loadQueue;
        bool g_rebuild = false;
        std::atomic<int> g_loading{0};
        // [sa] parallel loads: SA_MODDRAW_WORKERS=N (default min(4, hardware threads - 2), at least 1 = the old single worker). Worker 0 also makes
        // the registry; a rebuild waits for the loads in flight (g_loadGate), as it did when one worker did both.
        std::shared_mutex g_loadGate;
        std::mutex g_evictMutex, g_latMutex;
        std::vector<int32_t> g_latMs; // ms from the request to ready, the last 4096 loads
        int g_workers = 1;
        // the queued model to load next: the most asked for per triangle (a small model nearly on screen first, a 200 MB road last); the
        // queue is short, so a scan. g_workMutex held.
        std::shared_ptr<Model> takeBest()
        {
            size_t best = 0;
            double bestScore = -1.0;
            for (size_t i = 0; i < g_loadQueue.size(); ++i)
            {
                const Model &q = *g_loadQueue[i];
                const double score = (1.0 + q.demand.load(std::memory_order_relaxed)) / (1.0 + double(q.pcTris));
                if (score > bestScore)
                    bestScore = score, best = i;
            }
            std::shared_ptr<Model> m = std::move(g_loadQueue[best]);
            g_loadQueue.erase(g_loadQueue.begin() + std::ptrdiff_t(best));
            return m;
        }
        std::atomic<uint64_t> g_loads{0}, g_loadFails{0}, g_evictions{0};
        std::atomic<int64_t> g_loadMsTotal{0}, g_loadMsMax{0};
        int64_t g_budgetBytes = int64_t(768) << 20; // [sa] 768 MB (was 1536: footprint reached 3 GB in long sessions)
        std::atomic<uint32_t> g_serial{1};
        constexpr uint32_t kSerialMask = (1u << 23) - 1u; // bits 32..54 of a mesh key; bit 55: worldKey

        void requestLoad(const std::shared_ptr<Model> &m)
        {
            int expect = 0;
            if (!m->state.compare_exchange_strong(expect, 1))
                return;
            m->demand = 0;
            m->reqMs = nowMs();
            {
                std::lock_guard<std::mutex> lock(g_workMutex);
                g_loadQueue.push_back(m);
            }
            g_workCv.notify_one();
        }

        void requestRebuild()
        {
            {
                std::lock_guard<std::mutex> lock(g_workMutex);
                g_rebuild = true;
            }
            g_workCv.notify_all();
        }

        void ensureIndex(Registry &reg)
        {
            std::lock_guard<std::mutex> lock(reg.indexMutex);
            if (reg.indexed)
                return;
            reg.indexed = true;
            std::vector<std::string> names;
            for (const auto &[k, f] : reg.pcs)
                if (k.size() > 4 && k.compare(k.size() - 4, 4, ".txd") == 0 && k != "vehicle.txd" && k != "vehshare.txd" && sa::imgtxd::textureNames(f.path, f.offset, f.length, names))
                    for (const std::string &n : names)
                        reg.texIndex.emplace(n, k);
        }

        void buildMeshes(const Model &m, const Clump &pc, int geom, Loaded &out, uint32_t serial)
        {
            const GeomMap &gm = m.geoms[size_t(geom)];
            for (const Part &part : gm.parts)
            {
                const Atomic &at = pc.atomics[size_t(part.pcAtomic)];
                const Geometry &g = pc.geometries[size_t(at.geometry)];
                const Mat &C = part.correction;
                // [sa] vehicle features: a steering wheel (ImVehFt naming: movsteer, movsteer_<factor>) turns about its
                // frame's y axis (the steering column)
                const std::string &frameName = pc.frames[size_t(at.frame)].name;
                const bool steerPart = frameName.rfind("movsteer", 0) == 0;
                float steerFactor = 1.0f;
                if (steerPart && frameName.size() > 9 && frameName[8] == '_')
                {
                    const float f = static_cast<float>(std::atof(frameName.c_str() + 9));
                    if (f > 0.05f && f < 20.0f)
                        steerFactor = f;
                }
                std::vector<float> xv(size_t(g.numVertices) * 12, 0.0f);
                for (uint32_t v = 0; v < g.numVertices; ++v)
                {
                    float *o = &xv[size_t(v) * 12];
                    apply(C, &g.positions[size_t(v) * 3], o);
                    if (!g.uv[0].empty())
                    {
                        o[3] = g.uv[0][size_t(v) * 2];
                        o[4] = g.uv[0][size_t(v) * 2 + 1];
                    }
                    o[5] = 1.0f;
                    applyDir(C, &g.normals[size_t(v) * 3], o + 6);
                    normalize3(o + 6);
                    if (m.world)
                    {
                        // [sa] world objects: the prelit day colour and SA's night colour (extra vertex colours); a model
                        // without them gets a plain light from above (brighter on top, darker at night). As dim as the console's
                        // own prelight: the program halves it and adds the ambient, and 150..220 drew such a model (a PC house
                        // with its hill) twice as bright as the ground around it
                        uint8_t day[4], night[4];
                        if (g.prelit.size() >= size_t(v + 1) * 4)
                            std::memcpy(day, &g.prelit[size_t(v) * 4], 4);
                        else
                        {
                            const float up = std::max(0.0f, o[8]);
                            const uint8_t lv = static_cast<uint8_t>(std::clamp(80.0f + 40.0f * up, 0.0f, 255.0f));
                            day[0] = day[1] = day[2] = lv;
                            day[3] = 255;
                        }
                        if (g.nightPrelit.size() >= size_t(v + 1) * 4)
                            std::memcpy(night, &g.nightPrelit[size_t(v) * 4], 4);
                        else if (g.prelit.size() >= size_t(v + 1) * 4)
                            std::memcpy(night, day, 4);
                        else
                        {
                            for (int c = 0; c < 3; ++c)
                                night[c] = static_cast<uint8_t>(day[c] * 0.45f);
                            night[3] = 255;
                        }
                        std::memcpy(o + 9, day, 4);
                        std::memcpy(o + 10, night, 4);
                    }
                }
                for (size_t k = 0; k < g.meshes.size(); ++k)
                {
                    const Mesh &mesh = g.meshes[k];
                    DrawMesh d;
                    d.material = mesh.material;
                    d.geometry = at.geometry;
                    d.key = (0xF3ull << 56) | (uint64_t(serial & kSerialMask) << 32) | (uint64_t(geom & 0xFF) << 24) |
                            (uint64_t(part.pcAtomic & 0xFF) << 16) | (k & 0xFFFFu);
                    auto push = [&](uint32_t i) { d.verts.insert(d.verts.end(), &xv[size_t(i) * 12], &xv[size_t(i) * 12] + 12); };
                    if (g.strip)
                    {
                        for (uint32_t i : mesh.indices)
                            push(i);
                    }
                    else
                    {
                        // a list as one strip: each triangle bridged by degenerate ones (no culling in the native draws)
                        for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
                        {
                            if (!d.verts.empty())
                            {
                                const std::vector<float> last(d.verts.end() - 12, d.verts.end());
                                d.verts.insert(d.verts.end(), last.begin(), last.end());
                                push(mesh.indices[t]);
                            }
                            push(mesh.indices[t]);
                            push(mesh.indices[t + 1]);
                            push(mesh.indices[t + 2]);
                        }
                    }
                    d.count = static_cast<uint32_t>(d.verts.size() / 12);
                    if (d.count)
                    {
                        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
                        for (uint32_t i = 0; i < d.count; ++i)
                            for (int c = 0; c < 3; ++c)
                            {
                                const float x = d.verts[size_t(i) * 12 + size_t(c)];
                                lo[c] = std::min(lo[c], x);
                                hi[c] = std::max(hi[c], x);
                            }
                        float r2 = 0.0f;
                        for (int c = 0; c < 3; ++c)
                        {
                            d.center[c] = 0.5f * (lo[c] + hi[c]);
                            r2 += 0.25f * (hi[c] - lo[c]) * (hi[c] - lo[c]);
                        }
                        d.radius = std::sqrt(r2);
                    }
                    if (m.world)
                        for (uint32_t i = 0; i < d.count && !d.dn; ++i)
                            d.dn = std::memcmp(&d.verts[size_t(i) * 12 + 9], &d.verts[size_t(i) * 12 + 10], 4) != 0;
                    if (d.count >= 3 && mesh.material < g.materials.size())
                    {
                        // [sa] vehicle features: the lamp, its glow (the material's extent in this geometry's space)
                        d.lamp = lampOf(g.materials[mesh.material].color, out.sirenModel);
                        // a taxi's roof sign: a "taxi" texture (not the body's remap paint, not the shared police / taxi
                        // details) of the sign part or the extras (the game shows one of them); lit only on a taxi with
                        // its light on
                        const std::string &tn = g.materials[mesh.material].texture;
                        if (d.lamp.lamp == LAMP_NONE && (frameName.rfind("taxi", 0) == 0 || frameName.rfind("extra", 0) == 0) &&
                            tn.find("taxi") != std::string::npos && tn.find("remap") == std::string::npos && tn.find("poltaxi") == std::string::npos)
                            d.lamp.lamp = LAMP_TAXI;
                        if (d.lamp.lamp == LAMP_BRAKE || d.lamp.lamp == LAMP_TAIL || d.lamp.lamp == LAMP_REVERSE ||
                            d.lamp.lamp == LAMP_SIGNAL || d.lamp.lamp == LAMP_SIREN)
                        {
                            // the lamp's vertices in clusters (one material can be several lamps: a high brake lamp
                            // with the rear one, a whole light bar): a glow per cluster, at its centre
                            struct Cluster
                            {
                                float lo[3], hi[3], sum[3];
                                int n;
                            };
                            std::vector<Cluster> cl;
                            float all[3] = {0, 0, 0};
                            for (uint32_t i = 0; i < d.count; ++i)
                            {
                                const float *v = &d.verts[size_t(i) * 12];
                                for (int c = 0; c < 3; ++c)
                                    all[c] += v[c] / float(d.count);
                                Cluster *hit = nullptr;
                                for (Cluster &k : cl)
                                {
                                    float dd = 0;
                                    for (int c = 0; c < 3; ++c)
                                    {
                                        const float e = v[c] - k.sum[c] / float(k.n);
                                        dd += e * e;
                                    }
                                    if (dd < 0.35f * 0.35f)
                                    {
                                        hit = &k;
                                        break;
                                    }
                                }
                                if (!hit)
                                {
                                    if (cl.size() >= 8)
                                        continue;
                                    cl.push_back(Cluster{{v[0], v[1], v[2]}, {v[0], v[1], v[2]}, {0, 0, 0}, 0});
                                    hit = &cl.back();
                                }
                                for (int c = 0; c < 3; ++c)
                                {
                                    hit->lo[c] = std::min(hit->lo[c], v[c]);
                                    hit->hi[c] = std::max(hit->hi[c], v[c]);
                                    hit->sum[c] += v[c];
                                }
                                ++hit->n;
                            }
                            const GeomMap &gm2 = m.geoms[size_t(geom)];
                            for (const Cluster &k : cl)
                            {
                                if (k.n < 3)
                                    continue;
                                Glow gl;
                                gl.lamp = d.lamp;
                                float ext = 0;
                                for (int c = 0; c < 3; ++c)
                                {
                                    gl.pos[c] = 0.5f * (k.lo[c] + k.hi[c]);
                                    ext = std::max(ext, k.hi[c] - k.lo[c]);
                                }
                                float cw[3]; // the centre in the clump's space: which side of the car
                                apply(gm2.pcRef, gl.pos, cw);
                                if (d.lamp.lamp == LAMP_SIREN)
                                    gl.lamp.left = cw[0] < 0.0f;
                                gl.radius = std::clamp(0.6f * ext, 0.12f, 0.45f);
                                out.glows[size_t(geom)].push_back(gl);
                            }
                            float cw[3];
                            apply(gm2.pcRef, all, cw);
                            if (d.lamp.lamp == LAMP_SIREN)
                                d.lamp.left = cw[0] < 0.0f;
                        }
                        if (steerPart)
                        {
                            d.steer = true;
                            d.steerFactor = steerFactor;
                            std::memcpy(d.pivot, C.pos, sizeof(d.pivot));
                            const float l = std::sqrt(C.up[0] * C.up[0] + C.up[1] * C.up[1] + C.up[2] * C.up[2]);
                            for (int c = 0; c < 3; ++c)
                                d.axis[c] = l > 1e-6f ? C.up[c] / l : (c == 1 ? 1.0f : 0.0f);
                        }
                        out.bytes += int64_t(d.verts.size() * sizeof(float));
                        out.meshKeys.push_back(d.key);
                        out.meshes[size_t(geom)].push_back(std::move(d));
                    }
                }
            }
        }

        // a ped's vertices: skinned on the processing thread each time the game draws the ped
        void buildPed(const Model &m, const Clump &pc, Loaded &out)
        {
            const PedMap &pm = m.ped;
            for (size_t a = 0; a < pc.atomics.size() && a < pm.atomicCorr.size(); ++a)
            {
                const std::vector<int> &corr = pm.atomicCorr[a];
                if (corr.empty())
                    continue;
                const Atomic &at = pc.atomics[a];
                const Geometry &g = pc.geometries[size_t(at.geometry)];
                const bool skinned = pm.atomicSkinned[a] && g.skin.weights.size() == size_t(g.numVertices) * 4;
                const uint32_t base = static_cast<uint32_t>(out.pedVerts.size());
                for (uint32_t v = 0; v < g.numVertices; ++v)
                {
                    Loaded::PedVert pv{};
                    std::memcpy(pv.pos, &g.positions[size_t(v) * 3], 12);
                    std::memcpy(pv.nrm, &g.normals[size_t(v) * 3], 12);
                    if (!g.uv[0].empty())
                    {
                        pv.uv[0] = g.uv[0][size_t(v) * 2];
                        pv.uv[1] = g.uv[0][size_t(v) * 2 + 1];
                    }
                    for (int k = 0; k < 4; ++k)
                        pv.c[k] = -1;
                    if (skinned)
                    {
                        float sum = 0;
                        int n = 0;
                        for (int k = 0; k < 4; ++k)
                        {
                            const float w = g.skin.weights[size_t(v) * 4 + k];
                            const int b = g.skin.indices[size_t(v) * 4 + k];
                            if (!(w > 0.0f) || size_t(b) >= corr.size() || corr[size_t(b)] < 0)
                                continue;
                            pv.c[n] = static_cast<int16_t>(corr[size_t(b)]);
                            pv.w[n] = w;
                            sum += w;
                            ++n;
                        }
                        if (n == 0) // no weight at all: on its first bone
                        {
                            const int b = g.skin.indices[size_t(v) * 4];
                            int c = size_t(b) < corr.size() ? corr[size_t(b)] : -1;
                            for (size_t i = 0; c < 0 && i < corr.size(); ++i)
                                c = corr[i];
                            pv.c[0] = static_cast<int16_t>(c);
                            pv.w[0] = 1.0f;
                        }
                        else
                            for (int k = 0; k < n; ++k)
                                pv.w[k] /= sum;
                    }
                    else
                    {
                        pv.c[0] = static_cast<int16_t>(corr[0]);
                        pv.w[0] = 1.0f;
                    }
                    out.pedVerts.push_back(pv);
                }
                for (size_t k = 0; k < g.meshes.size(); ++k)
                {
                    const Mesh &mesh = g.meshes[k];
                    std::vector<uint32_t> order;
                    if (g.strip)
                        for (uint32_t i : mesh.indices)
                            order.push_back(base + i);
                    else
                        for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3)
                        {
                            if (!order.empty())
                            {
                                order.push_back(order.back());
                                order.push_back(base + mesh.indices[t]);
                            }
                            order.push_back(base + mesh.indices[t]);
                            order.push_back(base + mesh.indices[t + 1]);
                            order.push_back(base + mesh.indices[t + 2]);
                        }
                    if (order.size() < 3)
                        continue;
                    DrawMesh d;
                    d.material = mesh.material;
                    d.geometry = at.geometry;
                    d.count = static_cast<uint32_t>(order.size());
                    out.bytes += int64_t(order.size() * 4);
                    out.meshes[size_t(pm.ps2Geom)].push_back(std::move(d));
                    out.pedOrder.push_back(std::move(order));
                }
            }
            out.bytes += int64_t(out.pedVerts.size() * sizeof(Loaded::PedVert));
        }

        // a model's meshes and textures (the worker)
        void loadPaintjobs(const Model &m, const Registry &reg, const std::unordered_set<std::string> &need, Loaded &ld);

        void loadModel(const std::shared_ptr<Registry> &reg, Model &m)
        {
            const int64_t t0 = nowMs();
            auto ld = std::make_shared<Loaded>();
            Clump pc;
            std::string err;
            const auto bytes = fileBytes(m.file);
            if (!bytes || !parseDff(bytes->data(), bytes->size(), pc, err) || pc.atomics.size() != m.pc.atomics.size())
            {
                std::fprintf(stderr, "[moddraw] %s (%s): not loaded: %s\n", m.name.c_str(), m.mod.c_str(), bytes ? err.c_str() : "read error / changed");
                gtasa::diag::health::error("moddraw", m.mod + "/" + m.name + ": not loaded: " + (bytes ? err : std::string("read error / changed")));
                m.state = 3;
                ++g_loadFails;
                return;
            }
            const uint32_t serial = g_serial.fetch_add(1);
            if (g_damRest)
                damagedAtOk(pc);
            ld->meshes.resize(m.geoms.size());
            ld->glows.resize(m.geoms.size());
            {
                // [sa] vehicle features: an emergency vehicle has several (255 - n, 0, 0) segments or light_em dummies
                std::unordered_set<uint32_t> segs;
                for (const auto &geo : pc.geometries)
                    for (const auto &mat : geo.materials)
                        if (isSirenColour(mat.color))
                            segs.insert(rgbOf(mat.color));
                bool em = false;
                for (const Frame &f : pc.frames)
                    em |= f.name.rfind("light_em", 0) == 0;
                ld->sirenModel = segs.size() >= 2 || (em && !segs.empty());
            }
            if (m.ped.active)
                buildPed(m, pc, *ld);
            else
                for (size_t g = 0; g < m.geoms.size(); ++g)
                    if (m.geoms[g].pcAtomic >= 0)
                        buildMeshes(m, pc, static_cast<int>(g), *ld, serial);
            if (!m.ped.active && m.chassisGeom >= 0 && size_t(m.chassisGeom) < m.geoms.size())
            {
                // [sa] lamp dummies of the lamps no material is (most cars without the extra tags): glows on the chassis
                bool have[16] = {};
                for (const auto &gl : ld->glows)
                    for (const Glow &g : gl)
                        have[g.lamp.lamp] = true;
                const Mat toChassis = inverse(m.geoms[size_t(m.chassisGeom)].pcRef);
                std::vector<bool> meshFrame(pc.frames.size(), false); // [sa] CARPARTS: a frame with a mesh is no lamp dummy
                if (g_carParts.load(std::memory_order_relaxed))
                    for (const auto &a : pc.atomics)
                        if (a.frame >= 0 && size_t(a.frame) < meshFrame.size())
                            meshFrame[size_t(a.frame)] = true;
                int added = 0;
                for (size_t fi = 0; fi < pc.frames.size(); ++fi)
                {
                    const Frame &f = pc.frames[fi];
                    LampOf l = lampOfFrame(f.name, f.ltm.pos[0]);
                    if (l.lamp == LAMP_NONE || have[l.lamp] || added >= 24 || meshFrame[fi])
                        continue;
                    Glow g;
                    g.lamp = l;
                    apply(toChassis, f.ltm.pos, g.pos);
                    g.radius = l.lamp == LAMP_SIREN ? 0.3f : 0.2f;
                    ld->glows[size_t(m.chassisGeom)].push_back(g);
                    ++added;
                }
                if (added)
                    ld->notes.push_back(std::to_string(added) + " lamp glows at lamp dummies");
                ld->brakeMat = have[LAMP_BRAKE];
                for (const auto &gl : ld->glows)
                    for (const Glow &g : gl)
                    {
                        ld->brakeGlow |= g.lamp.lamp == LAMP_BRAKE;
                        ld->ownRear |= g.lamp.lamp == LAMP_BRAKE || g.lamp.lamp == LAMP_TAIL;
                    }
            }
            // textures: the model's own dictionary, the shared vehicle dictionary, then any other PC dictionary of the mods
            std::unordered_set<std::string> need;
            for (const auto &ai : pc.atomics)
                for (const auto &mat : pc.geometries[size_t(ai.geometry)].materials)
                    if (!mat.texture.empty())
                        need.insert(mat.texture);
            ld->own = std::make_shared<TexDict>();
            if (m.hasTxd)
            {
                std::vector<Texture> ts;
                std::vector<std::string> skipped;
                const auto tb = fileBytes(m.txd);
                if (tb && parseTxd(tb->data(), tb->size(), ts, err, &skipped))
                {
                    for (auto &t : ts)
                        ld->own->add(t.name, t, &m.txd);
                    for (const auto &s : skipped)
                        ld->notes.push_back("texture skipped: " + s);
                }
                else
                    ld->notes.push_back(m.name + ".txd not readable: " + (tb ? err : "read error"));
            }
            ld->shared = sharedDict(reg->pcs);
            std::vector<std::string> missing;
            for (const std::string &n : need)
            {
                if (auto it = ld->own->map.find(n); it != ld->own->map.end())
                    ld->textures[n] = it->second;
                else if (auto is = ld->shared->map.find(n); m.dicts.empty() && is != ld->shared->map.end())
                    ld->textures[n] = is->second;
                else
                    missing.push_back(n);
            }
            // one texture in a dictionary of its own, which other models can hold too
            auto hold = [&](const std::string &dictKey, Texture &t, const ModDisc::PcFile *from) {
                const std::string name = t.name;
                auto d = std::make_shared<TexDict>();
                d->add(name, t, from);
                g_texBytes += d->bytes; // given back by ~TexDict
                ld->bytes += d->bytes;
                ld->textures[name] = d->map.begin()->second;
                {
                    std::lock_guard<std::mutex> lock(g_dictTexMutex);
                    g_dictTex[dictKey + name] = d;
                    if (g_dictTex.size() > 4096u && (g_dictTexMade.load() & 1023u) == 0u) // drop the expired entries now and then
                        for (auto it = g_dictTex.begin(); it != g_dictTex.end();)
                            it = it->second.expired() ? g_dictTex.erase(it) : std::next(it);
                }
                ++g_dictTexMade;
                ld->borrowed.push_back(std::move(d));
            };
            // a texture another model holds already
            auto borrowHeld = [&](const std::string &dictKey, const std::string &n) {
                std::shared_ptr<TexDict> d;
                {
                    std::lock_guard<std::mutex> lock(g_dictTexMutex);
                    if (auto it = g_dictTex.find(dictKey + n); it != g_dictTex.end())
                        d = it->second.lock();
                }
                if (!d || d->map.empty())
                    return false;
                ld->textures[n] = d->map.begin()->second;
                ld->bytes += d->bytes; // counted by every model that holds it (the budget stays an upper bound)
                ld->borrowed.push_back(std::move(d));
                ++g_dictTexShared;
                return true;
            };
            // these textures from one of the mods' dictionaries; one that another model holds already is shared
            auto borrow = [&](const ModDisc::PcFile &from, const std::vector<std::string> &names) {
                static const bool shareTex = sa_env::defaultOn("SA_MODDRAW_SHARE_TEX");
                std::unordered_set<std::string> make; // not held by another model
                const std::string dictKey = from.id() + "|" + std::to_string(from.stamp) + "\n"; // a changed file is another dictionary
                for (const std::string &n : names)
                    if (!shareTex || !borrowHeld(dictKey, n))
                        make.insert(n);
                if (make.empty())
                    return;
                std::vector<Texture> ts;
                const auto tb = fileBytes(from);
                if (!tb || !parseTxd(tb->data(), tb->size(), ts, err, nullptr, &make))
                    return;
                for (auto &t : ts)
                {
                    if (!make.count(t.name) || ld->textures.count(t.name))
                        continue;
                    if (!shareTex)
                    {
                        ld->own->add(t.name, t, &from);
                        ld->textures[t.name] = ld->own->map.at(t.name);
                        continue;
                    }
                    hold(dictKey, t, &from);
                }
            };
            // [sa] TXDFILL: what the model's dictionary lacks, from the dictionaries of that name that lost to it, then (below) from the disc's.
            // Never a texture the one in use has. SA_MODS_TXDFILL=0: those stay blank, as in the PC game
            std::string filled; // for the log: "taxi92sign64 (Proper Fixes)"
            int64_t fillBytes = 0;
            auto dropFound = [&](const std::string &from) {
                std::vector<std::string> left;
                for (const std::string &n : missing)
                {
                    if (!ld->textures.count(n))
                        left.push_back(n);
                    else if (!from.empty())
                        filled += (filled.empty() ? "" : ", ") + n + " (" + from + ")";
                }
                missing.swap(left);
            };
            // [sa] IDETXD: the model's dictionaries: the mods' file of each, then the disc's own of that name
            for (const std::string &dict : m.dicts)
            {
                if (missing.empty())
                    break;
                if (const auto it = reg->pcs.find(dict + ".txd"); it != reg->pcs.end())
                    borrow(it->second, missing);
                dropFound("");
            }
            if (m.below)
                for (const ModDisc::PcFile &f : *m.below)
                {
                    if (missing.empty())
                        break;
                    const int64_t was = ld->bytes;
                    borrow(f, missing);
                    fillBytes += ld->bytes - was;
                    dropFound(f.mod);
                }
            ModDisc *const discOf = gtasa::mods::current();
            for (const std::string &dict : m.dicts)
            {
                if (missing.empty() || !discOf)
                    break;
                const std::string key = "disc|" + dict + "\n";
                std::set<std::string> make;
                for (const std::string &n : missing)
                    if (!borrowHeld(key, n))
                        make.insert(n);
                std::vector<Texture> ts;
                if (!make.empty() && sa::texmod::discTextures(*discOf, dict + ".txd", make, ts))
                    for (Texture &t : ts)
                        hold(key, t, nullptr);
                dropFound("");
            }
            if (!m.dicts.empty())
            {
                for (const std::string &n : missing)
                    if (const auto is = ld->shared->map.find(n); is != ld->shared->map.end())
                        ld->textures[n] = is->second;
                dropFound("");
            }
            if (!missing.empty())
            {
                ensureIndex(*reg);
                std::map<std::string, std::vector<std::string>> byDict;
                for (const std::string &n : missing)
                    if (auto it = reg->texIndex.find(n); it != reg->texIndex.end())
                        byDict[it->second].push_back(n);
                for (const auto &[dict, names] : byDict)
                    borrow(reg->pcs.at(dict), names);
                std::string still;
                for (const std::string &n : missing)
                {
                    if (ld->textures.count(n))
                        continue;
                    if (auto it = ld->own->map.find(n); it != ld->own->map.end())
                        ld->textures[n] = it->second;
                    else
                        still += (still.empty() ? "" : ", ") + n;
                }
                // [sa] a map object whose textures are only the PC game's own (a mod that brings the model alone, Proper Fixes): walls and
                // floors were drawn in plain colours. The disc has the object with its textures, so the disc's is drawn. A new object
                // (no model of its name on the disc) is drawn as it is. SA_MODDRAW_WORLD_NOTEX=1: plain colours, as before
                // [sa] the same for any model but a car that comes without a dictionary: the cutscene people of Mobile Hands (Big Smoke all
                // in grey), the furniture and pictures of Proper Fixes that are drawn by the object programs
                static const bool plain = sa_env::nonZero("SA_MODDRAW_WORLD_NOTEX");
                std::vector<uint8_t> disc;
                ModDisc *mods = gtasa::mods::current();
                const bool alone = !m.hasTxd && m.chassisGeom < 0 && mods && !mods->isNewModel(m.name + ".dff");
                if (!still.empty() && (m.world || alone) && !plain && mods && mods->discImgEntry(m.name + ".dff", disc, true))
                {
                    std::fprintf(stderr, "[moddraw] %s (%s): the disc's object is drawn, the mod has no textures for its own: %s\n", m.name.c_str(), m.mod.c_str(),
                                 still.c_str());
                    m.noTex = true;
                    m.state = 3;
                    return;
                }
                static const bool fill = sa_env::defaultOn("SA_MODS_TXDFILL");
                if (!still.empty() && fill && mods && m.hasTxd) // [sa] TXDFILL: the last in line, the disc's dictionary of that name
                {
                    dropFound("");
                    std::vector<Texture> ts;
                    const int64_t was = ld->own->bytes;
                    if (sa::texmod::discTextures(*mods, (m.aliasOf.empty() ? m.name : m.aliasOf) + ".txd", {missing.begin(), missing.end()}, ts))
                        for (Texture &t : ts)
                        {
                            const std::string n = t.name;
                            ld->own->add(n, t);
                            ld->textures[n] = ld->own->map.at(n);
                        }
                    fillBytes += ld->own->bytes - was;
                    dropFound("the disc");
                    still.clear();
                    for (const std::string &n : missing)
                        still += (still.empty() ? "" : ", ") + n;
                }
                if (!still.empty())
                    ld->notes.push_back("textures in no dictionary (drawn untextured): " + still);
            }
            if (!filled.empty())
                ld->notes.push_back("textures its dictionary lacks, " + std::to_string((fillBytes + 1023) / 1024) + " KB: " + filled);
            // [sa] the material's own env texture (MatFX) of a non-vehicle model (a weapon pack's flat blue sky / chrome)
            if (m.chassisGeom < 0 && !m.ped.active)
                for (const auto &ai : pc.atomics)
                    for (const auto &mat : pc.geometries[size_t(ai.geometry)].materials)
                        if (mat.envMap && !mat.envTexture.empty() && !ld->envTextures.count(mat.envTexture))
                        {
                            if (auto it = ld->own->map.find(mat.envTexture); it != ld->own->map.end())
                                ld->envTextures[mat.envTexture] = it->second;
                            else if (auto is = ld->shared->map.find(mat.envTexture); is != ld->shared->map.end())
                                ld->envTextures[mat.envTexture] = is->second;
                        }
            if (!m.world && !m.ped.active && sa::paintjobs::on())
                loadPaintjobs(m, *reg, need, *ld);
            ld->bytes += ld->own->bytes;
            g_texBytes += ld->own->bytes;
            const int64_t ms = nowMs() - t0;
            g_loadMsTotal += ms;
            if (ms > g_loadMsMax.load())
                g_loadMsMax = ms;
            ++g_loads;
            std::fprintf(stderr, "[moddraw] loaded %s (%s): %zu triangles, %.1f MB, %lld ms%s\n", m.name.c_str(), m.mod.c_str(), m.pcTris,
                         ld->bytes / 1048576.0, (long long)ms, ld->notes.empty() ? "" : ":");
            for (const auto &n : ld->notes)
                std::fprintf(stderr, "[moddraw]   %s: %s\n", m.name.c_str(), n.c_str());
            m.lastUse = nowMs();
            std::atomic_store(&m.loaded, std::shared_ptr<Loaded>(ld));
            m.state = 2;
            if (const int64_t rq = m.reqMs.load())
            {
                std::lock_guard<std::mutex> lk(g_latMutex);
                if (g_latMs.size() >= 4096)
                    g_latMs.erase(g_latMs.begin(), g_latMs.begin() + 2048);
                g_latMs.push_back(int32_t(std::min<int64_t>(nowMs() - rq, 2000000000)));
            }
        }

        // [sa] paintjobs (sa_paintjobs.h): the PC paintjob dictionaries of a car (<car><n>.txd, <car>paintjob<n>.txd, n 1 .. 9)
        // and, per remap texture of the car, the texture each one gives
        void loadPaintjobs(const Model &m, const Registry &reg, const std::unordered_set<std::string> &need, Loaded &ld)
        {
            std::vector<std::string> remaps;
            for (const std::string &n : need)
            {
                std::string l = n;
                for (char &c : l)
                    c = char(std::tolower(static_cast<unsigned char>(c)));
                if (l.rfind("remap", 0) == 0)
                    remaps.push_back(n);
            }
            if (remaps.empty())
                return;
            std::string base = m.name;
            for (char &c : base)
                c = char(std::tolower(static_cast<unsigned char>(c)));
            for (int n = 1; n <= 9; ++n)
            {
                const ModDisc::PcFile *pf = nullptr;
                for (const std::string &k : {base + std::to_string(n) + ".txd", base + "paintjob" + std::to_string(n) + ".txd",
                                             base + "_paintjob" + std::to_string(n) + ".txd", base + "_" + std::to_string(n) + ".txd"})
                    if (auto it = reg.pcs.find(k); it != reg.pcs.end())
                    {
                        pf = &it->second;
                        break;
                    }
                if (!pf)
                    continue;
                std::vector<Texture> ts;
                std::string err;
                const auto bytes = fileBytes(*pf);
                if (!bytes || !parseTxd(bytes->data(), bytes->size(), ts, err))
                {
                    ld.notes.push_back("paintjob " + std::to_string(n) + " (" + sa_util::u8(pf->path.filename()) + ") not readable: " + (bytes ? err : "read error"));
                    continue;
                }
                std::vector<std::string> names;
                for (const Texture &t : ts)
                    names.push_back(t.name);
                auto d = std::make_shared<TexDict>();
                std::unordered_map<std::string, TexRef> &out = ld.paint[n];
                std::string used;
                for (const std::string &mt : remaps)
                {
                    const std::string pick = sa::paintjobs::pickTexture(names, base, n, mt);
                    if (pick.empty())
                        continue;
                    if (!d->map.count(pick))
                        for (Texture &t : ts)
                            if (t.name == pick)
                            {
                                d->add(t.name, t, pf);
                                break;
                            }
                    if (auto it = d->map.find(pick); it != d->map.end())
                    {
                        out[mt] = it->second;
                        used += (used.empty() ? "" : ", ") + mt + " -> " + pick;
                    }
                }
                if (out.empty())
                {
                    ld.paint.erase(n);
                    continue;
                }
                ld.bytes += d->bytes;
                g_texBytes += d->bytes;
                ld.paintDicts[n] = d;
                ld.notes.push_back("paintjob " + std::to_string(n) + " from " + sa_util::u8(pf->path.filename()) + ": " + used);
            }
        }

        // the texture of the car's paintjob for a material texture, or null (the car has none, or this dictionary has none)
        const TexRef *paintTexture(const Loaded &ld, int pj, const std::string &matTex)
        {
            if (pj <= 0)
                return nullptr;
            const auto d = ld.paint.find(pj);
            if (d == ld.paint.end())
                return nullptr;
            const auto t = d->second.find(matTex);
            return t == d->second.end() ? nullptr : &t->second;
        }

        // models not drawn for a while dropped when the loaded ones pass the budget (loaded again on their next draw)
        void evict(const Registry &reg)
        {
            std::unique_lock<std::mutex> ev(g_evictMutex, std::try_to_lock);
            if (!ev.owns_lock())
                return; // another worker is at it
            int64_t total = 0;
            std::vector<Model *> ready;
            for (const auto &m : reg.models)
                if (m->state.load() == 2)
                    if (auto l = std::atomic_load(&m->loaded))
                    {
                        total += l->bytes;
                        ready.push_back(m.get());
                    }
            if (total <= g_budgetBytes)
                return;
            std::sort(ready.begin(), ready.end(), [](Model *a, Model *b) { return a->lastUse.load() < b->lastUse.load(); });
            const int64_t now = nowMs();
            for (Model *m : ready)
            {
                if (total <= g_budgetBytes * 3 / 4 || now - m->lastUse.load() < 10000)
                    break;
                auto l = std::atomic_load(&m->loaded);
                total -= l ? l->bytes : 0;
                m->state = 0; // the walk stops replacing it first; the draws already marked find no meshes (one frame)
                std::atomic_store(&m->loaded, std::shared_ptr<Loaded>());
                ++g_evictions;
            }
        }

        void rebuild()
        {
            ModDisc *mods = gtasa::mods::current();
            if (!mods)
                return;
            const int64_t t0 = nowMs();
            const uint64_t gen = mods->generation();
            auto reg = std::make_shared<Registry>();
            reg->modsGen = gen;
            reg->pcs = mods->pcFiles();
            // [sa] a rescan that left every PC model / dictionary as it was (a script mod switched, a setting changed): the
            // registry stays as it is, nothing is made again or swapped. SA_MODDRAW_KEEPREG=0: made again every time (old)
            if (const std::shared_ptr<Registry> prev = current(); prev && prev->holds.empty() && prev->pcs.size() == reg->pcs.size()) // [sa] CARS8: holds are looked at again
            {
                static const bool keepReg = sa_env::defaultOn("SA_MODDRAW_KEEPREG");
                bool same = keepReg && g_reloadSeen.load() == g_reloadGen.load();
                for (auto it = reg->pcs.begin(); same && it != reg->pcs.end(); ++it)
                {
                    const auto o = prev->pcs.find(it->first);
                    const ModDisc::PcFile &a = it->second;
                    same = o != prev->pcs.end() && o->second.mod == a.mod && o->second.path == a.path && o->second.offset == a.offset && o->second.stamp == a.stamp &&
                           o->second.bytes == a.bytes && o->second.loose == a.loose && o->second.belowId() == a.belowId();
                }
                if (same)
                {
                    g_builtGen = gen;
                    ++g_keptRegs;
                    std::fprintf(stderr, "[moddraw] mods scan %llu: the %zu PC files are the same, registry kept (%lld ms)\n", (unsigned long long)gen,
                                 reg->pcs.size(), (long long)(nowMs() - t0));
                    return;
                }
            }
            g_reloadSeen = g_reloadGen.load();
            sa::paintjobs::resetFiles(); // [sa] paintjobs: which PC cars have paintjob dictionaries
            for (const auto &kv : reg->pcs)
                sa::paintjobs::noteFile(kv.first);
            const std::shared_ptr<Registry> old = current();
            std::unordered_map<std::string, std::shared_ptr<Model>> keep;
            if (old)
                for (const auto &m : old->models)
                    if (!m->discRef) // [sa] HOTSWAP: a disc-mapped model is reused only while its hold lasts (below)
                        keep[m->identity()] = m;
            std::string log;
            size_t reused = 0;
            std::vector<std::string> names;
            for (const auto &[name, f] : reg->pcs)
                if (name.size() > 4 && name.compare(name.size() - 4, 4, ".dff") == 0 && !f.loose)
                    names.push_back(name);
            std::sort(names.begin(), names.end());
            // [sa] CARS8 resident hold (see Registry::Hold): which cars the game still holds as it was served before this scan
            std::unordered_map<std::string, Registry::Hold> prevHolds;
            std::unordered_map<std::string, std::shared_ptr<Model>> oldByName, held;
            const bool hotSwap = g_hotSwap.load(std::memory_order_relaxed); // [sa] HOTSWAP
            auto guestHolds = [&](const std::string &base, bool suppress) -> bool { // the game's copy is the one served before
                const auto ph = prevHolds.find(base);
                if (ph != prevHolds.end() && ph->second.suppress != suppress)
                    return false;
                int id = ph != prevHolds.end() ? ph->second.id : -1;
                const uint64_t state = guestStateOf(base, id);
                if (!state || (ph != prevHolds.end() && state != ph->second.state))
                    return false; // not in memory, or loaded again since (it has what this scan serves)
                reg->holds.push_back(Registry::Hold{base, id, state, suppress, suppress && hotSwap});
                if (ph == prevHolds.end())
                {
                    ++g_holdsMade;
                    log += base + ": the game has this car in memory as it was served before; " +
                           (suppress ? std::string(hotSwap ? "its new PC model is drawn on the disc's model" : "its new PC model waits") : "its PC model is still drawn") +
                           " until the game loads it again\n";
                }
                return true;
            };
            // [sa] CARS9: the disc's frame list of a vehicle model (the frame fix's target when its mod goes off)
            auto discFrames = [&](const std::string &base) -> std::shared_ptr<const std::vector<Frame>> {
                if (!sa::framefix::g_on.load(std::memory_order_relaxed))
                    return nullptr;
                std::vector<uint8_t> d;
                Clump c;
                std::string err;
                if (!mods->discImgEntry(base + ".dff", d, false) || !parseDff(d.data(), d.size(), c, err))
                    return nullptr;
                return std::make_shared<const std::vector<Frame>>(std::move(c.frames));
            };
            if (old && g_hold.load(std::memory_order_relaxed))
            {
                for (const Registry::Hold &h : old->holds)
                    prevHolds[h.name] = h;
                for (const auto &[n, st] : old->standInKept) // [sa] HOTSWAP: still in memory as it was
                {
                    int id = -1;
                    if (guestStateOf(n, id) == st)
                    {
                        reg->standInKept[n] = st;
                        if (const auto fk = old->framesKept.find(n); fk != old->framesKept.end()) // [sa] CARS9
                            reg->framesKept[n] = fk->second;
                    }
                }
                for (const auto &m : old->models)
                    if (!m->world && !m->ped.active)
                    {
                        oldByName[m->name] = m;
                        const auto nf = reg->pcs.find(m->name + ".dff");
                        const bool same = nf != reg->pcs.end() && nf->second.mod == m->file.mod && nf->second.path == m->file.path && nf->second.offset == m->file.offset && nf->second.stamp == m->file.stamp;
                        if (!same && m->standIn && !hotSwap && guestHolds(m->name, false)) // [sa] HOTSWAP: no old_pc hold
                            held[m->name] = m;
                        if (!same && m->standIn && hotSwap)
                        {
                            int id = -1;
                            if (const uint64_t st = guestStateOf(m->name, id))
                            {
                                reg->standInKept[m->name] = st;
                                // [sa] CARS9 frame fix: the game's copies of the stand-in get the disc's pivots back (no wings)
                                if (const auto disc = discFrames(m->name); disc && sa::framefix::postMove(id, m->name, m->ps2.frames, *disc, true))
                                    reg->framesKept[m->name] = disc;
                            }
                        }
                    }
            }
            auto addModel = [&](const std::shared_ptr<Model> &m) {
                if (reg->slots.size() + m->slots.size() > kMaxSlots)
                {
                    log += m->name + ".dff: not drawn (more than " + std::to_string(kMaxSlots) + " console meshes in all)\n";
                    return;
                }
                for (const SlotDef &d : m->slots)
                {
                    Slot s;
                    s.model = m.get();
                    s.modelIndex = static_cast<int>(reg->models.size());
                    s.geom = d.geom;
                    s.mesh = d.mesh;
                    s.numMeshes = d.numMeshes;
                    s.tag = d.tag;
                    std::memcpy(s.matColor, d.matColor, 4);
                    s.hide = d.hide;
                    s.ped = d.ped;
                    s.sig = d.sig;
                    reg->bySig.emplace(d.sig, static_cast<int>(reg->slots.size()));
                    reg->slots.push_back(s);
                }
                reg->models.push_back(m);
            };
            const bool anyBelow = std::any_of(reg->pcs.begin(), reg->pcs.end(), [](const auto &kv) { return kv.second.below != nullptr; }); // [sa] TXDFILL
            for (const std::string &name : names)
            {
                const ModDisc::PcFile &f = reg->pcs.at(name);
                const std::string base = name.substr(0, name.size() - 4);
                if (held.count(base))
                    continue; // [sa] CARS8: the old model is drawn (added below)
                std::shared_ptr<const std::vector<ModDisc::PcFile>> below;
                std::shared_ptr<Model> m;
                Model probe;
                {
                    probe.mod = f.mod;
                    probe.file = f;
                    findDicts(*mods, reg->pcs, base, probe); // [sa] IDETXD
                    below = dictsBelow(*mods, reg->pcs, base, probe, anyBelow);
                    probe.below = below;
                    if (auto it = reg->pcs.find(base + ".txd"); it != reg->pcs.end())
                    {
                        probe.hasTxd = true;
                        probe.txd = it->second;
                    }
                    if (auto it = keep.find(probe.identity()); it != keep.end())
                    {
                        m = it->second;
                        ++reused;
                        if (m->noTex.exchange(false))
                            m->state = 0; // another mod may bring the textures now
                    }
                }
                if (!m)
                {
                    m = mapModel(*mods, base, f, reg->pcs, log);
                    if (!m)
                        continue;
                    m->below = below;
                    m->dicts = probe.dicts;
                    m->dictsId = probe.dictsId;
                    log += base + ".dff (" + m->mod + "): drawn by the host" + (m->world ? " (map object)" : "") + ", " + std::to_string(m->slots.size()) + " console meshes, triangles " +
                           std::to_string(m->ps2Tris) + " -> " + std::to_string(m->pcTris) + "\n";
                    if (g_log)
                        for (const auto &n : m->notes)
                            log += "  " + base + ": " + n + "\n";
                }
                // [sa] CARS8: a car new to the registry whose stand-in the game has not loaded yet (it holds the disc's model); or a
                // held car served again whose model the game loaded meanwhile from the disc (its data changed while it was held)
                if (old && g_hold.load(std::memory_order_relaxed) && m->standIn && !m->world && !m->ped.active)
                {
                    // [sa] HOTSWAP: drawn at once, mapped onto the disc's model the game has (the previous registry's disc-mapped
                    // model while the same hold lasts)
                    auto discMapped = [&]() -> std::shared_ptr<Model> {
                        const auto ob = oldByName.find(base);
                        if (ob != oldByName.end() && ob->second->discRef && ob->second->identity() == m->identity())
                            return ++reused, ob->second;
                        std::string ignored; // (the stand-in mapping above already logged this file)
                        const std::shared_ptr<Model> dm = mapModel(*mods, base, f, reg->pcs, ignored, true);
                        if (dm)
                        {
                            dm->below = below;
                            dm->dicts = probe.dicts;
                            dm->dictsId = probe.dictsId;
                        }
                        return dm;
                    };
                    const auto ob = oldByName.find(base);
                    if (const auto sk = reg->standInKept.find(base); sk != reg->standInKept.end())
                    {
                        reg->standInKept.erase(sk); // [sa] HOTSWAP: the game still has a stand-in (checked above): mapped onto it
                        if (const auto fk = reg->framesKept.find(base); fk != reg->framesKept.end()) // [sa] CARS9: the pivots this model is mapped onto
                        {
                            int id = -1;
                            if (guestStateOf(base, id))
                                sa::framefix::postMove(id, base, *fk->second, m->ps2.frames, false);
                            reg->framesKept.erase(fk);
                        }
                        addModel(m);
                        continue;
                    }
                    if ((ob == oldByName.end() || (hotSwap && ob->second->discRef)) && guestHolds(base, true))
                    {
                        if (hotSwap)
                            if (const std::shared_ptr<Model> dm = discMapped())
                                addModel(dm);
                        continue;
                    }
                    if (const auto ph = prevHolds.find(base); ph != prevHolds.end() && !ph->second.suppress)
                    {
                        int id = ph->second.id;
                        const uint64_t st = guestStateOf(base, id);
                        if (st && st != ph->second.state)
                        {
                            reg->holds.push_back(Registry::Hold{base, id, st, true, hotSwap});
                            ++g_holdsMade;
                            log += base + ": the game loaded this car from the disc while it was held; its PC model " +
                                   (hotSwap ? "is drawn on the disc's model" : "waits") + " until the game loads it again\n";
                            if (hotSwap)
                                if (const std::shared_ptr<Model> dm = discMapped())
                                    addModel(dm);
                            continue;
                        }
                    }
                }
                addModel(m);
            }
            // [sa] CUTCAR: the cutscene cars of the PC cars (above)
            g_cutAliases = 0;
            if (g_cutCar.load(std::memory_order_relaxed))
            {
                auto keys = std::make_shared<std::unordered_set<uint32_t>>();
                std::unordered_set<std::string> cars;
                std::unordered_map<std::string, std::shared_ptr<Model>> carOf;
                for (const auto &m : reg->models)
                    if (!m->world && !m->ped.active && m->chassisGeom >= 0 && m->aliasOf.empty())
                    {
                        cars.insert(m->name);
                        carOf[m->name] = m;
                    }
                for (std::string cs : mods->discCutsceneNames(".dff"))
                {
                    cs.resize(cs.size() - 4);
                    keys->insert(modelKey(cs));
                    if (reg->pcs.count(cs + ".dff"))
                        continue; // a PC cs*.dff of its own (drawn above)
                    const std::string car = cutCarVehicle(cs, cars);
                    if (car.empty())
                        continue;
                    const std::shared_ptr<Model> &src = carOf.at(car);
                    Model probe;
                    probe.name = cs;
                    probe.aliasOf = car;
                    probe.mod = src->mod;
                    probe.file = src->file;
                    probe.hasTxd = src->hasTxd;
                    probe.txd = src->txd;
                    probe.below = src->below;
                    std::shared_ptr<Model> m;
                    if (auto it = keep.find(probe.identity()); it != keep.end())
                    {
                        m = it->second;
                        ++reused;
                        if (m->noTex.exchange(false))
                            m->state = 0;
                    }
                    else
                    {
                        std::string mapLog;
                        m = mapModel(*mods, cs, src->file, reg->pcs, mapLog);
                        if (!m || m->world || m->ped.active || m->chassisGeom < 0)
                            continue; // not a car (a cutscene person or prop whose name looks like one)
                        m->aliasOf = car;
                        m->hasTxd = src->hasTxd;
                        m->txd = src->txd;
                        m->below = src->below;
                        log += cs + ".dff: cutscene car drawn with " + car + ".dff (" + m->mod + "), " + std::to_string(m->slots.size()) + " console meshes\n";
                    }
                    addModel(m);
                    ++g_cutAliases;
                }
                std::atomic_store(&g_cutKeys, std::shared_ptr<const std::unordered_set<uint32_t>>(std::move(keys)));
            }
            else
                std::atomic_store(&g_cutKeys, std::shared_ptr<const std::unordered_set<uint32_t>>());
            for (auto &kv : held)
                addModel(kv.second);
            for (const auto &[n, h] : prevHolds) // [sa] CARS8: released holds
                if (std::none_of(reg->holds.begin(), reg->holds.end(), [&](const Registry::Hold &x) { return x.name == n; }))
                {
                    ++g_holdsReleased;
                    log += n + ": hold ended (the game loaded the car again, or the mods serve it as before); drawn as this scan serves it\n";
                }
            for (size_t mi = 0; mi < reg->models.size(); ++mi) // [sa] car identity
                if (!reg->models[mi]->world && !reg->models[mi]->ped.active)
                {
                    const uint32_t k = modelKey(reg->models[mi]->name);
                    reg->models[mi]->key.store(k, std::memory_order_relaxed);
                    reg->byKey.emplace(k, static_cast<int>(mi));
                }
            for (Slot &sl : reg->slots)
            {
                const auto range = reg->bySig.equal_range(sl.sig);
                for (auto it = range.first; it != range.second && !sl.shared; ++it)
                {
                    const Model *o = reg->slots[size_t(it->second)].model;
                    // [sa] CUTCAR: a cutscene car and the PC car it is drawn with draw the same PC part for a mesh they share
                    sl.shared = o != sl.model && !(o->aliasOf == sl.model->name || sl.model->aliasOf == o->name);
                }
            }
            // the previous swap's marks must be through before its parity is reused
            const int64_t since = nowMs() - g_lastSwapMs.load();
            if (since < 1000)
                std::this_thread::sleep_for(std::chrono::milliseconds(1000 - since));
            reg->buildMs = nowMs() - t0;
            {
                std::lock_guard<std::mutex> lock(g_regsMutex);
                reg->parity = old ? (old->parity ^ 1u) : 0u;
                g_regs[reg->parity] = reg;
                std::atomic_store(&g_cur, reg);
            }
            g_lastSwapMs = nowMs();
            g_builtGen = gen;
            ++g_swaps;
            // [sa] One print of the whole text held stderr's lock until the last line was through (15000 lines of Proper Fixes: 7 to 13 s on
            // Windows); the game thread stood at its next log line that long, and the watchdog wrote a freeze report. Line by line now, and
            // the first ones only (the run log leaves out what comes faster than 300 a second). SA_MODDRAW_LOGALL=1: all in one print, as before
            if (static const bool logAll = sa_env::is1("SA_MODDRAW_LOGALL"); logAll && !log.empty())
                std::fprintf(stderr, "[moddraw] %s", log.c_str());
            else
            {
                constexpr size_t kLines = 200;
                size_t lines = 0, at = 0;
                for (; at < log.size() && (g_log || lines < kLines); ++lines)
                {
                    const size_t e = std::min(log.find('\n', at), log.size() - 1);
                    std::fprintf(stderr, "[moddraw] %.*s\n", static_cast<int>(e - at + (log[e] != '\n')), log.c_str() + at);
                    at = e + 1;
                }
                if (at < log.size())
                    std::fprintf(stderr, "[moddraw] ... and %zu more lines about the models (SA_MODDRAW_LOGALL=1 prints them)\n",
                                 static_cast<size_t>(std::count(log.begin() + static_cast<std::ptrdiff_t>(at), log.end(), '\n')));
            }
            std::fprintf(stderr, "[moddraw] %zu PC models (%zu kept loaded from before), %zu console meshes, built in %lld ms (mods scan %llu)%s\n",
                         reg->models.size(), reused, reg->slots.size(), (long long)reg->buildMs, (unsigned long long)gen,
                         reg->holds.empty() ? "" : (", " + std::to_string(reg->holds.size()) + " cars held as the game has them").c_str());
        }

        void workerMain()
        {
            for (;;)
            {
                std::shared_ptr<Model> job;
                bool doRebuild = false;
                {
                    std::unique_lock<std::mutex> lock(g_workMutex);
                    // the previous registry (models a rescan removed, their textures and meshes) is let go a second after
                    // a swap, when no mark in the stream can name it any more
                    while (!g_rebuild && g_loadQueue.empty())
                    {
                        const int64_t swapped = g_lastSwapMs.load();
                        if (swapped && nowMs() - swapped >= 1000)
                        {
                            std::shared_ptr<Registry> old;
                            {
                                std::lock_guard<std::mutex> rl(g_regsMutex);
                                const std::shared_ptr<Registry> cur = std::atomic_load(&g_cur);
                                if (cur && g_regs[cur->parity ^ 1u])
                                    old = std::move(g_regs[cur->parity ^ 1u]);
                            }
                            if (old)
                            {
                                lock.unlock();
                                old.reset(); // (outside the locks: releases host textures / meshes)
                                lock.lock();
                                continue;
                            }
                            // [sa] CARS8: while cars are held, look 4 times a second whether the game let one go or loaded it again
                            const std::shared_ptr<Registry> cur = current();
                            if (cur && !cur->holds.empty())
                            {
                                bool changed = false;
                                for (const Registry::Hold &h : cur->holds)
                                {
                                    int id = h.id;
                                    changed = changed || guestStateOf(h.name, id) != h.state;
                                }
                                if (changed)
                                {
                                    g_rebuild = true;
                                    break;
                                }
                                g_workCv.wait_for(lock, std::chrono::milliseconds(250));
                            }
                            else
                                g_workCv.wait(lock);
                        }
                        else
                            g_workCv.wait_for(lock, std::chrono::milliseconds(swapped ? 1000 - (nowMs() - swapped) + 5 : 1000));
                    }
                    if (g_rebuild)
                    {
                        g_rebuild = false;
                        doRebuild = true;
                    }
                    else
                    {
                        job = takeBest();
                    }
                }
                if (doRebuild)
                {
                    std::unique_lock<std::shared_mutex> gate(g_loadGate); // no load in flight while the registry is made
                    rebuild();
                    continue;
                }
                std::shared_lock<std::shared_mutex> gate(g_loadGate);
                const std::shared_ptr<Registry> reg = current();
                ++g_loading;
                if (reg)
                    loadModel(reg, *job);
                else
                    job->state = 0;
                --g_loading;
                if (reg)
                    evict(*reg);
            }
        }

        // [sa] the other load workers (SA_MODDRAW_WORKERS > 1): loads only, the same queue
        void loadWorkerMain()
        {
            for (;;)
            {
                std::shared_ptr<Model> job;
                {
                    std::unique_lock<std::mutex> lock(g_workMutex);
                    g_workCv.wait(lock, [] { return !g_loadQueue.empty() && !g_rebuild; });
                    job = takeBest();
                }
                std::shared_lock<std::shared_mutex> gate(g_loadGate);
                const std::shared_ptr<Registry> reg = current();
                ++g_loading;
                if (reg)
                    loadModel(reg, *job);
                else
                    job->state = 0;
                --g_loading;
                if (reg)
                    evict(*reg);
            }
        }

        // ---- the chain walk ------------------------------------------------------------------------------------------
        struct CacheEntry
        {
            uint8_t head[32];
            int slot;
            uint64_t data; // [sa] BOATLAND: dataProbe() of the packet when cached (0: none)
            uint64_t regUid; // [sa] was `const Registry *reg`: a new registry built at the address of a freed one (a model swap, mods scan N)
                             // matched old cache entries and returned slot numbers of the old one: SIGSEGV in tagObserver
        };
        std::mutex g_cacheMutex;
        std::unordered_map<uint32_t, CacheEntry> g_cache;
        std::atomic<bool> g_cacheCheck{false}; // [sa] `moddraw cachecheck on`: every cache hit re-signed (diagnostic)
        // [sa] BOATLAND: the cache key (address + the packet's first 32 bytes: DMA tags / unpack headers) also matches when the
        // streamer put ANOTHER model's mesh of the same layout at a freed model's address. Car parts are told apart later
        // (identifySlot / idresign), but world-class models (boats: their console meshes use the building formats) and peds skip
        // that, so a freed reefer's cached slot drew the PC boat in another mesh's place (a boat on land, popping in and out
        // with that object). On a hit the first 64 bytes of the first data block are hashed too and compared with the value
        // cached; another value = a miss (the packet is signed again). SA_MODDRAW_CACHEDATA=0 / `moddraw cachedata off`: as before.
        std::atomic<bool> g_cacheData{sa_env::defaultOn("SA_MODDRAW_CACHEDATA")};
        std::atomic<uint64_t> g_cacheDataMiss{0};
        uint64_t dataProbe(const uint8_t *p, size_t bytes)
        {
            if (bytes < 16)
                return 0;
            uint32_t lo, addr;
            std::memcpy(&lo, p, 4);
            std::memcpy(&addr, p + 4, 4);
            const uint32_t id = (lo >> 28) & 7u, qwc = lo & 0xFFFFu;
            const size_t n = std::min<size_t>(size_t(qwc) * 16u, 64u);
            if (n == 0)
                return 0;
            const uint8_t *data = nullptr;
            if (id == 3u)
            {
                const uint32_t a = addr & PS2_RAM_MASK;
                if (!g_ram || size_t(a) + n > PS2_RAM_SIZE)
                    return 0;
                data = g_ram + a;
            }
            else if (id == 1u || id == 6u)
            {
                if (16 + n > bytes)
                    return 0;
                data = p + 16;
            }
            else
                return 0;
            return fnv(data, n) | 1u;
        }
        std::atomic<uint64_t> g_cacheStale{0};
        std::atomic<uint64_t> g_marked{0}, g_calls{0}, g_hidden{0}, g_notReady{0}, g_retargeted{0};
        // [sa] CARS8: SA_MODDRAW_STANDINHIDE=0 / `moddraw standinhide off`: while a stand-in car's PC model loads, its console
        // parts are drawn (at the PC pivots, sticking out) as before; on: skipped for those frames
        std::atomic<bool> g_standInHide{sa_env::defaultOn("SA_MODDRAW_STANDINHIDE")};
        std::atomic<uint64_t> g_standInHidden{0};
        std::atomic<uint64_t> g_worldMarked{0}, g_worldAtomics{0}, g_worldMeshes{0}, g_worldOtherProg{0}, g_worldUploads{0}; // [sa] world objects


        // ---- [sa] car identity ---------------------------------------------------------------------------------------
        // Several disc models share console meshes (the wheels of a dozen cars are one mesh; a mesh's signature cannot tell
        // them apart). The chain names the mesh packet by its guest address (the REF target); that address belongs to exactly
        // one loaded model. Read from the game: the vehicle model infos (table 0x7A8780, +0 vtable, +4 model key, +0x1C clump)
        // -> atomic list -> RpGeometry (+0x18 of the atomic) -> its mesh table (+0x60: count, then pointers to one record per
        // mesh; record +0x0C the geometry, +0x20 the packet's address). The index (packet address -> model key) belongs to a
        // chain's KickView: looked over on the game thread when the chain is queued, so every packet in it is known. A mark
        // then names the OWNER's slot: its own PC part, nothing (the console part) when the owner has no PC model, never
        // another car's part. SA_MODDRAW_CARID=0 / `moddraw carid off`: the first slot of the signature, as before.
        std::atomic<bool> g_carId{sa_env::defaultOn("SA_MODDRAW_CARID")};
        constexpr uint32_t kModelInfoTable = ::gtasa::wideids::kModelInfoPtrs, kMaxModelIds = 20000u;
        struct OwnIndex // never changed once made (the walk's and the processing thread read it)
        {
            std::unordered_map<uint32_t, uint32_t> packets; // packet address -> the key of the vehicle model it belongs to
            std::unordered_map<uint32_t, int> idOf;         // vehicle model key -> model id
            std::unordered_map<int, uint32_t> keyOf;        // the other way round
        };
        std::atomic<uint64_t> g_idResolved{0}, g_idNoPc{0}, g_idUnresolved{0}, g_idMismatch{0}, g_idRebuilds{0}, g_idChanged{0};
        std::atomic<uint64_t> g_idChecked{0};
        std::atomic<uint64_t> g_wrongModel{0}; // parts drawn for a car whose model is not the part's (the vehicle found by its matrix)
        uint32_t ramU32(uint32_t a)
        {
            a &= PS2_RAM_MASK;
            uint32_t v = 0;
            if (g_ram && uint64_t(a) + 4u <= PS2_RAM_SIZE)
                std::memcpy(&v, g_ram + a, 4);
            return v;
        }
        bool heapPtr(uint32_t p) { return p >= ::gtasa::addr::kGuestRamLow && p < PS2_RAM_SIZE && !(p & 3u); }
        struct OwnMesh
        {
            uint32_t packet, geom, rec; // the packet, the RpGeometry, the mesh record (to check the entry is still true)
            bool operator==(const OwnMesh &) const = default;
        };
        struct OwnModel
        {
            uint32_t id = 0, info = 0, key = 0, clump = 0;
            std::vector<OwnMesh> meshes;
            bool vehicle = true; // [sa] CUTCAR: false = a model of CUTSCENE.IMG (a cutscene car), not a vehicle model
        };
        std::vector<OwnModel> vehicleInfos() // every vehicle model info, its meshes not read yet
        {
            std::vector<OwnModel> out;
            const std::shared_ptr<const std::unordered_set<uint32_t>> cut = std::atomic_load(&g_cutKeys); // [sa] CUTCAR
            for (uint32_t id = 0; id < kMaxModelIds; ++id)
                if (const uint32_t info = ramU32(kModelInfoTable + 4u * id); heapPtr(info))
                {
                    if (ramU32(info) == kVehInfoVtbl)
                        out.push_back({id, info, 0u, 0u, {}});
                    else if (cut && cut->count(ramU32(info + 4u))) // a clump model of a cutscene (its clump checked in readMeshes)
                        out.push_back({id, info, 0u, 0u, {}, false});
                }
            return out;
        }
        void readMeshes(OwnModel &m)
        {
            m.key = ramU32(m.info + 4u);
            m.clump = ramU32(m.info + 0x1Cu);
            m.meshes.clear();
            if (!heapPtr(m.clump) || (ramU32(m.clump) & 0xFFu) != 2u)
                return;
            const uint32_t head = m.clump + 8u;
            uint32_t link = ramU32(head);
            for (int n = 0; n < 128 && heapPtr(link) && link != head; ++n)
            {
                const uint32_t geom = ramU32(link - 0x40u + 0x18u);
                link = ramU32(link);
                if (!heapPtr(geom))
                    continue;
                const uint32_t table = ramU32(geom + 0x60u);
                if (!heapPtr(table))
                    continue;
                const uint32_t count = ramU32(table);
                for (uint32_t i = 1; i <= count && i <= 64; ++i)
                {
                    const uint32_t rec = ramU32(table + 4u * i);
                    if (heapPtr(rec) && ramU32(rec + 0xCu) == geom)
                        m.meshes.push_back({ramU32(rec + 0x20u), geom, rec}); // (the packet may come later: at the first draw)
                }
            }
        }
        // what readMeshes found is still so; a loaded model whose clump lists other meshes meanwhile: readMeshes in turn (ownNow)
        bool meshesCurrent(const OwnModel &m)
        {
            if (ramU32(m.info + 4u) != m.key || ramU32(m.info + 0x1Cu) != m.clump)
                return false;
            for (const OwnMesh &o : m.meshes)
                if (ramU32(o.rec + 0xCu) != o.geom || ramU32(o.rec + 0x20u) != o.packet)
                    return false;
            return true;
        }
        std::shared_ptr<const OwnIndex> makeIndex(const std::vector<OwnModel> &models)
        {
            auto ix = std::make_shared<OwnIndex>();
            for (const OwnModel &m : models)
            {
                if (!m.vehicle)
                    continue;
                ix->idOf[m.key] = int(m.id);
                ix->keyOf[int(m.id)] = m.key;
                for (const OwnMesh &o : m.meshes)
                    if (heapPtr(o.packet))
                        ix->packets[o.packet & ~0xFu] = m.key;
            }
            // [sa] CUTCAR: the cutscene models' packets under their own keys; a vehicle model's entry wins
            for (const OwnModel &m : models)
                if (!m.vehicle)
                    for (const OwnMesh &o : m.meshes)
                        if (heapPtr(o.packet))
                            ix->packets.emplace(o.packet & ~0xFu, m.key);
            g_idRebuilds.fetch_add(1, std::memory_order_relaxed);
            return ix;
        }
        // game thread: the index as of now, made again only when something in it changed
        std::shared_ptr<const OwnIndex> ownNow()
        {
            static std::vector<OwnModel> models;
            static std::shared_ptr<const OwnIndex> index;
            static int64_t infosMs = -100000;
            static size_t turn = 0;
            bool changed = !index;
            if (const int64_t now = nowMs(); now - infosMs >= 1000) // the infos themselves: made once, when the game starts
            {
                infosMs = now;
                std::vector<OwnModel> infos = vehicleInfos();
                if (!std::equal(infos.begin(), infos.end(), models.begin(), models.end(),
                                [](const OwnModel &a, const OwnModel &b) { return a.id == b.id && a.info == b.info && a.vehicle == b.vehicle; }))
                {
                    models = std::move(infos);
                    changed = true;
                }
            }
            for (size_t i = 0; i < models.size(); ++i)
                if (changed || !meshesCurrent(models[i]))
                {
                    readMeshes(models[i]);
                    index.reset();
                }
            if (!models.empty()) // one model in full
            {
                OwnModel &m = models[++turn % models.size()];
                const std::vector<OwnMesh> before = m.meshes;
                readMeshes(m);
                if (m.meshes != before)
                    index.reset();
            }
            if (!index)
                index = makeIndex(models);
            return index;
        }
        // PS2X_CHAIN_ASYNC=verify: the same read from the game's structures from scratch
        std::shared_ptr<const OwnIndex> ownFromScratch()
        {
            std::vector<OwnModel> models = vehicleInfos();
            for (OwnModel &m : models)
                readMeshes(m);
            return makeIndex(models);
        }

        // ---- [sa] what the walk and the drawer know of the game ---------------------------------------------------------
        // The walk runs on its own thread while the game goes on, and the drawing later still. Neither reads the game's live
        // structures: all they need is in the chain's KickView, made on the game thread and never changed. The packets a chain refers to are the exception: the game keeps them
        // until the chain's DMA has ended, which is when the walk has.
        // The game fills a packet buffer while it draws and queues it when it is full or, the usual case, when the next frame
        // begins to draw: by then that frame's simulation has moved everything. So a view holds the vehicles and the packets'
        // owners twice: as they were when a frame had been drawn (frameDrawn, before the simulation) and as they are when the
        // chain is queued. A car is looked for in both: the matrix it was drawn with fits one of them.
        struct GameState
        {
            std::shared_ptr<const OwnIndex> own, ownCheck; // (ownCheck: verify)
            std::shared_ptr<const vehfeat::Frame> cars;
        };
        struct KickView
        {
            uint32_t frame = 0; // CTimer's frame counter
            std::shared_ptr<Registry> reg;
            bool active = false; // PC models to draw: the rest is set
            bool hide = false, world = false, peds = false, carId = false;
            GameState drawn, queued;
            bool rest = false; // the first chain since a frame was drawn: the rest of that frame
            // a model's state as this chain's walk first saw it (a load may end meanwhile): one chain draws a car's parts all from
            // the PC model or none. Only the walk uses it (verify: its two walks, one after the other)
            mutable std::unordered_map<const Model *, int> states;
        };
        uint32_t guestFrame();
        std::atomic<uint64_t> g_views{0}, g_viewNs{0}, g_viewNsMax{0}, g_viewsQueued{0};
        bool modelsInUse(const std::shared_ptr<Registry> &reg) { return g_enabled.load(std::memory_order_relaxed) && g_ram && reg && !reg->slots.empty(); }
        GameState gameState() // game thread
        {
            const int64_t from = sa_clock::nowNs();
            GameState g;
            g.own = ownNow();
            g.cars = vehfeat::vehicleFrame(g_ram);
            const uint64_t ns = uint64_t(sa_clock::nowNs() - from);
            g_views.fetch_add(1, std::memory_order_relaxed);
            g_viewNs.fetch_add(ns, std::memory_order_relaxed);
            g_viewNsMax = std::max(g_viewNsMax.load(), ns);
            static const bool check = sa_env::firstIs("PS2X_CHAIN_ASYNC", 'v');
            if (check)
                g.ownCheck = ownFromScratch();
            return g;
        }
        struct
        {
            GameState state;
            uint32_t frame = 0;
            bool queued = true; // a chain was queued since: the frame's rest is on its way
        } g_drawn; // game thread: the frame drawn last
        ps2chain::KickRecord makeView() // game thread
        {
            auto v = std::make_shared<KickView>();
            v->reg = current();
            v->active = modelsInUse(v->reg);
            const bool side = gtasa::t_ramView != nullptr; // SA_PARDRAW: one state, the one it draws
            v->rest = !side && !g_drawn.queued;
            v->frame = v->rest ? g_drawn.frame : guestFrame();
            if (!side)
                g_drawn.queued = true;
            if (!v->active)
                return v;
            v->hide = g_hide.load(std::memory_order_relaxed);
            v->world = g_world.load(std::memory_order_relaxed);
            v->peds = g_peds.load(std::memory_order_relaxed);
            v->carId = g_carId.load(std::memory_order_relaxed);
            if (!side)
                v->drawn = g_drawn.state;
            v->queued = gameState();
            static const bool one = sa_env::is1("SA_MODDRAW_ONEVIEW"); // a test of the tests: the state at the queue only
            if (one)
                v->drawn = GameState{};
            return v;
        }
        std::unordered_map<uint32_t, ps2chain::KickRecord> g_queuedViews; // game thread: chains waiting in the DMA queue, by first tag
        uint32_t tagKey(uint32_t firstTag) { return firstTag & PS2_RAM_MASK; }
        ps2chain::KickRecord viewForKick(uint32_t firstTag) // game thread, ps2chain::setKickRecordSource
        {
            const auto it = g_queuedViews.find(tagKey(firstTag));
            if (it == g_queuedViews.end())
                return makeView();
            ps2chain::KickRecord v = std::move(it->second);
            g_queuedViews.erase(it);
            return v;
        }
        const KickView *walkedView() { return static_cast<const KickView *>(ps2chain::kickRecord().get()); } // the thread that walks
        std::shared_ptr<const KickView> g_procView; // processing thread: of the chain being processed

        // the key of the vehicle model the packet at `a` belongs to; 0: not known
        // (a model loaded into the place of another between the two states: the one whose mesh it is, `expected`, else the state
        // the chain was most likely drawn in)
        uint32_t ownerKeyOf(const KickView &v, uint32_t a, uint32_t expected)
        {
            uint32_t found = 0u;
            for (const GameState *g : {v.rest ? &v.drawn : &v.queued, v.rest ? &v.queued : &v.drawn})
            {
                const OwnIndex *ix = ps2chain::referenceWalk() && g->ownCheck ? g->ownCheck.get() : g->own.get();
                if (!ix)
                    continue;
                if (const auto it = ix->packets.find(a); it != ix->packets.end())
                {
                    if (it->second == expected)
                        return expected;
                    if (!found)
                        found = it->second;
                }
            }
            return found;
        }
        // processing thread: the model id of the vehicle model with this key, -1 when not known; the key of a model id, 0
        const OwnIndex *procIndex() { return g_procView ? g_procView->queued.own.get() : nullptr; }
        int modelIdOfKey(uint32_t key)
        {
            const OwnIndex *ix = procIndex();
            const auto it = ix ? ix->idOf.find(key) : decltype(ix->idOf.end()){};
            return !ix || it == ix->idOf.end() ? -1 : it->second;
        }
        uint32_t keyOfModelId(int id)
        {
            const OwnIndex *ix = procIndex();
            const auto it = ix ? ix->keyOf.find(id) : decltype(ix->keyOf.end()){};
            return !ix || it == ix->keyOf.end() ? 0u : it->second;
        }
        // [sa] HDCARS5: `moddraw idstats [clear]`: unresolved / mismatched console meshes by model, part and owner
        std::map<std::string, uint64_t> g_idStats; // (g_idStatMutex)
        std::mutex g_idStatMutex;
        std::string ps2PartName(const Slot &b)
        {
            for (const auto &at : b.model->ps2.atomics)
                if (at.geometry == b.geom && size_t(at.frame) < b.model->ps2.frames.size())
                    return b.model->ps2.frames[size_t(at.frame)].name;
            return "?";
        }
        void noteIdStat(const char *kind, const Slot &b, const std::string &owner)
        {
            std::string k = std::string(kind) + " " + b.model->name + ":" + ps2PartName(b) + " mesh " + std::to_string(b.mesh) + (owner.empty() ? "" : " owner " + owner);
            std::lock_guard<std::mutex> lock(g_idStatMutex);
            if (g_idStats.size() < 2000 || g_idStats.count(k))
                ++g_idStats[k];
        }
        // [sa] HDCARS5 idresign: the mark cache (address -> slot, checked by the packet's first 32 bytes) can name a mesh of a model
        // freed since: the streamer puts another model's packet at the same address with the same head (DMA tags / unpack headers),
        // so the cached slot is the OLD model's mesh; carid then finds the new owner without such a mesh (id_mismatch) and the
        // console mesh was drawn natively at a frame CARLOGIC moved (bumper / plate sticking out). On a failed identity the packet is
        // signed again and, when it is another mesh, the cache entry and the slot are made again. SA_MODDRAW_IDRESIGN=0 /
        // `moddraw idresign off`: as before.
        std::atomic<bool> g_idResign{sa_env::defaultOn("SA_MODDRAW_IDRESIGN")};
        // [sa] HDCARS5 idhide: a car mesh whose owner still cannot be told (a mesh several models share whose packet no loaded vehicle
        // model holds, or an owner without that mesh) is hidden instead of being drawn natively at a CARLOGIC-moved frame (it showed
        // as console bumpers / plates beside the HD parts). SA_MODDRAW_IDHIDE=0 / `moddraw idhide off`: the console mesh, as before.
        std::atomic<bool> g_idHide{sa_env::defaultOn("SA_MODDRAW_IDHIDE")};
        std::atomic<uint64_t> g_idResigned{0}, g_idResignNone{0}, g_idHidden{0};
        constexpr int kIdHide = -2; // identifySlot: hide the console mesh (tagObserver marks it with no slot)
        // the slot of the OWNER of the packet at `a` for the console mesh slot `slot` is; -1: the console part stays; kIdHide
        int identifySlot(const KickView &view, uint32_t a, int slot, bool again = false)
        {
            const Registry &reg = *view.reg;
            const Slot &b = reg.slots[size_t(slot)];
            if (b.model->world || b.ped || b.model->chassisGeom < 0)
                return slot;
            const uint32_t key = ownerKeyOf(view, a, b.model->key.load(std::memory_order_relaxed));
            static const bool idLog = sa_env::isSet("SA_MODDRAW_IDLOG");
            static std::atomic<int> idLogged{0};
            auto logFail = [&](const char *why) {
                if (!idLog || idLogged.load() >= 400)
                    return;
                ++idLogged;
                std::string others;
                const auto rg = reg.bySig.equal_range(b.sig);
                for (auto it = rg.first; it != rg.second; ++it)
                    others += " " + reg.slots[size_t(it->second)].model->name + ":" + std::to_string(reg.slots[size_t(it->second)].mesh);
                uint64_t sg2 = 0;
                const bool okS = signature(g_ram + a, PS2_RAM_SIZE - a, false, sg2);
                std::fprintf(stderr, "[id] %s%s addr %06x slot %s %s mesh %d shared %d sig %016llx now %016llx%s owner key %08x %s | same:%s\n", why, again ? " (again)" : "", a,
                             b.model->name.c_str(), ps2PartName(b).c_str(), b.mesh, int(b.shared), (unsigned long long)b.sig, (unsigned long long)sg2,
                             okS && sg2 == b.sig ? "" : " STALE", key,
                             key ? (reg.byKey.count(key) ? reg.models[size_t(reg.byKey.at(key))]->name.c_str() : "(no PC model)") : "-", others.c_str());
            };
            // [sa] idresign: the packet signed again; another mesh than the cached slot's = a stale cache entry: identified again
            auto resign = [&](int &out) -> bool {
                if (again || !g_idResign.load(std::memory_order_relaxed))
                    return false;
                uint64_t sig2 = 0;
                if (!signature(g_ram + a, PS2_RAM_SIZE - a, false, sig2) || sig2 == b.sig)
                    return false;
                int ns = -1;
                const auto range = reg.bySig.equal_range(sig2);
                if (range.first != range.second)
                    ns = range.first->second;
                if (g_shareFix && ns >= 0 && reg.slots[size_t(ns)].hide)
                    for (auto it = range.first; it != range.second; ++it)
                        if (!reg.slots[size_t(it->second)].hide)
                        {
                            ns = it->second;
                            break;
                        }
                {
                    std::lock_guard<std::mutex> lock(g_cacheMutex);
                    CacheEntry e;
                    std::memcpy(e.head, g_ram + a, 32);
                    e.slot = ns;
                    e.data = dataProbe(g_ram + a, PS2_RAM_SIZE - a);
                    e.regUid = reg.uid;
                    g_cache[a] = e;
                }
                g_idResigned.fetch_add(1, std::memory_order_relaxed);
                if (ns < 0)
                {
                    g_idResignNone.fetch_add(1, std::memory_order_relaxed); // a mesh of no PC model: the console mesh
                    out = -1;
                    return true;
                }
                out = identifySlot(view, a, ns, true);
                return true;
            };
            if (!key)
            {
                g_idUnresolved.fetch_add(1, std::memory_order_relaxed);
                noteIdStat(b.shared ? "U-shared" : "U-own", b, std::string());
                int r;
                if (resign(r)) // (a stale entry: the address holds another model's / a map object's mesh now)
                    return r;
                if (!b.shared)
                {
                    // [sa] CUTCAR: a mesh of a cutscene car that its PC car shares: the PC car's part (the game's vehicle is the usual owner)
                    if (!b.model->aliasOf.empty())
                    {
                        const auto range = reg.bySig.equal_range(b.sig);
                        for (auto it = range.first; it != range.second; ++it)
                            if (reg.slots[size_t(it->second)].model->name == b.model->aliasOf)
                                return it->second;
                    }
                    return slot; // a mesh no other model shares can only be this one's
                }
                logFail("unresolved");
                if (g_idHide.load(std::memory_order_relaxed))
                {
                    g_idHidden.fetch_add(1, std::memory_order_relaxed);
                    return kIdHide;
                }
                return -1;
            }
            if (key == b.model->key.load(std::memory_order_relaxed))
            {
                g_idResolved.fetch_add(1, std::memory_order_relaxed);
                return slot;
            }
            const auto own = reg.byKey.find(key);
            if (own == reg.byKey.end())
            {
                g_idNoPc.fetch_add(1, std::memory_order_relaxed); // the owner has no PC model: the console part
                return -1;
            }
            int best = -1;
            const auto range = reg.bySig.equal_range(b.sig);
            for (auto it = range.first; it != range.second; ++it)
            {
                const Slot &o = reg.slots[size_t(it->second)];
                if (o.modelIndex != own->second)
                    continue;
                if (best < 0 || o.mesh == b.mesh)
                    best = it->second;
            }
            if (best < 0)
            {
                noteIdStat("M", b, reg.models[size_t(own->second)]->name);
                if (g_idMismatch.fetch_add(1, std::memory_order_relaxed) < 40) // [sa] HDCARS4 diagnostics
                    std::fprintf(stderr, "[moddraw] id mismatch: %06x mesh of %s %s (geom %d mesh %d), owner %s has no such mesh\n", a,
                                 b.model->name.c_str(), ps2PartName(b).c_str(), b.geom, b.mesh, reg.models[size_t(own->second)]->name.c_str());
                int r;
                if (resign(r))
                    return r;
                logFail("mismatch");
                if (g_idHide.load(std::memory_order_relaxed))
                {
                    g_idHidden.fetch_add(1, std::memory_order_relaxed);
                    return kIdHide;
                }
                return -1;
            }
            g_idChanged.fetch_add(1, std::memory_order_relaxed);
            return best;
        }

        // [sa] whether tagObserver can mark anything (else the walker leaves it out, and may run beside the game)
        bool observerActive()
        {
            const KickView *view = walkedView();
            return view && view->active;
        }

        uint32_t tagObserver(uint32_t, uint32_t id, uint32_t target, uint32_t, uint32_t, uint64_t, uint32_t, bool)
        {
            if (id != 5u)
                return 0u;
            const KickView *const view = walkedView(); // [sa] the game's state, the switches: from there only
            if (!view || !view->active)
                return 0u;
            const std::shared_ptr<Registry> &reg = view->reg;
            const uint32_t a = target & (PS2_RAM_MASK & ~0xFu);
            if (a + 32u > PS2_RAM_SIZE)
                return 0u;
            g_calls.fetch_add(1, std::memory_order_relaxed);
            const uint8_t *p = g_ram + a;
            int slot = -1;
            {
                std::lock_guard<std::mutex> lock(g_cacheMutex);
                auto it = g_cache.find(a);
                bool hit = it != g_cache.end() && it->second.regUid == reg->uid && it->second.slot < static_cast<int>(reg->slots.size()) && std::memcmp(it->second.head, p, 32) == 0;
                const bool dataOn = g_cacheData.load(std::memory_order_relaxed);
                const uint64_t probe = dataOn ? dataProbe(p, PS2_RAM_SIZE - a) : 0;
                if (hit && dataOn && it->second.slot >= 0 && it->second.data != probe)
                {
                    g_cacheDataMiss.fetch_add(1, std::memory_order_relaxed); // [sa] BOATLAND: another mesh of the same layout
                    hit = false;
                }
                if (hit && it->second.slot >= 0 && g_cacheCheck.load(std::memory_order_relaxed))
                {
                    // [sa] `moddraw cachecheck on`: the signature again; a cached slot whose mesh is not the one now at the address
                    // (the game reused the memory of a freed model) is counted
                    uint64_t sig2;
                    const bool ok2 = signature(p, PS2_RAM_SIZE - a, false, sig2);
                    const Slot &cs = reg->slots[size_t(it->second.slot)];
                    if (!ok2 || sig2 != cs.sig)
                    {
                        const uint64_t n = g_cacheStale.fetch_add(1, std::memory_order_relaxed);
                        if (n < 12)
                            std::fprintf(stderr, "[moddraw] stale cache: address %06x cached %s mesh %d, now %s\n", a, cs.model->name.c_str(), cs.mesh,
                                         ok2 ? "another mesh" : "no mesh");
                        hit = false;
                    }
                }
                if (hit)
                    slot = it->second.slot;
                else
                {
                    uint64_t sig;
                    if (signature(p, PS2_RAM_SIZE - a, false, sig))
                    {
                        const auto range = reg->bySig.equal_range(sig);
                        if (range.first != range.second)
                            slot = range.first->second;
                        // [sa] a mesh several disc models share (a taxi's doors are a police car's): one the PC model
                        // draws rather than one it hides; the draw finds the car's own model later (retarget)
                        if (g_shareFix && slot >= 0 && reg->slots[size_t(slot)].hide)
                            for (auto it = range.first; it != range.second; ++it)
                                if (!reg->slots[size_t(it->second)].hide)
                                {
                                    slot = it->second;
                                    break;
                                }
                    }
                    if (g_cache.size() > 200000u)
                        g_cache.clear();
                    CacheEntry e;
                    std::memcpy(e.head, p, 32);
                    e.slot = slot;
                    e.data = probe;
                    e.regUid = reg->uid;
                    g_cache[a] = e;
                }
            }
            if (slot >= 0 && view->carId)
                slot = identifySlot(*view, a, slot); // [sa] the owner's own part, or the console part
            if (slot == kIdHide) // [sa] HDCARS5 idhide: no slot = markHandler draws nothing, the console mesh is skipped
                return ps2chain::kReplaceWithMark | ps2chain::kSkipWithMark | (reg->parity << kSlotBits) | kMaxSlots;
            if (slot < 0)
                return 0u;
            const Slot &s = reg->slots[size_t(slot)];
            if (s.model->world && !view->world)
                return 0u; // [sa] `worldobj off` / SA_MODDRAW_WORLD=0: the console's map object (the PC one not even loaded)
            constexpr int kConsolePed = 8; // pedFallback
            const auto [seen, first] = view->states.try_emplace(s.model, 0);
            if (first)
                seen->second = s.model->state.load(std::memory_order_acquire) | (s.model->pedFallback.load(std::memory_order_relaxed) ? kConsolePed : 0);
            if ((seen->second & ~kConsolePed) != 2)
            {
                // the PC model is not loaded yet: the console model is drawn meanwhile (its parts hidden too, or none)
                if (s.model->state.load(std::memory_order_relaxed) == 0)
                    requestLoad(reg->models[size_t(s.modelIndex)]);
                s.model->demand.fetch_add(1, std::memory_order_relaxed);
                g_notReady.fetch_add(1, std::memory_order_relaxed);
                // [sa] CARS8: a stand-in car's console parts sit at the PC pivots (bumpers 2 m out): skipped until the PC model is ready
                if (s.model->standIn && !s.model->world && !s.ped && g_standInHide.load(std::memory_order_relaxed))
                {
                    g_standInHidden.fetch_add(1, std::memory_order_relaxed);
                    return ps2chain::kReplaceWithMark | ps2chain::kSkipWithMark | (reg->parity << kSlotBits) | kMaxSlots;
                }
                return 0u;
            }
            if (s.hide && !view->hide)
                return 0u;
            if (s.model->world)
                g_worldMarked.fetch_add(1, std::memory_order_relaxed);
            if (s.ped && (!view->peds || (seen->second & kConsolePed)))
                return 0u; // the console ped
            g_marked.fetch_add(1, std::memory_order_relaxed);
            return ps2chain::kReplaceWithMark | ps2chain::kSkipWithMark | (reg->parity << kSlotBits) | (static_cast<uint32_t>(slot) & kMaxSlots);
        }

        // ---- drawing (the processing thread) -------------------------------------------------------------------------
        constexpr uint32_t kVuFrom = 700; // the qwords kept: 700..1023 (a ped's bone palette from 716, the header from 940)
        struct Pending
        {
            bool valid = false;
            std::shared_ptr<Registry> reg;
            Model *model = nullptr;
            int geom = -1;
            uint64_t matrixHash = 0;
            uint8_t vu[(1024 - kVuFrom) * 16];
            uint8_t palSeen[(1008 - kPaletteQ) * 16]; // [sa] the palette at the previous mark of this ped (merge)
            int prog = 0; // 1 ce54, 2 da89, 3 dd4c (skinned peds), 0 other
            int slot = -1; // [sa] the slot of its last mesh (the registry's)
            float pedScale[4] = {-1, -1, -1, -1}; // a ped: the game's colour scale for its material (d1019 / (material / 255))
            float worldScale[4] = {-1, -1, -1, -1}; // [sa] a world object: the same, of its first console mesh
            int64_t queuedMs = 0; // waiting for its chassis since
            uint32_t queuedFrame = 0; // [sa] the game frame it was queued in
            bool idKnown = false;     // [sa] car identity: its slot is the owner model's own (a mesh several models share)
            int lastMesh = -1, numMeshes = 0; // [sa] chainfix: the console meshes of this atomic seen so far / it has
            bool carried = false;            // [sa] chainfix: kept over a chain end (the atomic went on in the next chain)
            std::unordered_map<uint32_t, std::array<float, 4>> colours; // tag -> the game's colour scale (d1019)
        } g_pending;
        std::atomic<uint64_t> g_atomicsDrawn{0}, g_meshDraws{0}, g_envDraws{0}, g_otherProg{0}, g_missingLoad{0};
        // [sa] distance LOD of PC vehicles (the HD packs have 60-130 meshes and 20k-100k triangles a car): a mesh farther than
        // g_lodNear metres whose bounding sphere is smaller than g_lodK of its depth (radius / depth: ~1000 * k pixels of radius
        // at 1080p) is not drawn. Lamps and the steering wheel always are. SA_MODDRAW_LOD=0 / `moddraw lod off`: every mesh
        // (the old behaviour); SA_MODDRAW_LOD_K, SA_MODDRAW_LOD_NEAR: the two numbers; `moddraw lod K [NEAR]`.
        std::atomic<bool> g_lod{sa_env::defaultOn("SA_MODDRAW_LOD")};
        std::atomic<float> g_lodK{sa_env::isSet("SA_MODDRAW_LOD_K") ? float(sa_env::doubleOr("SA_MODDRAW_LOD_K", 0.0)) : 0.004f};
        std::atomic<float> g_lodNear{sa_env::isSet("SA_MODDRAW_LOD_NEAR") ? float(sa_env::doubleOr("SA_MODDRAW_LOD_NEAR", 0.0)) : 12.0f};
        std::atomic<uint64_t> g_lodSkipped{0}, g_lodSeen{0};
        std::atomic<uint64_t> g_partsNoZWrite{0}; // [sa] DOORSEE: parts drawn while the game's ZBUF_1 had depth writes off
        std::atomic<float> g_scale{-1.0f}; // d1019 / (material / 255), measured on non-tag materials
        uint64_t g_meshResetsSeen = 0;
        std::unordered_set<uint64_t> g_sentMeshes;
        std::mutex g_statMutex;
        std::map<uint32_t, std::array<float, 4>> g_lastTagColours; // diagnostics
        std::atomic<int> g_traceLeft{0};   // `moddraw trace N`: the next N atomics drawn, for the reply
        std::vector<std::string> g_trace;  // (g_statMutex)
        std::atomic<int> g_worldTraceLeft{0};  // [sa] `worldobj trace N`: the game's data of the next N world objects drawn
        std::vector<std::string> g_worldTrace; // (g_statMutex)
        std::map<std::string, uint64_t> g_otherProgs; // [sa] (g_statMutex) atomics by VU1 program and model: `moddraw progs`
        std::atomic<bool> g_progStats{false};          // [sa] counted from the first `moddraw progs` on

        const float *vq(const Pending &p, uint32_t q) { return reinterpret_cast<const float *>(p.vu + (q - kVuFrom) * 16); }

        // the window matrix of a model drawn with transform T: the VU1 setup's view rows M0 (data 1008..1011) composed with T
        // into Mt (rows by input component), then folded with the scale / offset as the VU1 setup does (vu1_window.h)
        void composeWindow(const Mat &T, const float *const M0[4], const float *scale, float ox, float oy, float oz, float Mt[4][4], float *k)
        {
            const float *cols[3] = {T.right, T.up, T.at};
            for (int c = 0; c < 4; ++c)
            {
                for (int r = 0; r < 3; ++r)
                    Mt[r][c] = cols[r][0] * M0[0][c] + cols[r][1] * M0[1][c] + cols[r][2] * M0[2][c];
                Mt[3][c] = T.pos[0] * M0[0][c] + T.pos[1] * M0[1][c] + T.pos[2] * M0[2][c] + M0[3][c];
            }
            const float *rows[4] = {Mt[0], Mt[1], Mt[2], Mt[3]};
            core::vu1win::foldWindow(rows, scale, ox, oy, oz, k);
        }

        // [sa] cutscene objects (cs*.dff: the cutscene cars) are drawn by RenderWare's stock lit PS2All program (VU1 upload
        // 0x1173): the same data layout as the car programs (window matrix 1008.., lights from 980, material colour 1019) but no
        // state packet of its own (the material's GS state comes before, over PATH2). SA_MODDRAW_CUTPROG=0: not recognised
        // (as before: drawn with the car program's state packet at 973)
        std::atomic<bool> g_cutProg{true};
        constexpr int kProgPs2AllLit = 4;
        // [sa] world objects: the map's building programs (prelit, no lights): CCustomBuildingDNPipeline (VU1 upload 0xd806:
        // day and night vertex colours blended by the game's balance at data 974) and CCustomBuildingPipeline (0xd59b)
        constexpr int kProgBuildingDN = 5;
        constexpr int kProgBuilding = 6;
        bool isWorldProg(int prog) { return prog == kProgBuildingDN || prog == kProgBuilding; }
        int identify(const uint8_t *code)
        {
            if (!code)
                return 0;
            uint32_t w1038 = 0, w00b0 = 0;
            std::memcpy(&w1038, code + 0x1038u, 4);
            std::memcpy(&w00b0, code + 0x00b0u, 4);
            if (w1038 == core::vu1win::kCode1038CarCe54) return 1;
            if (w1038 == core::vu1win::kCode1038CarDa89) return 2;
            if (w1038 == core::vu1win::kCode1038PedDd4c) return 3;
            if (w1038 == 0x800943f5u && w00b0 == 0x4000000fu && g_cutProg.load(std::memory_order_relaxed)) return kProgPs2AllLit;
            // (the 2D / helper programs share the word at 0x1038 with the building program: told apart by 0x00b0, as the native
            // world renderer does)
            const bool helper = core::vu1win::helperProgram(w00b0);
            if (w1038 == core::vu1win::kCode1038BuildingDN && !helper) return kProgBuildingDN;
            if (w1038 == core::vu1win::kCode1038Building && !helper) return kProgBuilding;
            return 0;
        }

        void sendState(const Pending &p, uint32_t q)
        {
            uint32_t w0;
            std::memcpy(&w0, p.vu + (q - kVuFrom) * 16, 4);
            const uint32_t nloop = w0 & 0x7FFFu;
            if (nloop == 0 || nloop > 16 || q + 1 + nloop > 1024)
                return;
            GS *gs = ps2hle::gs();
            if (!gs)
                return;
            gsSetCurrentGifPath(1);
            gs->processGIFPacket(p.vu + (q - kVuFrom) * 16, (1u + nloop) * 16u);
        }

        // one GS register through A+D (PATH1, as the console model's own state)
        void sendReg(uint8_t reg, uint64_t value) { sa::gsreg::writeAD(reg, value); }

        // [sa] vehicle features: the vehicle the atomic being drawn belongs to (set around drawAtomic; null: unknown)
        const vehfeat::Car *g_drawCar = nullptr;
        std::atomic<uint64_t> g_lampDraws{0}, g_glowDraws{0}, g_steerDraws{0};

        // a lit lamp's colour (the vertex colour, 0..255 per channel: 128 = the texture as it is); false: dark. `glow`: the
        // glow sprite's question (head / tail / fog lamps have the game's own coronas)
        bool lampLit(const LampOf &l, const vehfeat::Car *car, const Loaded &ld, bool redWhite, bool glow, float out[3])
        {
            using namespace vehfeat;
            if (!car)
                return false;
            auto set = [&](float r, float g, float b) { out[0] = r; out[1] = g; out[2] = b; };
            const int rear = l.left ? 3 : 2, front = l.left ? 0 : 1;
            switch (l.lamp)
            {
            case LAMP_HEAD:
                if (glow || !on(F_LIGHTS) || !car->lights || car->lightBroken[front])
                    return false;
                set(255, 250, 235);
                return true;
            case LAMP_FOG:
                if (glow || !on(F_LIGHTS) || !on(F_FOG) || !car->lights)
                    return false;
                set(255, 250, 220);
                return true;
            case LAMP_TAIL:
                if (!on(F_LIGHTS) || car->lightBroken[rear])
                    return false;
                if (car->brake && !ld.brakeMat) // no brake lamps of its own: the tail lamps brighten
                {
                    set(255, 30, 20);
                    return !glow || !ld.brakeGlow;
                }
                if (!car->lights)
                    return false;
                // [sa] DOUBLELAMPS: the glow of the tail lamps is the game's rear corona's stand-in (that corona is not drawn for a model
                // with rear lamps of its own, `ownsRearLamps`); only where the corona is not drawn, so the glow is not a second one
                if (glow && !ld.ownRear)
                    return false;
                set(190, 22, 14);
                return true;
            case LAMP_BRAKE:
                if (!on(F_LIGHTS) || !car->brake || car->lightBroken[rear])
                    return false;
                set(255, 25, 15);
                return true;
            case LAMP_REVERSE:
                if (!on(F_LIGHTS) || !car->reverse)
                    return false;
                set(255, 255, 245);
                return true;
            case LAMP_SIGNAL:
                if (!on(F_INDICATORS) || !(l.left ? car->blinkLeft : car->blinkRight))
                    return false;
                set(255, 150, 20);
                return true;
            case LAMP_SIREN:
            {
                if (!on(F_SIRENS) || !car->siren)
                    return false;
                // the two sides take turns, each with a double flash; segments a little apart
                const float t = car->sirenTime + 0.04f * float(std::max(0, l.siren) % 4);
                const float phase = std::fmod(t, 0.6f) / 0.6f;
                if ((phase < 0.5f) != l.left)
                    return false;
                const float local = std::fmod(phase, 0.5f) / 0.5f;
                if (!(local < 0.3f || (local > 0.45f && local < 0.75f)))
                    return false;
                if (l.left)
                    set(255, 30, 20);
                else if (redWhite)
                    set(255, 255, 255);
                else
                    set(40, 90, 255);
                return true;
            }
            case LAMP_TAXI:
                if (glow || !on(F_LIGHTS) || !car->taxiLight)
                    return false;
                set(255, 240, 190);
                return true;
            default:
                return false;
            }
        }

        // an unlit lamp of the extra tags: a plain lens colour instead of the tag colour (a cyan reverse lamp ...)
        bool lampOffTint(const LampOf &l, bool redWhite, uint8_t out[3])
        {
            auto set = [&](uint8_t r, uint8_t g, uint8_t b) { out[0] = r; out[1] = g; out[2] = b; return true; };
            switch (l.lamp)
            {
            case LAMP_BRAKE: return set(150, 30, 28);
            case LAMP_REVERSE: case LAMP_FOG: return set(190, 190, 186);
            case LAMP_SIGNAL: return set(190, 120, 40);
            case LAMP_SIREN: return l.left ? set(150, 30, 28) : redWhite ? set(190, 190, 190) : set(40, 60, 150);
            default: return false;
            }
        }

        // the glow sprite's texture: white, alpha falling off from the centre
        TexRef glowTexture()
        {
            static TexRef ref = [] {
                const uint32_t n = 32;
                std::vector<uint32_t> px(n * n);
                for (uint32_t y = 0; y < n; ++y)
                    for (uint32_t x = 0; x < n; ++x)
                    {
                        const float dx = (x + 0.5f) / n * 2.0f - 1.0f, dy = (y + 0.5f) / n * 2.0f - 1.0f;
                        const float r = std::sqrt(dx * dx + dy * dy);
                        const float a = std::clamp(1.0f - r, 0.0f, 1.0f);
                        const uint32_t av = static_cast<uint32_t>(255.0f * a * a);
                        px[size_t(y) * n + x] = 0x00FFFFFFu | (av << 24);
                    }
                return registerTexture(n, n, std::move(px), true);
            }();
            return ref;
        }

        // a rotation about the axis `a` (unit) through `p` by `ang` radians
        Mat rotationAbout(const float *p, const float *a, float ang)
        {
            const float c = std::cos(ang), s = std::sin(ang), t = 1.0f - c;
            const float x = a[0], y = a[1], z = a[2];
            Mat r;
            r.right[0] = t * x * x + c;     r.right[1] = t * x * y + s * z; r.right[2] = t * x * z - s * y;
            r.up[0] = t * x * y - s * z;    r.up[1] = t * y * y + c;        r.up[2] = t * y * z + s * x;
            r.at[0] = t * x * z + s * y;    r.at[1] = t * y * z - s * x;    r.at[2] = t * z * z + c;
            float rp[3];
            applyDir(r, p, rp);
            for (int i = 0; i < 3; ++i)
                r.pos[i] = p[i] - rp[i];
            return r;
        }

        // [sa] a world object drawn by a building program (0xd806 day / night, 0xd59b): the PC meshes prelit, as the native world
        // renderer draws the console's (sa_hle_world.cpp): GS window matrix from data 1008..1017, colour = min(offset + vertex
        // colour x scale, 255) with the game's scale (data 1019, here per PC material: the game's brightness x the material's
        // colour) and offset (data 975 x 1020.x), the vertex colour the day / night blend of the PC file's two prelit colours by
        // the game's balance (data 974.x colour, .y alpha: 0 day, 1 night; 0xd59b: the day colour), fog as the program's mode
        // (data 1023). Vehicle colour tags (a car file used as a map object) are drawn light grey, as on a car without them
        // [sa] DNKEYS: the renderer's key of a day / night mesh at one balance. The balance was folded into the mesh's key over the bits
        // of the model's serial number: two models 256 loads apart had the same key at two times of the day, and the second one was drawn with the
        // vertices sent for the first (roads and walls of other places through the map of Proper Fixes, once more than 256 models were loaded and
        // the hour had changed: a new game, whose first scenes do both). Now a number of its own, bit 55 set (no serial reaches it).
        // SA_MODDRAW_DNKEYS=0: folded, as before
        uint64_t worldKey(Loaded &ld, const DrawMesh &dm, uint32_t stepC, uint32_t stepA) // processing thread
        {
            static const bool own = sa_env::defaultOn("SA_MODDRAW_DNKEYS");
            static uint64_t next = 0;
            uint64_t &key = ld.worldKeys[{dm.key, stepC << 8 | stepA}];
            if (!key)
                key = own ? (0xF3ull << 56 | 1ull << 55 | ++next) : (dm.key ^ (uint64_t(0x80u | stepC) << 40) ^ (uint64_t(stepA) << 48));
            return key;
        }
        void drawWorld(Pending &p, const Mat &T, Model &m, Loaded &ld, const std::vector<DrawMesh> &meshes, GS *gs)
        {
            const float *M0[4] = {vq(p, 1008), vq(p, 1009), vq(p, 1010), vq(p, 1011)};
            const float *clipZW = vq(p, 1014), *scale = vq(p, 1015), *offset = vq(p, 1016), *extraOff = vq(p, 1017);
            const float ox = offset[0] + extraOff[0], oy = offset[1] + extraOff[1], oz = offset[2];
            float k[16];
            {
                float Mt[4][4];
                composeWindow(T, M0, scale, ox, oy, oz, Mt, k);
            }
            uint32_t mode;
            std::memcpy(&mode, vq(p, 1023), 4);
            const bool fog = (mode & 3u) != 0;
            const bool dnProg = p.prog == kProgBuildingDN;
            const float *d974 = vq(p, 974), *d975 = vq(p, 975), *d1020 = vq(p, 1020);
            const float tC = dnProg ? std::clamp(d974[0], 0.0f, 1.0f) : 0.0f, tA = dnProg ? std::clamp(d974[1], 0.0f, 1.0f) : 0.0f;
            // the balance in 1/32 steps: a mesh with day / night colours is sent again only when its step changes
            const uint32_t stepC = static_cast<uint32_t>(std::lround(tC * 32.0f)), stepA = static_cast<uint32_t>(std::lround(tA * 32.0f));
            const float fc = float(stepC) / 32.0f, fa = float(stepA) / 32.0f;
            float base[4];
            for (int c = 0; c < 4; ++c)
                base[c] = p.worldScale[0] >= 0.0f ? p.worldScale[c] : 0.5f;
            const float offs[3] = {d975[0] * d1020[0], d975[1] * d1020[0], d975[2] * d1020[0]};
            static thread_local std::vector<uint8_t> tmp;
            for (const DrawMesh &dm : meshes)
            {
                const Material &mat = m.pc.geometries[size_t(dm.geometry)].materials[dm.material];
                const TexRef *tex = nullptr;
                if (!mat.texture.empty())
                    if (auto it = ld.textures.find(mat.texture); it != ld.textures.end())
                        tex = &it->second;
                // the vertices: cached per mesh (and per balance step when its day and night colours differ)
                const uint64_t key = dm.dn ? worldKey(ld, dm, stepC, stepA) : dm.key;
                const void *verts = nullptr;
                if (!g_sentMeshes.count(key))
                {
                    tmp.resize(size_t(dm.count) * 32u);
                    for (uint32_t i = 0; i < dm.count; ++i)
                    {
                        const float *v = &dm.verts[size_t(i) * 12];
                        float *o = reinterpret_cast<float *>(tmp.data() + size_t(i) * 32u);
                        o[0] = v[0]; o[1] = v[1]; o[2] = v[2];
                        o[3] = v[3]; o[4] = v[4]; o[5] = 1.0f;
                        uint8_t day[4], night[4], col[4];
                        std::memcpy(day, v + 9, 4);
                        std::memcpy(night, v + 10, 4);
                        for (int c = 0; c < 4; ++c)
                        {
                            const float t = c == 3 ? fa : fc;
                            col[c] = static_cast<uint8_t>(std::clamp(day[c] + (float(night[c]) - float(day[c])) * t, 0.0f, 255.0f));
                        }
                        std::memcpy(o + 6, col, 4);
                        o[7] = 0.0f;
                    }
                    verts = tmp.data();
                }
                GSNativeDraw d;
                d.kind = GSNativeDraw::VcsWorld;
                d.vertexStride = 32;
                d.vertexCount = dm.count;
                d.drawCount = dm.count;
                d.meshKey = key;
                d.transient = false;
                d.vertices = verts;
                d.hostTexture = tex ? tex->key : 0;
                float *kk = d.constants;
                core::vu1win::windowTex(kk, k); // texture matrix: (u, v, 1)
                uvAnimConstants(m.pc, mat, kk); // [sa] UVANIM
                uint8_t mc[4];
                std::memcpy(mc, mat.color, 4);
                if (isTag(rgbOf(mc)))
                    mc[0] = mc[1] = mc[2] = isLightTag(rgbOf(mc)) ? 40 : 200;
                for (int c = 0; c < 4; ++c)
                    kk[28 + c] = base[c] * mc[c] / 255.0f;
                kk[32] = offs[0]; kk[33] = offs[1]; kk[34] = offs[2]; kk[35] = 0.0f;
                kk[36] = kk[37] = kk[38] = kk[39] = 255.0f;
                if (fog)
                    core::vu1win::fog(kk, clipZW);
                kk[44 + 12 + 3] = 1.0f; // clip-test rows: none (C = (0, 0, 0, 1))
                d.constantCount = 60;
                // (blended too while the game fades the object in: its alpha scale below the opaque 128 / 255)
                const bool blend = (tex && tex->alpha) || mat.color[3] < 255 || kk[31] < 0.49f;
                const uint64_t prim = 4u | (1u << 3) | (fog ? (1u << 5) : 0u) | (blend ? (1u << 6) : 0u); // TRISTRIP IIP FGE ABE
                if (gs->submitNative(prim, d))
                {
                    if (verts)
                    {
                        g_sentMeshes.insert(key);
                        g_worldUploads.fetch_add(1, std::memory_order_relaxed);
                    }
                    g_worldMeshes.fetch_add(1, std::memory_order_relaxed);
                    g_meshDraws.fetch_add(1, std::memory_order_relaxed);
                }
            }
            g_worldAtomics.fetch_add(1, std::memory_order_relaxed);
            m.worldDraws.fetch_add(1, std::memory_order_relaxed);
        }

        // [sa] which branch of drawPending handed the atomic over (`moddraw trace`)
        const char *g_path = "";
        extern uint32_t g_chainSerial;
        uint32_t g_procFrame = 0; // [sa] the game frame of the chain being processed (the processing thread; see queuedObserver)

        // [sa] Part audit (HD car flicker): per game frame, what happened to every vehicle part on the processing thread -
        // the console meshes the game sent (marks), each PC part drawn (car, model, geometry, path) and each part not drawn
        // (dropped as a duplicate, waited, hidden). A part a car showed in frames N-2 and N but not in N-1 is a GAP: one frame
        // without it = the flicker. Counters in the `moddraw` line (audit_frames, gaps, car_gaps, ...); `moddraw audit` lists
        // the last gaps with that frame's events. SA_MODDRAW_AUDIT=0 / `moddraw audit off`: not recorded.
        std::atomic<bool> g_audit{sa_env::defaultOn("SA_MODDRAW_AUDIT")};
        struct AuditEvt
        {
            uint32_t car; // the vehicle (guest address; 0 unknown)
            const Model *model;
            int geom;
            char what; // D drawn, M mark (console mesh sent), H hidden mark, A dropped (drawn for that car already), X dropped
                       // in a flush (duplicate), W waits for its chassis, U drawn unplaced, R dropped (the model hides it)
            const char *path;
            uint32_t chain; // the chain's number (g_audChainNo)
        };
        struct AuditFrame
        {
            uint32_t frame = 0;
            std::vector<AuditEvt> ev;
            std::map<uint32_t, std::map<std::pair<const Model *, int>, int>> drawn; // car -> (model, geom) -> draws
        };
        AuditFrame g_aud[3]; // [0] N-2, [1] N-1, [2] N (the frame being recorded)
        std::atomic<uint64_t> g_audFrames{0}, g_audGaps{0}, g_audCarGaps{0}, g_audGapFrames{0}, g_audSkips{0}, g_audWaitGaps{0}, g_audChassisTwice{0};
        std::deque<std::string> g_audLog; // (g_statMutex) the last gaps
        struct AuditChain
        {
            uint32_t tag, now;
            bool found;
            int chassis = 0, draws = 0;
        };
        uint32_t g_audChainNo = 0;
        // [sa] part audit by DISPLAY frame: the game's frame counter read at a chain's kick jitters against what the chains hold,
        // so the audit's frames follow the stream instead: the game sets GS FRAME_1 (over PATH2) a dozen times at the start of
        // its 3D frame, all in one chain (one draw buffer + a render target); the first FRAME_1 write of a chain is a display
        // frame boundary in stream order. Seen on the processing thread (DIRECT handler).
        uint32_t g_dispSerial = 0, g_dispFbpChain = 0xFFFFFFFFu;
        std::deque<std::pair<uint32_t, uint32_t>> g_fbpLog; // (g_statMutex) the last FRAME_1 FBPs written: fbp, chain
        std::atomic<bool> g_auditDisplay{true};
        void auditRoll(uint32_t frame);
        void noteFbp(uint32_t fbp)
        {
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                g_fbpLog.push_back({fbp, g_audChainNo});
                while (g_fbpLog.size() > 64)
                    g_fbpLog.pop_front();
            }
            if (g_audChainNo == g_dispFbpChain)
                return;
            g_dispFbpChain = g_audChainNo;
            ++g_dispSerial;
            if (g_auditDisplay.load(std::memory_order_relaxed))
                auditRoll(g_dispSerial);
        }
        void directHandler(const uint8_t *data, uint32_t bytes)
        {
            // GIF packets: PACKED A+D writes of FRAME_1 (0x4C)
            uint32_t pos = 0;
            while (pos + 16 <= bytes)
            {
                uint64_t lo, hi;
                std::memcpy(&lo, data + pos, 8);
                std::memcpy(&hi, data + pos + 8, 8);
                pos += 16;
                const uint32_t nloop = uint32_t(lo & 0x7FFFu);
                const uint32_t flg = uint32_t((lo >> 58) & 3u);
                uint32_t nreg = uint32_t((lo >> 60) & 0xFu);
                if (nreg == 0)
                    nreg = 16;
                if (flg == 0)
                {
                    for (uint32_t l = 0; l < nloop; ++l)
                        for (uint32_t r = 0; r < nreg; ++r)
                        {
                            if (pos + 16 > bytes)
                                return;
                            if (((hi >> (4 * r)) & 0xFu) == 0xEu)
                            {
                                uint64_t v;
                                std::memcpy(&v, data + pos, 8);
                                if (data[pos + 8] == 0x4C)
                                    noteFbp(uint32_t(v & 0x1FFu));
                            }
                            pos += 16;
                        }
                }
                else if (flg == 1)
                    pos += ((nloop * nreg + 1) / 2) * 16;
                else
                    pos += nloop * 16;
            }
        }
        std::deque<AuditChain> g_audChains; // (g_statMutex) the last chains processed: their frame tag, the counter now, car draws
        void auditEvt(uint32_t car, const Model *m, int geom, char what)
        {
            if (!g_audit.load(std::memory_order_relaxed) || !m || m->chassisGeom < 0 || m->world || m->ped.active)
                return;
            g_aud[2].ev.push_back({car, m, geom, what, g_path, g_audChainNo});
            if (what == 'D')
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                if (!g_audChains.empty())
                {
                    ++g_audChains.back().draws;
                    g_audChains.back().chassis += geom == m->chassisGeom;
                }
            }
        }
        std::string auditGeomName(const Model *m, int geom)
        {
            for (const auto &a : m->ps2.atomics)
                if (a.geometry == geom)
                    return m->ps2.frames[size_t(a.frame)].name;
            return "geom" + std::to_string(geom);
        }
        void auditRoll(uint32_t frame)
        {
            if (!g_audit.load(std::memory_order_relaxed) || frame == g_aud[2].frame)
                return;
            AuditFrame &cur = g_aud[2];
            for (const AuditEvt &e : cur.ev)
                if (e.what == 'D')
                    ++cur.drawn[e.car][{e.model, e.geom}];
            g_audFrames.fetch_add(1, std::memory_order_relaxed);
            for (const auto &[car, parts] : cur.drawn) // a car whose chassis was drawn twice in one frame (a cut atomic drawn twice)
                for (const auto &[key, cnt] : parts)
                    if (car && key.second == key.first->chassisGeom && cnt >= 2)
                        g_audChassisTwice.fetch_add(1, std::memory_order_relaxed);
            if (cur.frame != 0 && frame != cur.frame + 1u)
                g_audSkips.fetch_add(1, std::memory_order_relaxed);
            // the middle frame against its neighbours (consecutive game frames only)
            const AuditFrame &a = g_aud[0], &b = g_aud[1], &c = cur;
            if (a.frame && b.frame == a.frame + 1u && c.frame == b.frame + 1u)
            {
                bool any = false;
                for (const auto &[car, partsA] : a.drawn)
                {
                    if (car == 0)
                        continue;
                    const auto itC = c.drawn.find(car);
                    if (itC == c.drawn.end())
                        continue;
                    const auto itB = b.drawn.find(car);
                    std::string missing;
                    int n = 0;
                    for (const auto &[key, cntA] : partsA)
                    {
                        const auto kc = itC->second.find(key);
                        if (kc == itC->second.end())
                            continue;
                        const int want = std::min(cntA, kc->second);
                        int have = 0;
                        if (itB != b.drawn.end())
                            if (const auto kb = itB->second.find(key); kb != itB->second.end())
                                have = kb->second;
                        if (have >= want)
                            continue;
                        ++n;
                        if (missing.size() < 600)
                            missing += " " + key.first->name + "/" + auditGeomName(key.first, key.second) + "(" + std::to_string(have) + "/" + std::to_string(want) + ")";
                    }
                    if (itB == b.drawn.end())
                        g_audCarGaps.fetch_add(1, std::memory_order_relaxed);
                    if (n == 0)
                        continue;
                    any = true;
                    g_audGaps.fetch_add(uint64_t(n), std::memory_order_relaxed);
                    // what the three frames did with the missing parts (any car) and this car's chassis: event index in its
                    // frame, chain number
                    std::set<std::pair<const Model *, int>> keys;
                    for (const auto &[key, cntA] : partsA)
                    {
                        const auto kc = itC->second.find(key);
                        int have = 0;
                        if (itB != b.drawn.end())
                            if (const auto kb = itB->second.find(key); kb != itB->second.end())
                                have = kb->second;
                        if (kc != itC->second.end() && have < std::min(cntA, kc->second))
                            keys.insert(key);
                    }
                    std::string evs;
                    bool waited = false;
                    const AuditFrame *fr[3] = {&a, &b, &c};
                    for (int f = 0; f < 3; ++f)
                    {
                        evs += f == 0 ? " | N-2:" : f == 1 ? " | N-1:" : " | N:";
                        int idx = 0;
                        for (const AuditEvt &e : fr[f]->ev)
                        {
                            ++idx;
                            const bool chassis = e.geom == e.model->chassisGeom && e.car == car;
                            if ((!keys.count({e.model, e.geom}) && !chassis) || evs.size() > 3000)
                                continue;
                            if (f == 1 && e.what == 'W')
                                waited = true;
                            char t[128];
                            std::snprintf(t, sizeof(t), " #%d c%u %c:%s/%s@%x%s%s", idx, e.chain, e.what, e.model->name.c_str(), auditGeomName(e.model, e.geom).c_str(), e.car,
                                          e.path && *e.path ? ":" : "", e.path ? e.path : "");
                            evs += t;
                        }
                    }
                    if (waited)
                        g_audWaitGaps.fetch_add(1, std::memory_order_relaxed);
                    char head[96];
                    std::snprintf(head, sizeof(head), "F%u car %x%s missing:", b.frame, car, itB == b.drawn.end() ? " (no draw at all)" : "");
                    std::lock_guard<std::mutex> lock(g_statMutex);
                    g_audLog.push_back(std::string(head) + missing + " ;; events:" + evs);
                    while (g_audLog.size() > 24)
                        g_audLog.pop_front();
                }
                if (any)
                    g_audGapFrames.fetch_add(1, std::memory_order_relaxed);
            }
            g_aud[0] = std::move(g_aud[1]);
            g_aud[1] = std::move(g_aud[2]);
            g_aud[2] = AuditFrame{};
            g_aud[2].frame = frame;
        }
        // one console atomic's PC parts; T places the PC vertex space in the console atomic's object space. `skinned`: per
        // mesh, this draw's own vertices (a ped), sent with the frame instead of the cached mesh
        // [sa] HDCARS5 paintmem: the body colours (primary / secondary tag scales) last seen for each vehicle (by its address and
        // model). A draw of that car whose console meshes brought no such tag (the paint mesh in another mark / chain, or not
        // identified) gets them from here instead of the plain light grey fallback (cream body with red doors in the user's F9).
        // SA_MODDRAW_PAINTMEM=0 / `moddraw paintmem off`: as before. Processing thread only.
        std::atomic<bool> g_paintMem{sa_env::defaultOn("SA_MODDRAW_PAINTMEM")};
        std::atomic<uint64_t> g_paintFilled{0}, g_paintMissing{0};
        // [sa] SECPAINT (see paintMemory): SA_MODDRAW_SECPAINT=0 / `moddraw secpaint off`: the primary, as before
        std::atomic<bool> g_secPaint{sa_env::defaultOn("SA_MODDRAW_SECPAINT")};
        std::atomic<uint64_t> g_secPainted{0};
        struct CarPaint
        {
            int model = -1;
            bool has[2] = {false, false};
            std::array<float, 4> col[2];
            uint32_t frame = 0;
        };
        std::unordered_map<uint32_t, CarPaint> g_carPaint;
        uint32_t gameFrame();
        void paintMemory(Pending &p, const vehfeat::Car &car)
        {
            static const uint32_t kTags[2] = {0x00FF3Cu, 0xAF00FFu};
            CarPaint &cp = g_carPaint[car.addr];
            if (cp.model != car.model)
                cp = CarPaint{}, cp.model = car.model;
            cp.frame = gameFrame();
            for (int i = 0; i < 2; ++i)
            {
                const auto it = p.colours.find(kTags[i]);
                if (it != p.colours.end())
                {
                    cp.has[i] = true;
                    cp.col[i] = it->second;
                }
                else if (p.geom == p.model->chassisGeom || cp.has[i])
                {
                    if (p.geom == p.model->chassisGeom && i == 0)
                        g_paintMissing.fetch_add(1, std::memory_order_relaxed);
                    if (cp.has[i] && g_paintMem.load(std::memory_order_relaxed))
                    {
                        p.colours.emplace(kTags[i], cp.col[i]);
                        g_paintFilled.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
            // [sa] SECPAINT: no console mesh of this car brought the secondary tag (the cheetah's console parts are one colour),
            // so a PC part painted in it (the Audi R8's rims) took the primary. The PC game paints it in the car's secondary colour:
            // that colour's carcols entry, scaled as the game scaled the primary (its tag value against its carcols entry)
            if (g_secPaint.load(std::memory_order_relaxed) && !p.colours.count(kTags[1]) && cp.has[0] && g_ram && car.addr &&
                car.addr + ::gtasa::addr::kVehColours + 2 <= PS2_RAM_SIZE)
            {
                const uint8_t pi = g_ram[car.addr + ::gtasa::addr::kVehColours], si = g_ram[car.addr + ::gtasa::addr::kVehColours + 1];
                namespace wi = ::gtasa::wideids;
                if (pi < wi::kCarColsCapacity && si < wi::kCarColsCapacity && wi::kCarCols + wi::kCarColsStride * wi::kCarColsCapacity <= PS2_RAM_SIZE)
                {
                    const uint8_t *pc = g_ram + wi::kCarCols + wi::kCarColsStride * pi, *sc = g_ram + wi::kCarCols + wi::kCarColsStride * si;
                    const float pSum = float(pc[0] + pc[1] + pc[2]) / 255.0f;
                    const float gSum = cp.col[0][0] + cp.col[0][1] + cp.col[0][2];
                    if (pSum > 0.05f && gSum > 0.0f)
                    {
                        const float k = gSum / pSum;
                        std::array<float, 4> c2 = {sc[0] / 255.0f * k, sc[1] / 255.0f * k, sc[2] / 255.0f * k, cp.col[0][3]};
                        p.colours.emplace(kTags[1], c2);
                        g_secPainted.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
            if (g_carPaint.size() > 512) // vehicles gone: the ones not drawn for a while
                for (auto it = g_carPaint.begin(); it != g_carPaint.end();)
                    it = cp.frame - it->second.frame > 600u ? g_carPaint.erase(it) : std::next(it);
        }

        // [sa] MUZZLE: a PC weapon's muzzle flash (its `gunflash` atomic) follows the game's flash. The game draws the
        // weapon's console `gunflash` part every frame and fades it with the material alpha it uploads (data 1019.w: 0 while
        // not firing, 128/255 at a shot, falling over ~15 frames); the PC material's own alpha (255) drew the flash all the
        // time. Now the PC flash takes the game's alpha and is not drawn at 0. A PC flash under a console part that is not
        // a flash (no game alpha to follow) is not drawn. SA_MODDRAW_MUZZLE=0 / `moddraw muzzle off`: as before.
        std::atomic<bool> g_muzzle{sa_env::defaultOn("SA_MODDRAW_MUZZLE")};
        bool isFlashName(const std::string &n)
        {
            return n.rfind("gunflash", 0) == 0 || n.rfind("muzzle", 0) == 0 || n == "flash";
        }
        std::atomic<uint64_t> g_muzzleHidden{0}, g_muzzleShown{0}; // PC flash meshes skipped / drawn
        struct Muzzle
        {
            bool active = false; // a weapon / held object with the switch on
            float alpha = -1.0f; // the game's alpha of this console part, 0..1 (-1: the console part is not a flash)
        };
        Muzzle muzzleOf(const Pending &p, const Model &m, const Registry &reg)
        {
            Muzzle z;
            if (!g_muzzle.load(std::memory_order_relaxed) || m.chassisGeom >= 0 || m.ped.active || m.world)
                return z;
            z.active = true;
            for (const auto &a : m.ps2.atomics)
                if (a.geometry == p.geom && isFlashName(m.ps2.frames[size_t(a.frame)].name))
                {
                    const uint8_t matA = p.slot >= 0 && size_t(p.slot) < reg.slots.size() ? reg.slots[size_t(p.slot)].matColor[3] : 255;
                    const float w = vq(p, 1019)[3] * 255.0f / float(matA ? matA : 255); // the console colour scale: 128/255 = full
                    z.alpha = std::clamp(w * 255.0f / 128.0f, 0.0f, 1.0f);
                    break;
                }
            return z;
        }
        // false: this PC mesh is a flash the game is not showing (skip it); else k = its alpha scale
        bool muzzleMesh(const Muzzle &z, const Model &m, int pcGeometry, float &k)
        {
            k = 1.0f;
            if (!z.active)
                return true;
            bool flash = false;
            for (const auto &a : m.pc.atomics)
                flash |= a.geometry == pcGeometry && isFlashName(m.pc.frames[size_t(a.frame)].name);
            if (!flash)
                return true;
            if (z.alpha < 1.0f / 128.0f)
            {
                g_muzzleHidden.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            g_muzzleShown.fetch_add(1, std::memory_order_relaxed);
            k = z.alpha;
            return true;
        }

        void drawAtomic(Pending &p, const Mat &T, const std::vector<std::vector<float>> *skinned = nullptr)
        {
            const std::shared_ptr<Registry> reg = std::move(p.reg);
            if (g_skipAtomic) // [sa] HDCARS4 multiwheel: placed() found a wheel the PC model has not
            {
                g_skipAtomic = false;
                return;
            }
            if (!reg || !p.model)
                return;
            Model &m = *p.model;
            const Muzzle muzzle = muzzleOf(p, m, *reg); // [sa] MUZZLE
            auditEvt(g_drawCar ? g_drawCar->addr : 0u, &m, p.geom, std::strcmp(g_path, "UNPLACED") == 0 ? 'U' : 'D'); // [sa] part audit
            if (g_drawCar && g_drawCar->model >= 400 && !m.world && !m.ped.active)
            {
                // [sa] car identity check: the part's model against the model of the vehicle (found by its matrix) it is drawn for
                const uint32_t ck = keyOfModelId(g_drawCar->model);
                if (ck)
                {
                    g_idChecked.fetch_add(1, std::memory_order_relaxed);
                    if (m.key.load(std::memory_order_relaxed) != ck && g_wrongModel.fetch_add(1, std::memory_order_relaxed) < 12)
                        std::fprintf(stderr, "[moddraw] wrong-model part: %s geom %d drawn for vehicle model %d (path %s)\n", m.name.c_str(), p.geom,
                                     int(g_drawCar->model), g_path);
                }
                paintMemory(p, *g_drawCar);
            }
            const std::shared_ptr<Loaded> ld = std::atomic_load(&m.loaded);
            if (!ld || size_t(p.geom) >= ld->meshes.size())
            {
                g_missingLoad.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            m.lastUse.store(nowMs(), std::memory_order_relaxed);
            const std::vector<DrawMesh> &meshes = ld->meshes[size_t(p.geom)];
            if (meshes.empty())
                return;
            GS *gs = ps2hle::gs();
            if (!gs)
                return;
            const PrimKeep primKeep(gs); // [sa] SA_MODDRAW_PRIMFIX
            // [sa] DOORSEE: the game's depth state as the part is drawn (ZBUF_1 write mask, TEST_1) for `moddraw trace`
            const uint64_t diagZbuf = gs->getContextZbuf(0), diagTest = gs->getContextTest(0);
            if (diagZbuf & (1ull << 32))
                g_partsNoZWrite.fetch_add(1, std::memory_order_relaxed);
            const uint64_t resets = gsHwHostMeshResets();
            if (resets != g_meshResetsSeen)
            {
                g_meshResetsSeen = resets;
                g_sentMeshes.clear();
            }
            m.lastProg.store(p.prog, std::memory_order_relaxed);
            if (m.world && isWorldProg(p.prog) && !skinned)
            {
                drawWorld(p, T, m, *ld, meshes, gs); // [sa] a map object / building
                return;
            }
            if (m.world)
            {
                g_worldOtherProg.fetch_add(1, std::memory_order_relaxed);
                m.otherDraws.fetch_add(1, std::memory_order_relaxed);
            }
            // [sa] DOORSEE: a vehicle part draws with depth writes on (SA_MODDRAW_ZWRITE); `moddraw nozw NAME` test state first
            const bool vehiclePart = m.chassisGeom >= 0 && !m.ped.active && !m.world;
            // [sa] CARLIT: lit as a car (the light, the env cap, CARSHINE, CARLIGHTS)
            const bool carLit = (m.chassisGeom >= 0 || (m.consoleCar && g_carLit.load(std::memory_order_relaxed))) && !m.ped.active && !m.world;
            bool noZTest = false;
            if (vehiclePart && g_noZDebug.load(std::memory_order_relaxed))
            {
                std::lock_guard<std::mutex> lock(g_noZMutex);
                for (const Part &pt : m.geoms[size_t(p.geom)].parts)
                    if (m.pc.frames[size_t(m.pc.atomics[size_t(pt.pcAtomic)].frame)].name == g_noZPart)
                        noZTest = true;
            }
            const ZwriteKeep zwriteKeep(gs, diagZbuf, noZTest, vehiclePart && g_zwrite.load(std::memory_order_relaxed), diagTest,
                                        vehiclePart && g_ztest.load(std::memory_order_relaxed)); // [sa] WHEELZ: depth test
            // window matrix (VU1 setup 0x00..0x138, as sa_hle_vehicles.cpp), rows by input component; composed with T
            const float *M0[4] = {vq(p, 1008), vq(p, 1009), vq(p, 1010), vq(p, 1011)};
            const float *clipZW = vq(p, 1014), *scale = vq(p, 1015), *offset = vq(p, 1016), *extraOff = vq(p, 1017);
            const float ox = offset[0] + extraOff[0], oy = offset[1] + extraOff[1], oz = offset[2];
            auto windowConstants = [&](const Mat &TT, float Mt[4][4], float kk[16]) { composeWindow(TT, M0, scale, ox, oy, oz, Mt, kk); };
            float Mt[4][4], k[16];
            windowConstants(T, Mt, k);
            const float *M[4] = {Mt[0], Mt[1], Mt[2], Mt[3]};
            // [sa] vehicle features: the car's state (lamps, steering wheel)
            const vehfeat::Car *car = skinned ? nullptr : g_drawCar;
            const bool redWhite = m.name == "ambulan" || m.name == "firetruk" || m.name == "firela";
            const bool lampsOn = !skinned && vehfeat::on(vehfeat::F_LIGHTS);
            float kSteer[16];
            bool steerReady = false;
            uint32_t mode;
            std::memcpy(&mode, vq(p, 1023), 4);
            const bool fog = (mode & 3u) != 0;
            // lights (VU1 0x03d0..0x04a8): directional into object space, ambient; as the vehicle program
            const float *d976 = vq(p, 976), *d977 = vq(p, 977), *d978 = vq(p, 978), *d1020 = vq(p, 1020);
            const bool vehMatLit = g_vehMatLit.load(std::memory_order_relaxed) && carLit && !skinned;
            const float matAmbK = vehMatLit ? 255.0f : d1020[0];
            const float matDiffK = vehMatLit ? 255.0f : d1020[2];
            const float s = d976[3];
            float ldir[4][3] = {}, lcol[4][3] = {}, amb[3] = {0, 0, 0};
            int nDir = 0;
            bool any = false;
            float xdir[8][3] = {}, xcol[8][3] = {}; // [sa] CARLIGHTS: every directional light of the list (up to 8)
            int nAll = 0;
            {
                uint32_t q = 980;
                for (int i = 0; i < 8 && q < 1000; ++i)
                {
                    uint32_t t;
                    std::memcpy(&t, p.vu + (q - kVuFrom) * 16 + 12, 4);
                    if (t == 1)
                    {
                        any = true;
                        const float *col = vq(p, q), *dr = vq(p, q + 1);
                        if (nAll < 8)
                        {
                            for (int c = 0; c < 3; ++c)
                            {
                                xdir[nAll][c] = -((d976[c] * s) * dr[0] + (d977[c] * s) * dr[1] + (d978[c] * s) * dr[2]);
                                xcol[nAll][c] = col[c] * matDiffK;
                            }
                            ++nAll;
                        }
                        q += 2;
                    }
                    else if (t == 2)
                    {
                        any = true;
                        const float *col = vq(p, q);
                        for (int c = 0; c < 3; ++c)
                            amb[c] += col[c] * matAmbK;
                        q += 1;
                    }
                    else if (t >= 128 && t <= 130)
                        q += (t == 128) ? 2 : 3; // point / spot lights: not on this path
                    else
                        break;
                }
            }
            {
                // [sa] CARLIGHTS: more than four: the four strongest in the shader, the others folded into the ambient (vehicle parts)
                const bool fold = nAll > 4 && carLit && !skinned && g_lightFold.load(std::memory_order_relaxed);
                int pick[8], np = 0;
                for (int l = 0; l < nAll; ++l)
                    pick[np++] = l;
                if (fold)
                    std::stable_sort(pick, pick + np, [&](int a, int b) {
                        return xcol[a][0] + xcol[a][1] + xcol[a][2] > xcol[b][0] + xcol[b][1] + xcol[b][2];
                    });
                for (int k2 = 0; k2 < np; ++k2)
                {
                    const int l = pick[k2];
                    if (nDir < 4)
                    {
                        for (int c = 0; c < 3; ++c)
                        {
                            ldir[nDir][c] = xdir[l][c];
                            lcol[nDir][c] = xcol[l][c];
                        }
                        ++nDir;
                    }
                    else if (fold)
                    {
                        for (int c = 0; c < 3; ++c)
                            amb[c] += 0.25f * xcol[l][c];
                        g_lightsFolded.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
            if (!any)
                amb[0] = amb[1] = amb[2] = 128.0f;
            if (carLit && !skinned)
            {
                if (g_ambFallback)
                {
                    if (amb[0] + amb[1] + amb[2] > 1.0f)
                        for (int c = 0; c < 3; ++c)
                            g_lastVehAmb[c] = amb[c];
                    else if (g_lastVehAmb[0] + g_lastVehAmb[1] + g_lastVehAmb[2] > 1.0f)
                        for (int c = 0; c < 3; ++c)
                            amb[c] = g_lastVehAmb[c];
                }
                const float lk = g_litK.load(std::memory_order_relaxed);
                if (g_lightLogLeft > 0)
                {
                    // [sa] `moddraw lightlog N`: the game's vehicle light of the next N PC vehicle draws (before the scale)
                    --g_lightLogLeft;
                    float peakD[3] = {0, 0, 0};
                    for (int l = 0; l < nDir; ++l)
                        for (int c = 0; c < 3; ++c)
                            peakD[c] += lcol[l][c];
                    char b[200];
                    std::snprintf(b, sizeof(b), "%s amb %.0f %.0f %.0f dir(%d) sum %.0f %.0f %.0f", m.name.c_str(), amb[0], amb[1], amb[2], nDir, peakD[0], peakD[1], peakD[2]);
                    g_lightLog.push_back(b);
                }
                if (lk != 1.0f)
                    for (int c = 0; c < 3; ++c)
                    {
                        amb[c] *= lk;
                        for (int l = 0; l < nDir; ++l)
                            lcol[l][c] *= lk;
                    }
                if (g_litKnee)
                {
                    // [sa] a bright scene (sunny afternoon, a white or pale paint): the scaled light passes full white (128) and
                    // the body clips to a flat near-white with no shading. Above a knee the total (ambient + the lights facing the
                    // surface) is compressed towards just under white, all channels by the same factor (the hue stays).
                    float tot = 0;
                    for (int c = 0; c < 3; ++c)
                    {
                        float t = amb[c];
                        for (int l = 0; l < nDir; ++l)
                            t += lcol[l][c];
                        tot = std::max(tot, t);
                    }
                    constexpr float kKnee = 90.0f, kMax = 122.0f;
                    if (tot > kKnee)
                    {
                        const float f = (kKnee + (kMax - kKnee) * (1.0f - std::exp(-(tot - kKnee) / (kMax - kKnee)))) / tot;
                        for (int c = 0; c < 3; ++c)
                        {
                            amb[c] *= f;
                            for (int l = 0; l < nDir; ++l)
                                lcol[l][c] *= f;
                        }
                        g_kneeDraws.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
            // the light directions into the PC vertex space (n_console = T n_pc: l_pc = T^T l_console)
            for (int l = 0; l < nDir; ++l)
            {
                const float *o = ldir[l];
                float n[3] = {T.right[0] * o[0] + T.right[1] * o[1] + T.right[2] * o[2], T.up[0] * o[0] + T.up[1] * o[1] + T.up[2] * o[2],
                              T.at[0] * o[0] + T.at[1] * o[1] + T.at[2] * o[2]};
                const float len0 = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]), len1 = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                for (int c = 0; c < 3; ++c)
                    ldir[l][c] = len1 > 1e-12f ? n[c] * len0 / len1 : 0.0f;
            }
            // [sa] PCLOOK: the PC look's sun - the strongest directional light (direction to it, PC vertex space, unit length)
            const bool pcLook = carLit && !skinned && g_carLook.load(std::memory_order_relaxed) == 1 && g_env.load(std::memory_order_relaxed);
            float sunDir[3] = {0, 0, 0}, sunCol[3] = {0, 0, 0}, eye[3] = {0, 0, 0};
            bool sunOk = false, eyeOk = false;
            if (pcLook)
            {
                int sl = -1;
                float best = 0.0f;
                for (int l = 0; l < nDir; ++l)
                    if (lcol[l][0] + lcol[l][1] + lcol[l][2] > best)
                        best = lcol[l][0] + lcol[l][1] + lcol[l][2], sl = l;
                if (sl >= 0)
                {
                    const float len = std::sqrt(ldir[sl][0] * ldir[sl][0] + ldir[sl][1] * ldir[sl][1] + ldir[sl][2] * ldir[sl][2]);
                    for (int c = 0; c < 3; ++c)
                    {
                        sunDir[c] = len > 1e-9f ? ldir[sl][c] / len : 0.0f;
                        sunCol[c] = lcol[sl][c];
                    }
                    sunOk = len > 1e-9f && best > 3.0f;
                }
                g_pcParts.fetch_add(1, std::memory_order_relaxed);
            }
            const uint32_t stateQ = p.prog == 1 ? 963u : 973u;
            // (the ped program and [sa] the cutscene object program have no state packet of their own: their GS state came
            // before, over PATH2)
            // ([sa] nor a world object drawn by a program not known here: its layout has no state packet at 963 / 973)
            if (!m.ped.active && p.prog != kProgPs2AllLit && !(m.world && p.prog == 0))
                sendState(p, stateQ);
            float sc = g_scale.load(std::memory_order_relaxed);
            if (sc <= 0.0f)
                sc = 1.0f;
            const bool envOn = g_env.load(std::memory_order_relaxed);
            const float envK = g_envStrength.load(std::memory_order_relaxed);
            std::vector<const DrawMesh *> envMeshes;
            auto baseConstants = [&](float *kk, const float *win = nullptr) {
                core::vu1win::windowTex(kk, win ? win : k); // texture matrix: (u, v, 1)
                if (fog)
                {
                    kk[28] = 1.0f;
                    kk[29] = -clipZW[3] * clipZW[2];
                    kk[30] = clipZW[2];
                }
                kk[32 + 12 + 3] = 1.0f; // clip-test rows: none (C = (0, 0, 0, 1))
            };
            const bool lodOn = g_lod.load(std::memory_order_relaxed) && !skinned && !m.world && !m.ped.active && m.chassisGeom >= 0;
            const float lodK = g_lodK.load(std::memory_order_relaxed), lodNear = g_lodNear.load(std::memory_order_relaxed);
            // the environment-map pass (the console's car paint shine, PC MatFX env map): the meshes again, additive, with
            // a sphere map from the normal in camera space (the window matrix' x / y columns are the camera's right / down)
            const bool envObj = g_envObj && !carLit && !m.ped.active && !skinned;
            const auto envTex = ld->shared ? ld->shared->map.find("vehicleenvmap128") : std::unordered_map<std::string, TexRef>::const_iterator{};
            const bool envReady = ld->shared && envTex != ld->shared->map.end();
            float envRight[3] = {M[0][0], M[1][0], M[2][0]}, envDown[3] = {M[0][1], M[1][1], M[2][1]};
            normalize3(envRight);
            normalize3(envDown);
            // [sa] CARSHINE: the console car's passes for this part (CVCarPipe only: its flags at data 969.w)
            const bool shineOn = carLit && !skinned && p.prog == 1 && g_carFix && g_carShine.load(std::memory_order_relaxed) && !pcLook;
            // [sa] PCLOOK: the eye (Fresnel, highlight) and whether the console state 960 holds the game's env texture for this part
            if (pcLook)
                eyeOk = eyeOf(Mt, eye);
            bool pcGameTex = false;
            if (pcLook && p.prog == 1 && g_pcGameTex.load(std::memory_order_relaxed))
            {
                uint32_t raw;
                std::memcpy(&raw, p.vu + (969 - kVuFrom) * 16 + 12, 4);
                const int f = hlevehicles::ce54PassFlags(raw);
                pcGameTex = hlevehicles::ce54EnvA(f) || hlevehicles::ce54EnvC(f);
            }
            int shineFlags = -1;
            if (shineOn)
            {
                uint32_t raw;
                std::memcpy(&raw, p.vu + (969 - kVuFrom) * 16 + 12, 4);
                shineFlags = hlevehicles::ce54PassFlags(raw);
            }
            const bool conEnvA = shineOn && hlevehicles::ce54EnvA(shineFlags), conEnvC = shineOn && hlevehicles::ce54EnvC(shineFlags);
            const bool conEnv = (conEnvA || conEnvC) && envOn && 192.0f * vq(p, 973)[3] * vq(p, 974)[3] >= kShineMin;
            const bool conSpec = shineOn && hlevehicles::ce54Spec(shineFlags) && envOn && Mt[3][3] < g_specFar.load(std::memory_order_relaxed) &&
                                 96.0f * vq(p, 973)[3] * vq(p, 968)[3] >= kShineMin;
            if (conEnv || conSpec)
                g_shineParts.fetch_add(1, std::memory_order_relaxed);
            // the console maps the console model's normal; the PC normal turned into it: n_console = T n_pc (T's scale taken out)
            float tcol[3][3];
            {
                const float *cols[3] = {T.right, T.up, T.at};
                float tl = std::sqrt(T.right[0] * T.right[0] + T.right[1] * T.right[1] + T.right[2] * T.right[2]);
                if (!(tl > 1e-6f))
                    tl = 1.0f;
                for (int c = 0; c < 3; ++c)
                    for (int i = 0; i < 3; ++i)
                        tcol[c][i] = cols[c][i] / tl;
            }
            // the GIF tag's PRIM of a console pass (data 967), as a strip (the PC meshes are strips)
            auto passPrim = [&]() {
                uint32_t d967[4];
                std::memcpy(d967, p.vu + (967 - kVuFrom) * 16, 16);
                const uint64_t pr = (((uint64_t)d967[0] | ((uint64_t)d967[1] << 32)) >> 47) & 0x7FFu;
                return (pr & ~7ull) | 4ull;
            };
            // pass A / C: the game's env texture (state 960) at the console's coordinates and strength. `k` scales the strength
            // (the PC material's coefficient: 0.5 and more = the console's)
            auto submitConEnv = [&](const DrawMesh *dm, float wk) {
                const float *d972 = vq(p, 972), *d973 = vq(p, 973), *d974 = vq(p, 974), *d975 = vq(p, 975);
                GSNativeDraw d;
                d.kind = GSNativeDraw::VcsLit;
                d.vertexStride = 48;
                d.vertexCount = dm->count;
                d.drawCount = dm->count;
                d.meshKey = dm->key;
                d.vertices = g_sentMeshes.count(dm->key) ? nullptr : dm->verts.data();
                d.hostTexture = 0; // the console's texture, bound by the state packet
                float *kk = d.constants;
                baseConstants(kk);
                kk[16] = kk[21] = 0.0f; // (u, v) unused: the normal makes the coordinates
                // u = (ur - d975.x) * -d975.z, v = (vr - d975.y) * -d975.w (pass C: v = (vr - d975.y) * d975.y * -d975.w, without
                // the console vertex's second uv pair, which a PC model does not have)
                const float vk = conEnvC ? d975[1] : 1.0f;
                kk[24] = d975[0] * d975[2];
                kk[25] = d975[1] * vk * d975[3];
                for (int c = 0; c < 3; ++c)
                {
                    const float ur = d972[0] * tcol[c][0] + d973[0] * tcol[c][1] + d974[0] * tcol[c][2];
                    const float vr = d972[1] * tcol[c][0] + d973[1] * tcol[c][1] + d974[1] * tcol[c][2];
                    kk[88 + c * 4 + 0] = -d975[2] * ur;
                    kk[88 + c * 4 + 1] = -d975[3] * vk * vr;
                }
                const float eb = std::fmin(192.0f * d973[3] * d974[3], 255.0f) * wk;
                for (int c = 0; c < 3; ++c)
                {
                    kk[76 + c] = eb;
                    kk[80 + c] = 255.0f;
                }
                kk[83] = 255.0f;
                kk[84] = 0.0f; // the console pass' alpha: FTOI0(0.33)
                d.constantCount = 100;
                if (gs->submitNative(passPrim(), d))
                {
                    if (d.vertices)
                        g_sentMeshes.insert(dm->key);
                    g_shineEnvDraws.fetch_add(1, std::memory_order_relaxed);
                }
            };
            // pass B: the sun's highlight (state 957: the game's highlight texture) - per vertex a lookup from the light direction
            // data 971 and the normal turned by data 968..970, lit only where the console lights it (the sign of 0x35a8's MSUBz);
            // made on the CPU (transient), as the console's coordinates are not linear in the normal
            auto submitConSpec = [&](const DrawMesh *dm, float wk, float alpha) {
                const float *d968 = vq(p, 968), *d969f = vq(p, 969), *d970 = vq(p, 970), *d971 = vq(p, 971), *d973 = vq(p, 973);
                static thread_local std::vector<float> tv;
                tv.assign(size_t(dm->count) * 12, 0.0f);
                for (uint32_t i = 0; i < dm->count; ++i)
                {
                    const float *v = &dm->verts[size_t(i) * 12];
                    float *o = &tv[size_t(i) * 12];
                    float nc[3];
                    for (int j = 0; j < 3; ++j)
                        nc[j] = tcol[0][j] * v[6] + tcol[1][j] * v[7] + tcol[2][j] * v[8];
                    const float nwx = d968[0] * nc[0] + d969f[0] * nc[1] + d970[0] * nc[2];
                    const float nwy = d968[1] * nc[0] + d969f[1] * nc[1] + d970[1] * nc[2];
                    const float nwz = d968[2] * nc[0] + d969f[2] * nc[1] + d970[2] * nc[2];
                    const float dot = nwx * d971[0] + nwy * d971[1] + nwz * d971[2];
                    o[0] = v[0]; o[1] = v[1]; o[2] = v[2];
                    o[3] = (d971[0] + 1.0f) * 0.5f - nwx * dot;
                    o[4] = (d971[1] + 1.0f) * 0.5f - nwy * dot;
                    o[5] = 1.0f;
                    // lit: (d971.z / 2 - nw.z dot) / |w| < 0; the "normal" (1, 0, 0) against light 0 below gives the colour, (0, 0, 0) none
                    o[6] = (d971[2] * 0.5f - nwz * dot) < 0.0f ? 1.0f : 0.0f;
                }
                GSNativeDraw d;
                d.kind = GSNativeDraw::VcsLit;
                d.vertexStride = 48;
                d.vertexCount = dm->count;
                d.drawCount = dm->count;
                d.transient = true;
                d.meshKey = 0;
                d.vertices = tv.data();
                d.hostTexture = 0;
                float *kk = d.constants;
                baseConstants(kk);
                kk[48 + 0] = 1.0f; // light 0: along x
                const float sc = std::fmin(96.0f * d973[3] * d968[3], 255.0f) * wk;
                for (int c = 0; c < 3; ++c)
                {
                    kk[60 + c] = sc;
                    kk[80 + c] = 255.0f;
                }
                kk[83] = 255.0f;
                kk[84] = alpha;
                d.constantCount = 88;
                if (gs->submitNative(passPrim(), d))
                {
                    g_shineSpecDraws.fetch_add(1, std::memory_order_relaxed);
                    g_shineSpecVerts.fetch_add(dm->count, std::memory_order_relaxed);
                }
            };
            struct ShineMesh
            {
                const DrawMesh *dm;
                float k, alpha;
            };
            std::vector<ShineMesh> conEnvMeshes, conSpecMeshes;
            // one mesh's env pass (the caller sets ALPHA_1). byDestAlpha ([sa] DOORS): its strength in the colour (the blend
            // takes the frame's alpha); else in the alpha (Cs * As + Cd)
            auto submitEnv = [&](const DrawMesh *dm, bool byDestAlpha) {
                const Material &mat = m.pc.geometries[size_t(dm->geometry)].materials[dm->material];
                GSNativeDraw d;
                d.kind = GSNativeDraw::VcsLit;
                d.vertexStride = 48;
                d.vertexCount = dm->count;
                d.drawCount = dm->count;
                d.meshKey = dm->key;
                d.vertices = g_sentMeshes.count(dm->key) ? nullptr : dm->verts.data();
                d.hostTexture = envTex->second.key;
                bool ownEnvTex = false;
                if (envObj && !mat.envTexture.empty())
                    if (auto own = ld->envTextures.find(mat.envTexture); own != ld->envTextures.end())
                    {
                        d.hostTexture = own->second.key;
                        ownEnvTex = true;
                    }
                float *kk = d.constants;
                baseConstants(kk);
                kk[16] = kk[21] = 0.0f; // (u, v) unused: the normal makes the coordinates
                kk[24] = 0.5f; kk[25] = 0.5f;
                for (int c = 0; c < 3; ++c)
                {
                    kk[88 + c * 4 + 0] = 0.5f * envRight[c];
                    kk[88 + c * 4 + 1] = 0.5f * envDown[c];
                }
                kk[28] = 0.0f; // no fog on light added
                kk[83] = 255.0f;
                // [sa] HD packs give every shiny material the coefficient 1.0 (the PC game's own cars 0.1 - 0.4), and the
                // pass is unlit: capped, and dimmed with the scene's ambient light (night cars no longer glow pale)
                // ([sa] not for a weapon / object model with its own env texture: its coefficient as given, unlit;
                // when falling back to shared vehicleenvmap128, keep the car cap so a cyan sky map doesn't tint held weapons)
                const bool fullEnvObj = envObj && ownEnvTex;
                const bool capped = g_carFix && !fullEnvObj;
                const float coef = capped ? std::fmin(mat.envCoef, 0.35f) : std::fmin(mat.envCoef, 1.0f);
                const float lightK = capped ? std::clamp((amb[0] + amb[1] + amb[2]) / (3.0f * 40.0f), 0.25f, 1.0f) : 1.0f;
                // ([sa] a weapon / object: the PC game's full coefficient; `moddraw env` scales it relative to the car default 0.15)
                const float strength = fullEnvObj ? std::fmin(envK * 1.5f, 0.35f) : envK;
                const float w = std::fmin(coef * strength * lightK, 1.0f);
                for (int c = 0; c < 3; ++c)
                {
                    kk[76 + c] = byDestAlpha ? 128.0f * w : 128.0f;
                    kk[80 + c] = 255.0f;
                }
                kk[84] = byDestAlpha ? 128.0f : 128.0f * w;
                d.constantCount = 100;
                const uint64_t prim = 4u | (1u << 3) | (g_envTmeFix.load(std::memory_order_relaxed) ? 0u : (1u << 4)) | (1u << 6); // TRISTRIP IIP [TME] ABE
                if (gs->submitNative(prim, d))
                {
                    if (d.vertices)
                        g_sentMeshes.insert(dm->key);
                    g_envDraws.fetch_add(1, std::memory_order_relaxed);
                }
            };
            // [sa] PCLOOK: one mesh's PC-look pass (mode 1 env, 2 sun highlight), additive (the caller sets ALPHA_1 to Cs * FIX + Cd);
            // the cached mesh again, the shader does the rest per vertex
            if (pcLook && !eyeOk)
            {
                float away[3] = {M[0][3], M[1][3], M[2][3]};
                normalize3(away);
                for (int c = 0; c < 3; ++c)
                    eye[c] = -away[c] * 1.0e4f;
            }
            float farEye[3] = {eye[0], eye[1], eye[2]}; // [sa] SPECFAR: the highlight's eye
            if (pcLook && eyeOk && g_specFarEye.load(std::memory_order_relaxed))
            {
                float fwd[3] = {M[0][3], M[1][3], M[2][3]}; // the way w grows: the camera's axis in the mesh's space
                normalize3(fwd);
                for (int c = 0; c < 3; ++c)
                    farEye[c] = eye[c] - fwd[c] * 1.0e4f;
            }
            float ambMax = std::max(amb[0], std::max(amb[1], amb[2])), sunMax = std::max(sunCol[0], std::max(sunCol[1], sunCol[2]));
            const float pcLightK = std::clamp((ambMax + 0.5f * sunMax) / 120.0f, 0.15f, 1.0f); // night: less env light
            auto submitPcPass = [&](const DrawMesh *dm, int mode, float strength, bool gameTex) {
                GSNativeDraw d;
                d.kind = GSNativeDraw::VcsLit;
                d.vertexStride = 48;
                d.vertexCount = dm->count;
                d.drawCount = dm->count;
                d.meshKey = dm->key;
                d.vertices = g_sentMeshes.count(dm->key) ? nullptr : dm->verts.data();
                d.hostTexture = mode == 1 && !gameTex ? envTex->second.key : 0;
                float *kk = d.constants;
                baseConstants(kk);
                if (mode == 1)
                {
                    kk[16] = kk[21] = 0.0f; // (u, v) unused: the camera-space normal makes the coordinates (a sphere map)
                    kk[24] = 0.5f;
                    kk[25] = 0.5f;
                    for (int c = 0; c < 3; ++c)
                    {
                        kk[88 + c * 4 + 0] = 0.5f * envRight[c];
                        kk[88 + c * 4 + 1] = 0.5f * envDown[c];
                    }
                    const float e = std::fmin(128.0f * strength * g_pcEnvK.load(std::memory_order_relaxed) * pcLightK, 255.0f);
                    for (int c = 0; c < 3; ++c)
                        kk[76 + c] = e;
                }
                for (int c = 0; c < 3; ++c)
                {
                    kk[80 + c] = 255.0f;
                    kk[104 + c] = mode == 2 ? farEye[c] : eye[c];
                    kk[108 + c] = mode == 2 ? std::fmin(sunCol[c] * strength * g_pcSpecK.load(std::memory_order_relaxed), 255.0f) : 0.0f;
                    kk[112 + c] = sunDir[c];
                }
                kk[83] = 255.0f;
                kk[84] = 128.0f;
                kk[100] = float(mode);
                kk[101] = g_pcFresBase.load(std::memory_order_relaxed);
                kk[102] = g_pcFresK.load(std::memory_order_relaxed);
                kk[103] = std::max(1.0f, g_pcSpecPow.load(std::memory_order_relaxed));
                d.constantCount = 116;
                // TRISTRIP IIP ABE; TME for the game's texture (its state packet set TEX0); a host texture is bound without it
                const uint64_t prim = 4u | (1u << 3) | (gameTex ? (1u << 4) : 0u) | (1u << 6);
                if (gs->submitNative(prim, d))
                {
                    if (d.vertices)
                        g_sentMeshes.insert(dm->key);
                    (mode == 1 ? g_pcEnvDraws : g_pcSpecDraws).fetch_add(1, std::memory_order_relaxed);
                    if (gameTex)
                        g_pcGameTexDraws.fetch_add(1, std::memory_order_relaxed);
                }
            };
            std::vector<ShineMesh> pcEnvMeshes, pcSpecMeshes;
            for (size_t mi = 0; mi < meshes.size(); ++mi)
            {
                const DrawMesh &dm = meshes[mi];
                if (skinned && (mi >= skinned->size() || (*skinned)[mi].size() != size_t(dm.count) * 12))
                    continue;
                if (lodOn && dm.lamp.lamp == LAMP_NONE && !dm.steer)
                {
                    // depth of the mesh centre (the w of the window matrix, in metres): small and far = not drawn
                    const float w = Mt[0][3] * dm.center[0] + Mt[1][3] * dm.center[1] + Mt[2][3] * dm.center[2] + Mt[3][3];
                    g_lodSeen.fetch_add(1, std::memory_order_relaxed);
                    if (w > lodNear && dm.radius < lodK * w)
                    {
                        g_lodSkipped.fetch_add(1, std::memory_order_relaxed);
                        continue;
                    }
                }
                const Material &mat = m.pc.geometries[size_t(dm.geometry)].materials[dm.material];
                float muzzleK = 1.0f; // [sa] MUZZLE
                if (!muzzleMesh(muzzle, m, dm.geometry, muzzleK))
                    continue;
                // the material's colour scale: a colour tag takes what the game gave the console material of that tag
                float mc[4];
                const uint32_t rgb = rgbOf(mat.color);
                auto tc = isTag(rgb) ? p.colours.find(rgb) : p.colours.end();
                // a body colour tag the console part does not have (a PC car with two-tone paint over a one-colour console
                // car): the primary colour, as the console part shows it
                // ([sa] only the secondary tag: the tertiary / quaternary ones of PC tyres and window glass are not paint)
                const bool paint34 = g_carFix && (rgb == 0xFFFF00u || rgb == 0xFF00FFu);
                if (tc == p.colours.end() && isTag(rgb) && !isLightTag(rgb) && !paint34)
                    tc = p.colours.find(0x00FF3Cu);
                if (p.pedScale[0] >= 0.0f)
                {
                    for (int c = 0; c < 4; ++c)
                        mc[c] = p.pedScale[c == 3 ? 3 : 0] * mat.color[c] / 255.0f;
                }
                else if (tc != p.colours.end())
                {
                    for (int c = 0; c < 3; ++c)
                        mc[c] = tc->second[size_t(c)];
                    mc[3] = sc * mat.color[3] / 255.0f;
                }
                else
                {
                    uint8_t col[4];
                    std::memcpy(col, mat.color, 4);
                    if (isTag(rgb)) // a tag the console model does not have: plain light grey / dark lights
                        col[0] = col[1] = col[2] = isLightTag(rgb) ? 40 : (paint34 ? 255 : 200);
                    else if (lampsOn) // [sa] vehicle features: an extra lamp tag's plain lens colour
                        lampOffTint(dm.lamp, redWhite, col);
                    for (int c = 0; c < 4; ++c)
                        mc[c] = sc * col[c] / 255.0f;
                }
                const TexRef *tex = nullptr;
                if (!mat.texture.empty())
                    if (auto it = ld->textures.find(mat.texture); it != ld->textures.end())
                        tex = &it->second;
                // [sa] paintjobs: the car's "remap" texture is its PC paintjob dictionary's when the car has that paintjob
                if (car && !ld->paint.empty() && !mat.texture.empty())
                    if (const TexRef *pt = paintTexture(*ld, car->paintjob, mat.texture))
                        tex = pt;
                // [sa] PLATETEX: the plate the game wrote for this car
                TexRef plateRef;
                if (car && !skinned && mat.texture == "carplate" && g_plateTex.load(std::memory_order_relaxed))
                    if (bool pa = false; (plateRef.key = plateTexture(car->addr, car->model, pa)) != 0)
                    {
                        plateRef.alpha = pa;
                        tex = &plateRef;
                        g_plateDraws.fetch_add(1, std::memory_order_relaxed);
                    }
                // [sa] vehicle features: a lit lamp (emissive: its colour whatever the lighting; the "lights on" texture)
                float lampCol[3];
                const bool lit = dm.lamp.lamp != LAMP_NONE && !skinned && lampLit(dm.lamp, car, *ld, redWhite, false, lampCol);
                if (lit && !mat.texture.empty())
                {
                    std::string on = mat.texture;
                    const size_t at = on.find("lights");
                    on = at != std::string::npos ? on.substr(0, at + 6) + "on" + on.substr(at + 6) : on + "on";
                    if (auto it = ld->own ? ld->own->map.find(on) : ld->textures.end(); ld->own && it != ld->own->map.end())
                        tex = &it->second;
                    else if (auto is = ld->shared ? ld->shared->map.find(on) : ld->textures.end(); ld->shared && is != ld->shared->map.end())
                        tex = &is->second;
                }
                // [sa] vehicle features: the steering wheel turned with the front wheels (+ steer = left: counter-clockwise
                // seen from the seat, about the column axis that points forward)
                const float *win = nullptr;
                if (dm.steer && car && !skinned && vehfeat::on(vehfeat::F_STEER))
                {
                    if (!steerReady)
                    {
                        float Ms[4][4];
                        const Mat X = rotationAbout(dm.pivot, dm.axis, -car->steer * dm.steerFactor);
                        windowConstants(mul(T, X), Ms, kSteer);
                        steerReady = true;
                        g_steerDraws.fetch_add(1, std::memory_order_relaxed);
                    }
                    win = kSteer;
                }
                GSNativeDraw d;
                d.kind = GSNativeDraw::VcsLit;
                d.vertexStride = 48;
                d.vertexCount = dm.count;
                d.drawCount = dm.count;
                d.meshKey = dm.key;
                d.transient = false;
                d.vertices = g_sentMeshes.count(dm.key) ? nullptr : dm.verts.data();
                if (skinned)
                {
                    d.transient = true;
                    d.meshKey = 0;
                    d.vertices = (*skinned)[mi].data();
                }
                d.hostTexture = tex ? tex->key : 0;
                float *kk = d.constants;
                baseConstants(kk, win);
                uvAnimConstants(m.pc, mat, kk); // [sa] UVANIM
                for (int l = 0; l < 4; ++l)
                    for (int c = 0; c < 3; ++c)
                        kk[48 + c * 4 + l] = l < nDir && !lit ? ldir[l][c] : 0.0f;
                for (int l = 0; l < 4; ++l)
                    for (int c = 0; c < 3; ++c)
                        kk[60 + l * 4 + c] = l < nDir && !lit ? lcol[l][c] * mc[c] : 0.0f;
                for (int c = 0; c < 3; ++c)
                {
                    kk[76 + c] = lit ? lampCol[c] : amb[c] * mc[c];
                    kk[80 + c] = lit ? 255.0f : 255.0f * mc[c];
                }
                if (lit)
                    g_lampDraws.fetch_add(1, std::memory_order_relaxed);
                kk[83] = 255.0f;
                kk[84] = std::fmin(255.0f * mc[3] * muzzleK, 255.0f);
                d.constantCount = 88;
                static const bool watch = sa_env::isSet("SA_FRAMEWATCH"); // gs_framewatch.h: which chain / frame a draw came from
                if (watch)
                {
                    kk[120] = float(g_chainSerial % 1000000u);
                    kk[121] = float(g_procFrame % 1000000u);
                    kk[122] = float(g_dispSerial % 1000000u);
                    kk[123] = float(g_path[0] + 256 * (g_path[0] ? g_path[1] : 0));
                    d.constantCount = 124;
                }
                const bool blend = (tex && tex->alpha) || mat.color[3] < 255 || muzzleK < 1.0f;
                const uint64_t prim = 4u | (1u << 3) | (fog ? (1u << 5) : 0u) | (blend ? (1u << 6) : 0u); // TRISTRIP IIP FGE ABE
                if (gs->submitNative(prim, d))
                {
                    if (d.vertices && !skinned)
                        g_sentMeshes.insert(dm.key);
                    g_meshDraws.fetch_add(1, std::memory_order_relaxed);
                    // [sa] CARSHINE: the console's highlight on a shiny PC material (SA's specular plugin, or a MatFX env map)
                    if (conSpec && !isLightTag(rgb) && !win && !lit && (mat.specLevel > 0.0f || (mat.specLevel < 0.0f && mat.envMap)))
                        conSpecMeshes.push_back({&dm, mat.specLevel < 0.0f ? 1.0f : std::fmin(mat.specLevel, 1.0f), kk[84]});
                    // [sa] PASSALPHA: the PC game lights a see-through material (glass, a lamp's clear cover) in the same blended
                    // draw, so its highlight and reflection show at the material's alpha; the extra passes here are added at full
                    // weight (a white cover over the Audi R8's lit brake lamp, a white patch on its rear window). Now weighted by
                    // the material's alpha. SA_MODDRAW_PASSALPHA=0 / `moddraw passalpha off`: full weight, as before
                    const float passAlpha = g_passAlpha.load(std::memory_order_relaxed) ? mat.color[3] / 255.0f : 1.0f;
                    // [sa] PCLOOK: the sun's highlight on a material with the specular plugin (level, at most 1) or an env map (0.5)
                    if (pcLook && sunOk && !isLightTag(rgb) && !win && !lit)
                    {
                        const float sl = mat.specLevel >= 0.0f ? std::fmin(mat.specLevel, 1.0f) : (mat.envMap ? 0.5f : 0.0f);
                        if (sl > 0.0f)
                            pcSpecMeshes.push_back({&dm, sl * passAlpha, 0.0f});
                    }
                    if (envOn && !skinned && mat.envMap && mat.envCoef > 0.0f && !isLightTag(rgb) && !win && !lit)
                    {
                        if (pcLook && !(tex && tex->alpha)) // [sa] PCLOOK: the env map at the material's coefficient
                        {
                            const float reflK = mat.reflIntensity >= 0.0f ? std::fmin(2.0f * mat.reflIntensity, 1.0f) : 1.0f;
                            // [sa] ENVOWN: the pass draws the game's env texture, but the PC game reflects the material's own env
                            // texture: one darker than the PC's vehicleenvmap128 (the Audi R8's near black "reflect" on its glass)
                            // weakens the pass by its brightness (glass grey and see-through before, near black on PC).
                            // SA_MODDRAW_ENVOWN=0 / `moddraw envown off`: the full pass, as before
                            float ownK = 1.0f;
                            if (g_envOwn.load(std::memory_order_relaxed) && !mat.envTexture.empty())
                            {
                                const TexRef *et = nullptr;
                                if (auto o = ld->own ? ld->own->map.find(mat.envTexture) : ld->textures.end(); ld->own && o != ld->own->map.end())
                                    et = &o->second;
                                else if (auto sh = ld->shared ? ld->shared->map.find(mat.envTexture) : ld->textures.end(); ld->shared && sh != ld->shared->map.end())
                                    et = &sh->second;
                                if (et && et->lum >= 0.0f)
                                    ownK = std::clamp(et->lum / kEnvRefLum, 0.0f, 1.0f);
                            }
                            pcEnvMeshes.push_back({&dm, std::fmin(mat.envCoef, 1.0f) * reflK * ownK * passAlpha, 0.0f});
                        }
                        else if (conEnv && !(tex && tex->alpha)) // [sa] CARSHINE: the console's env pass
                            conEnvMeshes.push_back({&dm, std::fmin(mat.envCoef * 2.0f, 1.0f), 0.0f});
                        else if (envReady && tex && tex->alpha && g_envDecal.load(std::memory_order_relaxed))
                        {
                            // [sa] DOORS: now, while the frame holds this mesh's alpha
                            const uint64_t alphaWas = gs->getContextAlpha(0);
                            gs->keepContext1(); // [sa] SA_MODDRAW_REGFIX
                            sendReg(0x42, kAlphaAddByDest); // ALPHA_1: Cs * Ad + Cd
                            submitEnv(&dm, true);
                            gs->restoreContext1(alphaWas, 0, GS::kRestoreAlpha, g_regFix.load(std::memory_order_relaxed));
                            g_envDecalDraws.fetch_add(1, std::memory_order_relaxed);
                        }
                        else
                            envMeshes.push_back(&dm);
                    }
                }
            }
            if (!envMeshes.empty() && envReady)
            {
                const uint64_t alphaWas = gs->getContextAlpha(0);
                gs->keepContext1(); // [sa] SA_MODDRAW_REGFIX
                sendReg(0x42, 0x0ull | (2ull << 2) | (0ull << 4) | (1ull << 6)); // ALPHA_1: Cs * As + Cd
                for (const DrawMesh *dm : envMeshes)
                    submitEnv(dm, false);
                gs->restoreContext1(alphaWas, 0, GS::kRestoreAlpha, g_regFix.load(std::memory_order_relaxed)); // the game's blend again (the console state packet does not set it)
            }
            // [sa] PCLOOK: the env passes (after the game's env texture state, or on the drawer's sky gradient), then the highlights;
            // both added at full weight (Cs * FIX + Cd, FIX 128), the game's blend put back after them
            if ((!pcEnvMeshes.empty() && (pcGameTex || envReady)) || !pcSpecMeshes.empty())
            {
                const uint64_t alphaWas = gs->getContextAlpha(0);
                gs->keepContext1(); // [sa] SA_MODDRAW_REGFIX
                constexpr uint64_t kAlphaAddFix = 0x0ull | (2ull << 2) | (2ull << 4) | (1ull << 6) | (128ull << 32); // ALPHA_1: Cs * FIX + Cd
                if (!pcEnvMeshes.empty() && (pcGameTex || envReady))
                {
                    if (pcGameTex)
                        sendState(p, 960);
                    sendReg(0x42, kAlphaAddFix);
                    for (const ShineMesh &sm : pcEnvMeshes)
                        submitPcPass(sm.dm, 1, sm.k, pcGameTex);
                }
                if (!pcSpecMeshes.empty())
                {
                    sendReg(0x42, kAlphaAddFix);
                    for (const ShineMesh &sm : pcSpecMeshes)
                        submitPcPass(sm.dm, 2, sm.k, false);
                }
                gs->restoreContext1(alphaWas, 0, GS::kRestoreAlpha, g_regFix.load(std::memory_order_relaxed));
            }
            // [sa] CARSHINE: the console's passes, each after its own state packet (texture, blend) as the native car path sends them;
            // the game's blend put back after them (PrimKeep puts back PRIM and the texture bind)
            if (!conEnvMeshes.empty() || !conSpecMeshes.empty())
            {
                const uint64_t alphaWas = gs->getContextAlpha(0);
                gs->keepContext1(); // [sa] SA_MODDRAW_REGFIX
                if (!conEnvMeshes.empty())
                {
                    sendState(p, 960);
                    for (const ShineMesh &sm : conEnvMeshes)
                        submitConEnv(sm.dm, sm.k);
                }
                if (!conSpecMeshes.empty())
                {
                    sendState(p, 957);
                    for (const ShineMesh &sm : conSpecMeshes)
                        submitConSpec(sm.dm, sm.k, sm.alpha);
                }
                gs->restoreContext1(alphaWas, 0, GS::kRestoreAlpha, g_regFix.load(std::memory_order_relaxed));
            }
            // [sa] vehicle features: glow sprites on the lit lamps (additive, facing the camera, no depth writes)
            if (car && !skinned && vehfeat::on(vehfeat::F_GLOW) && size_t(p.geom) < ld->glows.size() && !ld->glows[size_t(p.geom)].empty())
            {
                struct Quad
                {
                    const Glow *g;
                    float col[3];
                };
                Quad quads[32];
                int nq = 0;
                for (const Glow &g : ld->glows[size_t(p.geom)])
                    if (nq < 32 && lampLit(g.lamp, car, *ld, redWhite, true, quads[nq].col))
                        quads[nq++].g = &g;
                if (nq)
                {
                    float right[3] = {M[0][0], M[1][0], M[2][0]}, down[3] = {M[0][1], M[1][1], M[2][1]}, away[3] = {M[0][3], M[1][3], M[2][3]};
                    normalize3(right);
                    normalize3(down);
                    normalize3(away);
                    const TexRef glowTex = glowTexture();
                    const uint64_t alphaWas = gs->getContextAlpha(0), zbufWas = gs->getContextZbuf(0);
                    gs->keepContext1(); // [sa] SA_MODDRAW_REGFIX
                    sendReg(0x42, 0x0ull | (2ull << 2) | (0ull << 4) | (1ull << 6)); // ALPHA_1: Cs * As + Cd
                    sendReg(0x4E, zbufWas | (1ull << 32));                          // ZBUF_1: no depth writes
                    for (int q = 0; q < nq; ++q)
                    {
                        const Glow &g = *quads[q].g;
                        const float r = g.radius * (g.lamp.lamp == LAMP_SIREN ? 1.6f : 1.0f);
                        float c[3];
                        for (int i = 0; i < 3; ++i)
                            c[i] = g.pos[i] - away[i] * 0.06f; // a little toward the camera: not inside the lens
                        float v[4 * 12] = {};
                        const float su[4] = {-1, 1, -1, 1}, sv[4] = {-1, -1, 1, 1};
                        for (int i = 0; i < 4; ++i)
                        {
                            float *o = v + i * 12;
                            for (int a = 0; a < 3; ++a)
                                o[a] = c[a] + (right[a] * su[i] + down[a] * sv[i]) * r;
                            o[3] = 0.5f + 0.5f * su[i];
                            o[4] = 0.5f + 0.5f * sv[i];
                            o[5] = 1.0f;
                            o[6] = -away[0]; o[7] = -away[1]; o[8] = -away[2];
                        }
                        GSNativeDraw d;
                        d.kind = GSNativeDraw::VcsLit;
                        d.vertexStride = 48;
                        d.vertexCount = 4;
                        d.drawCount = 4;
                        d.transient = true;
                        d.meshKey = 0;
                        d.vertices = v;
                        d.hostTexture = glowTex.key;
                        float *kk = d.constants;
                        baseConstants(kk);
                        kk[28] = 0.0f; // no fog on light added
                        for (int i = 0; i < 3; ++i)
                        {
                            kk[76 + i] = quads[q].col[i];
                            kk[80 + i] = 255.0f;
                        }
                        kk[83] = 255.0f;
                        kk[84] = 128.0f;
                        d.constantCount = 88;
                        const uint64_t prim = 4u | (1u << 3) | (g_envTmeFix.load(std::memory_order_relaxed) ? 0u : (1u << 4)) | (1u << 6); // TRISTRIP IIP [TME] ABE
                        if (gs->submitNative(prim, d))
                            g_glowDraws.fetch_add(1, std::memory_order_relaxed);
                    }
                    gs->restoreContext1(alphaWas, zbufWas, GS::kRestoreAlpha | GS::kRestoreZbuf, g_regFix.load(std::memory_order_relaxed));
                }
            }
            g_atomicsDrawn.fetch_add(1, std::memory_order_relaxed);
            if (g_traceLeft.load(std::memory_order_relaxed) > 0)
            {
                --g_traceLeft;
                std::string parts;
                for (const Part &pt : m.geoms[size_t(p.geom)].parts)
                    parts += " " + m.pc.frames[size_t(m.pc.atomics[size_t(pt.pcAtomic)].frame)].name;
                std::string ps2Name;
                for (const auto &a : m.ps2.atomics)
                    if (a.geometry == p.geom) ps2Name = m.ps2.frames[size_t(a.frame)].name;
                char t[640];
                std::string cols;
                for (const auto &[tg, cc] : p.colours)
                {
                    char cb[64];
                    std::snprintf(cb, sizeof(cb), " %06x=%.2f,%.2f,%.2f", tg, cc[0], cc[1], cc[2]);
                    cols += cb;
                }
                const uint32_t frameNo = g_procFrame; // the game frame of the chain being processed
                std::snprintf(t, sizeof(t), "T%lld F%u %s geom %d (%s) ->%s, path %s, T pos %.3f %.3f %.3f rx %.3f %.3f %.3f uz %.3f, %zu draws, %zu env, prog %d, colours:%s",
                              static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() % 100000000ll),
                              frameNo, m.name.c_str(), p.geom, ps2Name.c_str(), parts.c_str(), g_path, T.pos[0], T.pos[1], T.pos[2], T.right[0], T.right[1], T.right[2], T.up[2],
                              meshes.size(), envMeshes.size(), p.prog, cols.c_str());
                {
                    char cb[96];
                    std::snprintf(cb, sizeof(cb), " car=%d%s", g_drawCar ? int(g_drawCar->model) : -1,
                                  g_drawCar && g_drawCar->model >= 400 && m.key.load() != keyOfModelId(g_drawCar->model) ? " WRONGMODEL" : "");
                    std::strncat(t, cb, sizeof(t) - std::strlen(t) - 1);
                }
                {
                    char ab[200];
                    std::snprintf(ab, sizeof(ab), " amb %.0f %.0f %.0f dir %d l0 %.0f %.0f %.0f (%.2f,%.2f,%.2f) l1 %.0f l2 %.0f", amb[0], amb[1], amb[2], nDir, lcol[0][0], lcol[0][1], lcol[0][2], ldir[0][0], ldir[0][1], ldir[0][2], lcol[1][0], lcol[2][0]);
                    std::strncat(t, ab, sizeof(t) - std::strlen(t) - 1);
                }
                {
                    char zb[80];
                    std::snprintf(zb, sizeof(zb), " zbuf=%llx test=%llx", (unsigned long long)diagZbuf, (unsigned long long)diagTest);
                    std::strncat(t, zb, sizeof(t) - std::strlen(t) - 1);
                }
                std::string regs;
                {
                    uint32_t w0;
                    std::memcpy(&w0, p.vu + (stateQ - kVuFrom) * 16, 4);
                    const uint32_t nloop = w0 & 0x7FFFu;
                    for (uint32_t i = 0; i < nloop && i < 16 && stateQ + 1 + i < 1024; ++i)
                    {
                        uint64_t v, a;
                        std::memcpy(&v, p.vu + (stateQ + 1 + i - kVuFrom) * 16, 8);
                        std::memcpy(&a, p.vu + (stateQ + 1 + i - kVuFrom) * 16 + 8, 8);
                        char b[48];
                        std::snprintf(b, sizeof(b), " %02llx=%llx", (unsigned long long)(a & 0xFF), (unsigned long long)v);
                        regs += b;
                    }
                }
                // [sa] the console env passes' inputs (d973.w x d974.w colour, d969.w pass flags, d1019 / d1020, the env GS state)
                {
                    uint32_t f969;
                    std::memcpy(&f969, p.vu + (969 - kVuFrom) * 16 + 12, 4);
                    char eb[200];
                    std::snprintf(eb, sizeof(eb), " ENV d973w %.3f d974w %.3f d968w %.3f f969 %u d1019 %.3f %.3f %.3f %.3f d1020 %.3f %.3f %.3f %.3f", vq(p, 973)[3], vq(p, 974)[3], vq(p, 968)[3], f969,
                                  vq(p, 1019)[0], vq(p, 1019)[1], vq(p, 1019)[2], vq(p, 1019)[3], vq(p, 1020)[0], vq(p, 1020)[1], vq(p, 1020)[2], vq(p, 1020)[3]);
                    regs += eb;
                    uint32_t w0;
                    std::memcpy(&w0, p.vu + (960 - kVuFrom) * 16, 4);
                    const uint32_t nloop = w0 & 0x7FFFu;
                    regs += " | envstate";
                    for (uint32_t i = 0; i < nloop && i < 8; ++i)
                    {
                        uint64_t v, a;
                        std::memcpy(&v, p.vu + (960 + 1 + i - kVuFrom) * 16, 8);
                        std::memcpy(&a, p.vu + (960 + 1 + i - kVuFrom) * 16 + 8, 8);
                        char b[48];
                        std::snprintf(b, sizeof(b), " %02llx=%llx", (unsigned long long)(a & 0xFF), (unsigned long long)v);
                        regs += b;
                    }
                }
                std::lock_guard<std::mutex> lock(g_statMutex);
                g_trace.push_back(std::string(t) + " regs" + regs);
            }
        }

        // ---- peds: the PC mesh skinned with the console ped's bone palette ----------------------------------------------
        std::atomic<uint64_t> g_pedDraws{0}, g_pedBadPalette{0};
        std::atomic<bool> g_pedCheck{false}; // `moddraw pedcheck`: the next ped's palette against the rest skeleton, for the reply
        std::string g_pedCheckName;          // [sa] `moddraw pedcheck NAME`: that model's next draw only (g_statMutex)

        // [sa] PEDBROKEN: raw = the VU1 palette slot as it is; else the slot of HAnim node index `slot` (g_palBase)
        bool paletteMat(const Pending &p, int slot, Mat &P, bool raw = false)
        {
            if (slot < 0)
                return false;
            const uint32_t q = kPaletteQ + 4u * uint32_t(slot + (raw ? 0 : g_palBase.load(std::memory_order_relaxed)));
            if (q + 3 >= 1024u)
                return false;
            const float *c0 = vq(p, q), *c1 = vq(p, q + 1), *c2 = vq(p, q + 2), *c3 = vq(p, q + 3);
            for (int i = 0; i < 3; ++i)
            {
                P.right[i] = c0[i];
                P.up[i] = c1[i];
                P.at[i] = c2[i];
                P.pos[i] = c3[i];
            }
            // sane: finite, a bone within a few metres of the ped's origin, no exploded axes (a bone the game scales to nothing
            // is legitimate: its vertices collapse onto it, as on the console)
            float n = 0;
            for (int i = 0; i < 3; ++i)
            {
                if (!std::isfinite(P.right[i]) || !std::isfinite(P.up[i]) || !std::isfinite(P.at[i]) || !std::isfinite(P.pos[i]) || std::fabs(P.pos[i]) > 20.0f)
                    return false;
                n += P.right[i] * P.right[i] + P.up[i] * P.up[i] + P.at[i] * P.at[i];
            }
            return n < 300.0f;
        }

        // diagnostics: where each palette slot puts its bone (palette * rest pose) against the rest skeleton, by node index
        // (the drawer's reading) and by used-bone position (the other possible layout); a few cm to a few dm = the right one
        std::string pedCheck(const Pending &p)
        {
            const PedMap &pm = p.model->ped;
            double errA = 0, errB = 0, detSum = 0;
            int nA = 0, nB = 0;
            for (size_t k = 0; k < pm.ps2Nodes.size(); ++k)
            {
                Mat P;
                if (!paletteMat(p, static_cast<int>(k), P))
                    continue;
                const Mat L = mul(P, inverse(pm.ps2InvBind[k]));
                detSum += det3(L); // rwpc.h
                constexpr auto dist = sa_util::dist3;
                errA += dist(L.pos, pm.ps2Rest[k].pos);
                ++nA;
                if (k < pm.ps2Used.size() && pm.ps2Used[k] < pm.ps2Nodes.size())
                {
                    const Mat LB = mul(P, inverse(pm.ps2InvBind[pm.ps2Used[k]]));
                    errB += dist(LB.pos, pm.ps2Rest[pm.ps2Used[k]].pos);
                    ++nB;
                }
            }
            char t[200];
            std::snprintf(t, sizeof(t), "%s: %d slots read, mean bone offset from rest %.3f m by node index, %.3f m by used-bone order, mean det %.3f",
                          p.model->name.c_str(), nA, nA ? errA / nA : -1.0, nB ? errB / nB : -1.0, nA ? detSum / nA : 0.0);
            // [sa] PEDBROKEN: per palette base (node k at VU1 slot k + base), how far each posed bone sits from its anchor bone
            // against the rest skeleton (bones are rigid: the right base reads ~1 mm, a wrong one decimetres on some bones)
            std::string out = t;
            const sa::pedpose::Rig &rig = pm.rig;
            for (int base = 0; base <= 2; ++base)
            {
                double sum = 0;
                int n = 0;
                std::string off;
                for (const auto &nd : rig.frames)
                {
                    const int k = nd.slot, a = nd.anchorSlot;
                    if (k < 0 || a < 0 || size_t(k) >= rig.consoleRest.size() || size_t(a) >= rig.consoleRest.size())
                        continue;
                    Mat Pk, Pa;
                    if (!paletteMat(p, k + base, Pk, true) || !paletteMat(p, a + base, Pa, true))
                        continue;
                    const Mat Wk = mul(Pk, rig.consoleRest[size_t(k)]), Wa = mul(Pa, rig.consoleRest[size_t(a)]);
                    float dl = 0, dr = 0;
                    for (int i = 0; i < 3; ++i)
                    {
                        dl += (Wk.pos[i] - Wa.pos[i]) * (Wk.pos[i] - Wa.pos[i]);
                        dr += (rig.consoleRest[size_t(k)].pos[i] - rig.consoleRest[size_t(a)].pos[i]) * (rig.consoleRest[size_t(k)].pos[i] - rig.consoleRest[size_t(a)].pos[i]);
                    }
                    const float e = std::fabs(std::sqrt(dl) - std::sqrt(dr));
                    sum += e;
                    ++n;
                    if (e > 0.02f && size_t(k) < pm.ps2Nodes.size())
                        off += " " + std::to_string(pm.ps2Nodes[size_t(k)]);
                }
                char b[160];
                std::snprintf(b, sizeof(b), " ;; palette base %d%s: %d bones, mean length error %.4f m, off > 2 cm:", base,
                              base == g_palBase.load(std::memory_order_relaxed) ? " (used)" : "", n, n ? sum / n : -1.0);
                out += b + (off.empty() ? std::string(" none") : off);
            }
            return out;
        }

        void drawPed(Pending &p)
        {
            Model &m = *p.model;
            const std::shared_ptr<Loaded> ld = std::atomic_load(&m.loaded);
            if (!ld || ld->pedOrder.empty())
            {
                g_missingLoad.fetch_add(1, std::memory_order_relaxed);
                p.reg.reset();
                return;
            }
            bool checking = false;
            if (g_pedCheck.load(std::memory_order_relaxed))
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                checking = (g_pedCheckName.empty() || g_pedCheckName == m.name) && g_pedCheck.exchange(false);
                if (checking)
                    g_trace.push_back(pedCheck(p));
            }
            const auto &corrs = m.ped.corrs;
            static thread_local std::vector<Mat> S;
            S.resize(corrs.size());
            // [sa] the PC skeleton posed with its own offsets (sa_pedpose.h)
            const int fixMode = std::max(g_pedFix.load(std::memory_order_relaxed), m.ped.fixOnly ? 1 : 0);
            const bool fix = fixMode > 0 && !m.ped.rig.frames.empty() && m.ped.fixCorrs.size() == corrs.size();
            static thread_local std::vector<Mat> pal, world;
            static thread_local std::vector<uint8_t> valid, rejected;
            if (checking)
                rejected.clear();
            if (fix)
            {
                pal.assign(m.ped.rig.consoleRest.size(), Mat{});
                valid.assign(pal.size(), 0);
                bool anyBad = false;
                for (int k : m.ped.liveSlots)
                    if (size_t(k) < pal.size())
                    {
                        valid[size_t(k)] = paletteMat(p, k, pal[size_t(k)]);
                        anyBad |= !valid[size_t(k)];
                    }
                // a slot not sane: not this time (one frame of the PC ped missing), as below
                if (anyBad || !sa::pedpose::pose(m.ped.rig, pal, valid, world, checking ? &rejected : nullptr, true, fixMode >= 2,
                                                  g_pedTops.load(std::memory_order_relaxed)))
                {
                    g_pedBadPalette.fetch_add(1, std::memory_order_relaxed);
                    if (++m.pedBad > 120 && m.pedGood.load() == 0)
                    {
                        m.pedFallback = true;
                        std::fprintf(stderr, "[moddraw] %s (%s): the game's bone matrices never read sane: the disc ped is drawn\n", m.name.c_str(), m.mod.c_str());
                        gtasa::diag::health::error("moddraw", m.mod + "/" + m.name + ": bone matrices never sane, disc ped drawn");
                    }
                    p.reg.reset();
                    return;
                }
                for (size_t c = 0; c < corrs.size(); ++c)
                {
                    const auto &fc = m.ped.fixCorrs[c];
                    S[c] = fc.first >= 0 && size_t(fc.first) < world.size() ? mul(world[size_t(fc.first)], fc.second) : world.empty() ? Mat{} : world[0];
                }
            }
            for (size_t c = 0; c < corrs.size() && !fix; ++c)
            {
                Mat P;
                if (!paletteMat(p, corrs[c].first, P))
                {
                    // not this time (one frame of the PC ped missing); never once sane: the console ped from now on
                    g_pedBadPalette.fetch_add(1, std::memory_order_relaxed);
                    static int logged = 0;
                    if (g_log && logged < 20 && corrs[c].first >= 0)
                    {
                        ++logged;
                        const uint32_t q0 = kPaletteQ + 4u * uint32_t(corrs[c].first + g_palBase.load(std::memory_order_relaxed)); // [sa] PEDBROKEN
                        const float *c3 = vq(p, std::min(q0 + 3u, 1023u)), *c0 = vq(p, std::min(q0, 1023u));
                        std::fprintf(stderr, "[moddraw] %s: palette slot %d not sane: x %g %g %g t %g %g %g prog %d\n", m.name.c_str(), corrs[c].first, c0[0], c0[1],
                                     c0[2], c3[0], c3[1], c3[2], p.prog);
                    }
                    if (++m.pedBad > 120 && m.pedGood.load() == 0)
                    {
                        m.pedFallback = true;
                        std::fprintf(stderr, "[moddraw] %s (%s): the game's bone matrices never read sane: the disc ped is drawn\n", m.name.c_str(), m.mod.c_str());
                        gtasa::diag::health::error("moddraw", m.mod + "/" + m.name + ": bone matrices never sane, disc ped drawn");
                    }
                    p.reg.reset();
                    return;
                }
                S[c] = mul(P, corrs[c].second);
            }
            ++m.pedGood;
            static thread_local std::vector<float> xv;
            const auto &verts = ld->pedVerts;
            xv.resize(verts.size() * 12);
            for (size_t v = 0; v < verts.size(); ++v)
            {
                const Loaded::PedVert &pv = verts[v];
                float pos[3] = {0, 0, 0}, nrm[3] = {0, 0, 0};
                for (int k = 0; k < 4 && pv.c[k] >= 0; ++k)
                {
                    const Mat &M = S[size_t(pv.c[k])];
                    const float w = pv.w[k];
                    for (int i = 0; i < 3; ++i)
                    {
                        pos[i] += w * (M.right[i] * pv.pos[0] + M.up[i] * pv.pos[1] + M.at[i] * pv.pos[2] + M.pos[i]);
                        nrm[i] += w * (M.right[i] * pv.nrm[0] + M.up[i] * pv.nrm[1] + M.at[i] * pv.nrm[2]);
                    }
                }
                const float l = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
                float *o = &xv[v * 12];
                o[0] = pos[0]; o[1] = pos[1]; o[2] = pos[2];
                o[3] = pv.uv[0]; o[4] = pv.uv[1]; o[5] = 1.0f;
                if (l > 1e-12f) { o[6] = nrm[0] / l; o[7] = nrm[1] / l; o[8] = nrm[2] / l; }
                else { o[6] = 0; o[7] = 0; o[8] = 1; }
                o[9] = o[10] = o[11] = 0.0f;
            }
            if (checking) // [sa] `moddraw pedcheck`: how far the skinned vertices reach from the pelvis, the worst one's bones
            {
                float c[3] = {0, 0, 0};
                for (size_t v = 0; v < verts.size(); ++v)
                    for (int i = 0; i < 3; ++i)
                        c[i] += xv[v * 12 + i] / float(verts.size());
                size_t worst = 0;
                float far = 0;
                for (size_t v = 0; v < verts.size(); ++v)
                {
                    const float *q = &xv[v * 12];
                    const float d = sa_util::dist3(q, c);
                    if (d > far) { far = d; worst = v; }
                }
                std::string bones;
                for (int k = 0; k < 4 && verts.size() && verts[worst].c[k] >= 0; ++k)
                {
                    const int ci = verts[worst].c[k];
                    const int slot = m.ped.corrs[size_t(ci)].first, fr = m.ped.fixCorrs.size() > size_t(ci) ? m.ped.fixCorrs[size_t(ci)].first : -1;
                    char b[96];
                    std::snprintf(b, sizeof(b), " slot %d frame %d (%s) w %.2f", slot, fr, fr >= 0 && size_t(fr) < m.pc.frames.size() ? m.pc.frames[size_t(fr)].name.c_str() : "-",
                                  verts[worst].w[k]);
                    bones += b;
                }
                char t[400];
                std::snprintf(t, sizeof(t), "%s: posing %s, %zu vertices, farthest from their centre %.3f m (vertex %zu:%s)", m.name.c_str(),
                              !fix ? "console bones whole" : fixMode >= 2 ? "own skeleton (pedfix own)" : "console bones, bad slots repaired (pedfix on)",
                              verts.size(), far, worst, bones.c_str());
                std::string extra;
                if (fix)
                {
                    extra += " ;; bones whose slot read wrong (rest pose):";
                    for (size_t f = 0; f < rejected.size() && f < m.pc.frames.size(); ++f)
                        if (rejected[f])
                            extra += " " + std::to_string(m.pc.frames[f].hanimId);
                }
                if (fix)
                {
                    // the same frame posed the old way (console bones whole): how far each vertex moves, the worst one's bone
                    double sum = 0, mx = 0;
                    size_t wv = 0;
                    int n = 0;
                    for (size_t v = 0; v < verts.size(); ++v)
                    {
                        const Loaded::PedVert &pv = verts[v];
                        float q[3] = {0, 0, 0};
                        bool ok = true;
                        for (int k = 0; k < 4 && pv.c[k] >= 0; ++k)
                        {
                            const int slot = corrs[size_t(pv.c[k])].first;
                            if (slot < 0 || size_t(slot) >= pal.size() || !valid[size_t(slot)]) { ok = false; break; }
                            const Mat M = mul(pal[size_t(slot)], corrs[size_t(pv.c[k])].second);
                            float o[3];
                            apply(M, pv.pos, o);
                            for (int i = 0; i < 3; ++i) q[i] += pv.w[k] * o[i];
                        }
                        if (!ok) continue;
                        const float *a = &xv[v * 12];
                        const double d = std::sqrt(double(a[0] - q[0]) * (a[0] - q[0]) + double(a[1] - q[1]) * (a[1] - q[1]) + double(a[2] - q[2]) * (a[2] - q[2]));
                        sum += d; ++n;
                        if (d > mx) { mx = d; wv = v; }
                    }
                    const int wc = verts.empty() ? -1 : verts[wv].c[0];
                    const int wf = wc >= 0 ? m.ped.fixCorrs[size_t(wc)].first : -1;
                    char e[300];
                    std::snprintf(e, sizeof(e), " ;; %s: own skeleton vs console bones whole, same frame: mean %.3f m, max %.3f m (vertex %zu, frame %s); slots det<0.5:",
                                  m.name.c_str(), n ? sum / n : 0.0, mx, wv, wf >= 0 && size_t(wf) < m.pc.frames.size() ? m.pc.frames[size_t(wf)].name.c_str() : "-");
                    extra += e;
                    for (int k : m.ped.liveSlots)
                    {
                        if (size_t(k) >= pal.size() || !valid[size_t(k)]) continue;
                        const Mat W = mul(pal[size_t(k)], m.ped.rig.consoleRest[size_t(k)]);
                        const float det = det3(W); // rwpc.h
                        if (std::fabs(det) < 0.5f)
                            extra += " " + std::to_string(m.ped.ps2Nodes[size_t(k)]) + "(" + std::to_string(det).substr(0, 5) + ")";
                    }
                    // per posed bone: its length under its parent bone in this palette against the console rest skeleton (a bone
                    // is rigid: a slot whose length is off holds another pose than this ped's)
                    extra += "; bone length off > 2 cm (live/rest m):";
                    for (size_t f = 0; f < m.ped.rig.frames.size(); ++f)
                    {
                        const auto &nd = m.ped.rig.frames[f];
                        const int k = nd.slot, a = nd.anchorSlot;
                        if (k < 0 || a < 0 || size_t(k) >= pal.size() || size_t(a) >= pal.size() || !valid[size_t(k)] || !valid[size_t(a)]) continue;
                        const Mat Wk = mul(pal[size_t(k)], m.ped.rig.consoleRest[size_t(k)]), Wa = mul(pal[size_t(a)], m.ped.rig.consoleRest[size_t(a)]);
                        const Mat Ll = mul(inverse(Wa), Wk), Lr = mul(inverse(m.ped.rig.consoleRest[size_t(a)]), m.ped.rig.consoleRest[size_t(k)]);
                        const float ll = std::sqrt(Ll.pos[0] * Ll.pos[0] + Ll.pos[1] * Ll.pos[1] + Ll.pos[2] * Ll.pos[2]);
                        const float lr = std::sqrt(Lr.pos[0] * Lr.pos[0] + Lr.pos[1] * Lr.pos[1] + Lr.pos[2] * Lr.pos[2]);
                        if (std::fabs(ll - lr) > 0.02f)
                            extra += " " + std::to_string(m.ped.ps2Nodes[size_t(k)]) + "=" + std::to_string(ll).substr(0, 5) + "/" + std::to_string(lr).substr(0, 5);
                    }
                    // the live bones (palette * rest): id: position, x axis
                    extra += "; live bones:";
                    for (size_t k = 0; k < pal.size(); ++k)
                    {
                        if (!valid[k]) continue;
                        const Mat W = mul(pal[k], m.ped.rig.consoleRest[k]);
                        char b[160];
                        std::snprintf(b, sizeof(b), " %d:%.3f,%.3f,%.3f/%.2f,%.2f,%.2f/%.2f,%.2f,%.2f", m.ped.ps2Nodes[k], W.pos[0], W.pos[1], W.pos[2], W.right[0], W.right[1],
                                      W.right[2], W.up[0], W.up[1], W.up[2]);
                        extra += b;
                    }
                    extra += "; PC bone vs console bone > 5 cm:";
                    for (size_t f = 0; f < m.ped.rig.frames.size() && f < world.size(); ++f)
                    {
                        const int k = m.ped.rig.frames[f].slot;
                        if (k < 0 || size_t(k) >= pal.size() || !valid[size_t(k)]) continue;
                        const Mat W = mul(pal[size_t(k)], m.ped.rig.consoleRest[size_t(k)]);
                        float d = 0;
                        for (int i = 0; i < 3; ++i) d += (W.pos[i] - world[f].pos[i]) * (W.pos[i] - world[f].pos[i]);
                        if (std::sqrt(d) > 0.05f)
                            extra += " " + std::to_string(m.ped.ps2Nodes[size_t(k)]) + "=" + std::to_string(std::sqrt(d)).substr(0, 5);
                    }
                }
                std::lock_guard<std::mutex> lock(g_statMutex);
                g_trace.push_back(std::string(t) + extra);
            }
            static thread_local std::vector<std::vector<float>> tv;
            tv.resize(ld->pedOrder.size());
            for (size_t i = 0; i < ld->pedOrder.size(); ++i)
            {
                const auto &order = ld->pedOrder[i];
                std::vector<float> &out = tv[i];
                out.resize(order.size() * 12);
                for (size_t k = 0; k < order.size(); ++k)
                    std::memcpy(&out[k * 12], &xv[size_t(order[k]) * 12], 48);
            }
            g_pedDraws.fetch_add(1, std::memory_order_relaxed);
            drawAtomic(p, Mat{}, &tv);
        }

        // ---- placing parts against the chassis ----------------------------------------------------------------------
        // The game draws a car's parts one by one, each with its own object -> window matrix; the chassis comes after most of
        // them. A PC car of other proportions needs each part where the PC file has it, moved as the game moves the
        // console part from its rest pose (a door's swing, a wheel's spin, steer and suspension): the part's live pose
        // relative to the chassis (both matrices share the camera, so inv(chassis) * part) against its console rest pose
        // gives that motion, applied to the PC part's rest pose. Parts drawn before their chassis wait for it.
        bool g_relative = true; // SA_MODDRAW_PLACE=0: each part on its console part (the rest poses only)
        std::vector<Pending> g_waiting;
        struct CarRef
        {
            Model *model = nullptr;
            double A[4][4]; // the chassis' object -> window matrix (column vectors)
            std::unordered_map<int, int> seen; // geometries drawn against it
            std::unordered_map<uint32_t, std::array<float, 4>> colours; // the chassis' colour tags: the car's colours
            bool hasState = false; // [sa] vehicle features: the vehicle object found for it
            vehfeat::Car state;
        } g_car;
        std::atomic<uint64_t> g_placed{0}, g_unplaced{0};

        // the window matrix' x, y and w outputs (its z output is not used: the depth comes from w) over (0 0 0 1): the same
        // projection times the object -> view transform, so inv(chassis) * part cancels the projection and the camera
        void columnMatrix(const Pending &p, double A[4][4])
        {
            for (int r = 0; r < 4; ++r)
            {
                const float *row = vq(p, 1008 + uint32_t(r));
                A[0][r] = row[0];
                A[1][r] = row[1];
                A[2][r] = row[3];
                A[3][r] = r == 3 ? 1.0 : 0.0;
            }
        }

        bool invert4(const double in[4][4], double out[4][4])
        {
            double a[4][8];
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 8; ++j)
                    a[i][j] = j < 4 ? in[i][j] : (j - 4 == i ? 1.0 : 0.0);
            for (int c = 0; c < 4; ++c)
            {
                int piv = c;
                for (int r = c + 1; r < 4; ++r)
                    if (std::fabs(a[r][c]) > std::fabs(a[piv][c]))
                        piv = r;
                if (std::fabs(a[piv][c]) < 1e-12)
                    return false;
                if (piv != c)
                    for (int j = 0; j < 8; ++j)
                        std::swap(a[c][j], a[piv][j]);
                const double d = a[c][c];
                for (int j = 0; j < 8; ++j)
                    a[c][j] /= d;
                for (int r = 0; r < 4; ++r)
                    if (r != c)
                    {
                        const double f = a[r][c];
                        for (int j = 0; j < 8; ++j)
                            a[r][j] -= f * a[c][j];
                    }
            }
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j)
                    out[i][j] = a[i][j + 4];
            return true;
        }

        // the part's live pose relative to the chassis; false when it is not plausibly a part of that car
        bool relativeTo(const double (&A)[4][4], const Pending &p, float radius, Mat &rel)
        {
            double Ai[4][4], Aw[4][4], R[4][4];
            if (!invert4(A, Ai))
                return false;
            columnMatrix(p, Aw);
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j)
                {
                    double v = 0;
                    for (int k = 0; k < 4; ++k)
                        v += Ai[i][k] * Aw[k][j];
                    R[i][j] = v;
                }
            static int logged = 0;
            if (g_log && logged < 40)
            {
                ++logged;
                std::fprintf(stderr, "[moddraw] rel %s geom %d: row3 %.4g %.4g %.4g %.4g pos %.3g %.3g %.3g\n", p.model->name.c_str(), p.geom, R[3][0], R[3][1],
                             R[3][2], R[3][3], R[0][3], R[1][3], R[2][3]);
            }
            if (std::fabs(R[3][0]) + std::fabs(R[3][1]) + std::fabs(R[3][2]) > 1e-3 || std::fabs(R[3][3] - 1.0) > 1e-3)
                return false; // not the same camera (another pass)
            for (int i = 0; i < 3; ++i)
            {
                rel.right[i] = float(R[i][0]);
                rel.up[i] = float(R[i][1]);
                rel.at[i] = float(R[i][2]);
                rel.pos[i] = float(R[i][3]);
            }
            const float d = std::sqrt(rel.pos[0] * rel.pos[0] + rel.pos[1] * rel.pos[1] + rel.pos[2] * rel.pos[2]);
            return d < std::max(8.0f, 3.0f * radius);
        }
        bool relativeToCar(const Pending &p, Mat &rel) { return relativeTo(g_car.A, p, p.model->radius, rel); }

        // [sa] The chassis drawn lately (this frame): a part that comes after other cars' chassis (the game draws the parts
        // with glass - doors, windows - in a later pass) is placed against the one it plausibly belongs to: the same model,
        // or one sharing its console mesh, and the part near its rest pose on that car. SA_MODDRAW_RECENT=0: such parts
        // waited and were drawn unplaced (as before).
        struct RecentCar
        {
            Model *model = nullptr;
            double A[4][4];
            std::unordered_map<uint32_t, std::array<float, 4>> colours;
            bool hasState = false;
            vehfeat::Car state;
            int64_t ms = 0;
            uint32_t frame = 0;                // [sa] the game frame its chassis was drawn in
            std::unordered_map<int, int> seen; // [sa] geometries drawn against it (a part is drawn once per car)
            std::unordered_map<int, std::vector<uint64_t>> hashes; // [sa] chainfix: the window matrices (hash) of the parts drawn
            std::unordered_map<int, std::vector<uint32_t>> chains; // [sa] dupchain: the chain each of them was drawn in (same order)
        };
        std::deque<RecentCar> g_recentCars;
        // [sa] The game's frame number (CTimer::m_FrameCounter). Parts that wait for a chassis and the cars "drawn lately" were
        // kept for 20 / 40 ms of host time: at 100+ fps that is several frames, so a far car's parts (whose chassis never
        // comes: only its low-detail chassis is drawn) piled up and were drawn unplaced in ONE frame out of four (the car
        // flickered), and a part drawn before its car's chassis was placed against the previous frame's chassis. With
        // framesync a leftover part is drawn at the start of the next frame, and only this frame's chassis place a part.
        // SA_MODDRAW_FRAMESYNC=0 / `moddraw framesync off`: the host-time windows, as before
        std::atomic<bool> g_frameSync{true};
        // [sa] HD car flicker (chainfix). The game sends a frame's draws in several DMA chains; the tail of a frame (its last
        // cars, the glass / alpha pass, the 2D) is often kicked after the frame counter went up, so the first chain with a new
        // counter can still be the previous frame's - and at times the car chain ends in the middle of a car. Before: the
        // atomic cut by the chain end was drawn as it was (the chassis' first meshes, and the rest drawn again as a second
        // "new car" with only the colours of its own meshes: the body flashed white / unpainted, the parts after it were placed
        // against it), and at the next chain's start the parts that waited for their chassis were drawn unplaced at the console
        // part's place before the chassis came (the boot, bumpers, doors of an HD car missing or misplaced for a frame). Now an
        // atomic cut by a chain end is kept and finished in the next chain; leftover parts are drawn at the END of the first
        // chain of the next frame (their chassis can come in it); the cars "drawn lately" of the previous frame still place
        // parts in that first chain. SA_MODDRAW_CHAINFIX=0 / `moddraw chainfix off`: as before.
        std::atomic<bool> g_chainFix{sa_env::defaultOn("SA_MODDRAW_CHAINFIX")};
        std::atomic<uint64_t> g_cutAtomics{0}, g_cutJoined{0}, g_cutBroken{0}, g_leftoverFlushes{0}, g_lateRecent{0}, g_newerParts{0};
        // [sa] HDCARS6 dupchain. A part that finds the car drawn lately with that part drawn already was dropped as a
        // duplicate ("already"). The duplicate this is for (a console atomic split into several marks: one mesh another
        // model shares) comes in the SAME chain with the SAME window matrix. But the car drawn lately can be the previous
        // frame's (the chain frame number jitters, and chainfix lets the first chain of a frame number use the previous
        // number's cars): the next frame's bonnet / doors / boot / bumpers / wheels, which the game sends BEFORE their
        // chassis, met that car (a parked car sits in the same place) and were all dropped: every HD car on screen lost
        // those parts for one frame, about one frame in three or four at frame cap 30 (user's lto11 F9s and video; the
        // pattern moves with the camera because the chain split does). Now only a copy drawn in the same chain with the
        // same matrix makes it a duplicate; otherwise the part goes on (an older car, else it waits for its chassis).
        // SA_MODDRAW_DUPCHAIN=0 / `moddraw dupchain off`: as before. Counters dup_same / dup_cross / dup_cross_hash.
        std::atomic<bool> g_dupChain{sa_env::defaultOn("SA_MODDRAW_DUPCHAIN")};
        enum DupKind { kDupSame, kDupCross, kDupCrossHash, kDupKinds };
        std::atomic<uint64_t> g_dupCount[kDupKinds] = {}; // [sa] dupchain counters by DupKind
        uint32_t g_chainSerial = 0; // [sa] dupchain: counts the chains processed (processing thread)
        void noteRecentHash(RecentCar &c, int geom, uint64_t h)
        {
            c.hashes[geom].push_back(h);
            c.chains[geom].push_back(g_chainSerial);
        }
        // [sa] dupchain: a copy of this part with this window matrix was drawn against c in the chain being processed;
        // `sameHash`: in any chain
        bool drawnInThisChain(const RecentCar &c, int geom, uint64_t h, bool &sameHash)
        {
            sameHash = false;
            const auto ht = c.hashes.find(geom);
            const auto ct = c.chains.find(geom);
            if (ht == c.hashes.end())
                return false;
            for (size_t i = 0; i < ht->second.size(); ++i)
                if (ht->second[i] == h)
                {
                    sameHash = true;
                    if (ct != c.chains.end() && i < ct->second.size() && ct->second[i] == g_chainSerial)
                        return true;
                }
            return false;
        }
        std::atomic<bool> g_newerWait{sa_env::is1("SA_MODDRAW_NEWERWAIT")};
        int g_chainInFrame = 0; // [sa] the chain's index among the chains of this frame number (processing thread)
        std::atomic<uint64_t> g_dupDropped{0};
        uint32_t guestFrame()
        {
            uint32_t f = 0;
            if (g_ram)
                std::memcpy(&f, g_ram + kFrameCounter, 4);
            return f;
        }
        // the processing thread runs behind the game's: the frame counter read there is not the frame being drawn. The
        // frame a chain belongs to is the one of its KickView (the queued observer), told at the start of its processing
        std::mutex g_chainFrameMutex;
        std::unordered_map<const void *, ps2chain::KickRecord> g_chainFrame;
        uint32_t gameFrame() { return g_procFrame; }
        void queuedObserver(const void *key, uint32_t)
        {
            std::lock_guard<std::mutex> lock(g_chainFrameMutex);
            if (g_chainFrame.size() > 4096u)
                g_chainFrame.clear();
            g_chainFrame[key] = ps2chain::kickRecord(); // [sa]
        }
        std::atomic<bool> g_recentOn{true};
        std::atomic<uint64_t> g_recentPlaced{0};

        // the slot of `m` showing the same console mesh as p's slot; -1 none
        int sharedSlot(const Pending &p, const Model *m)
        {
            if (!p.reg || p.slot < 0 || size_t(p.slot) >= p.reg->slots.size())
                return -1;
            const Slot &s = p.reg->slots[size_t(p.slot)];
            if (s.model == m)
                return p.slot;
            const auto range = p.reg->bySig.equal_range(s.sig);
            for (auto it = range.first; it != range.second; ++it)
            {
                const Slot &o = p.reg->slots[size_t(it->second)];
                if (o.model == m && o.mesh == s.mesh)
                    return it->second;
            }
            return -1;
        }

        // the part's live pose against that car near the console part's rest pose (a wheel: near one of its wheel dummies)
        bool plausible(const Model &m, const GeomMap &gm, const Mat &rel)
        {
            const Mat live = mul(m.ps2Chassis, rel);
            auto dist = [&](const float *a) {
                const float dx = a[0] - live.pos[0], dy = a[1] - live.pos[1], dz = a[2] - live.pos[2];
                return std::sqrt(dx * dx + dy * dy + dz * dz);
            };
            float best = dist(gm.ps2Ltm.pos);
            if (gm.sharedWheel)
                for (const WheelDummy &w : m.wheels)
                    best = std::min(best, dist(w.ps2.pos));
            for (const int vi : gm.instances) // [sa] WHEELZ bogies
                if (size_t(vi) < m.geoms.size())
                    best = std::min(best, dist(m.geoms[size_t(vi)].ps2Ltm.pos));
            return best < 1.6f;
        }

        // how many times a part is drawn for one car: the shared wheel once per wheel dummy and once more per rear dummy (double
        // wheels: the game draws two there; four wheels' worth dropped the left rear pair), WHEELZ bogies once per place
        int drawsAllowed(const Model &m, const GeomMap &gm)
        {
            if (!gm.sharedWheel)
                return 1 + static_cast<int>(gm.instances.size());
            const auto rear = std::count_if(m.wheelNames.begin(), m.wheelNames.end(),
                                            [](const std::string &n) { return n.rfind("wheel_lb", 0) == 0 || n.rfind("wheel_rb", 0) == 0; });
            return std::max(1, static_cast<int>(m.wheels.size() + rear));
        }

        // T for drawAtomic: the console part's object space -> its PC vertex space, from the part's pose relative to the chassis
        Mat placed(const Model &m, const GeomMap &gm, const Mat &rel, int *geom = nullptr)
        {
            const Mat live = mul(m.ps2Chassis, rel); // the console part's live pose in the clump's space
            Mat ps2Rest = gm.ps2Ltm, pcRest = gm.pcRef;
            const WheelDummy *dummy = nullptr;
            if (gm.sharedWheel && !m.wheels.empty())
            {
                // which wheel dummy the game drew this wheel at: the nearest one
                float best = 1e30f;
                for (const WheelDummy &w : m.wheels)
                {
                    float d = 0;
                    for (int i = 0; i < 3; ++i)
                        d += (w.ps2.pos[i] - live.pos[i]) * (w.ps2.pos[i] - live.pos[i]);
                    if (d < best)
                    {
                        best = d;
                        ps2Rest = w.ps2;
                        pcRest = w.pc;
                        dummy = &w;
                    }
                }
            }
            if (!gm.instances.empty() && !gm.sharedWheel)
            {
                // [sa] WHEELZ bogies: which rest pose of this geometry the game drew it at: the nearest one
                auto d2 = [&](const Mat &r) {
                    float d = 0;
                    for (int i = 0; i < 3; ++i)
                        d += (r.pos[i] - live.pos[i]) * (r.pos[i] - live.pos[i]);
                    return d;
                };
                float best = d2(gm.ps2Ltm);
                for (const int vi : gm.instances)
                    if (size_t(vi) < m.geoms.size() && d2(m.geoms[size_t(vi)].ps2Ltm) < best)
                    {
                        best = d2(m.geoms[size_t(vi)].ps2Ltm);
                        ps2Rest = m.geoms[size_t(vi)].ps2Ltm;
                        pcRest = m.geoms[size_t(vi)].pcRef;
                        if (geom)
                            *geom = vi;
                    }
                if (ps2Rest.pos[0] != gm.ps2Ltm.pos[0] || ps2Rest.pos[1] != gm.ps2Ltm.pos[1] || ps2Rest.pos[2] != gm.ps2Ltm.pos[2])
                    g_bogieRearDraws.fetch_add(1, std::memory_order_relaxed);
            }
            if (dummy && dummy->pcLacks)
            {
                // [sa] HDCARS4 multiwheel: a console wheel dummy the PC model has none of: the PC game draws no wheel there
                g_skipAtomic = true;
                g_multiWheelSkips.fetch_add(1, std::memory_order_relaxed);
            }
            // [sa] a double-wheel car (handling flag): the game draws a second, inner wheel at each rear corner; a corner mesh of
            // the PC model's own is that corner whole (a pair of tyres), as the PC game renders it once
            if (dummy && dummy->ownOnce && std::fabs(live.pos[0]) < std::fabs(dummy->ps2.pos[0]) - 0.25f)
                g_skipAtomic = true;
            Mat delta = mul(inverse(ps2Rest), live);  // the game's motion of the part from its rest pose
            const Mat rawDelta = delta;
            if (gm.spin[1] != 0.0f || gm.spin[2] != 0.0f) // [sa] turned about the mesh's centre, not its frame's origin
                for (int k = 0; k < 3; ++k)
                    delta.pos[k] += gm.spin[k] - (delta.right[k] * gm.spin[0] + delta.up[k] * gm.spin[1] + delta.at[k] * gm.spin[2]);
            if (dummy && dummy->geom >= 0)
            {
                // the PC model's own wheel of this dummy, modelled for its side: without the half turn the game gives the
                // one console wheel on the left
                if (delta.right[0] < 0.0f)
                {
                    Mat half;
                    half.right[0] = -1.0f;
                    half.up[1] = -1.0f;
                    // the game's half turn is in front of its spin: taking it out (half * delta) leaves the spin of a frame
                    // turned round, which is the opposite way for the PC wheel's own frame; delta * half is the spin the
                    // right way round (the steer angle about z and the suspension travel are the same either way)
                    delta = g_wheelSpin.load(std::memory_order_relaxed) ? mul(delta, half) : mul(half, delta);
                }
                pcRest = m.geoms[size_t(dummy->geom)].pcRef;
                if (geom)
                    *geom = dummy->geom;
            }
            if (g_traceLeft.load(std::memory_order_relaxed) > 0 && gm.sharedWheel && dummy)
            {
                // [sa] wheel spin audit: angle of the wheel's motion about its local x axis (positive: the top goes backwards)
                char t[300];
                std::snprintf(t, sizeof(t), "wheel spin: dummy x %.2f y %.2f spin %.1f deg (raw %.1f) pcRest.right.x %.2f ps2Rest.right.x %.2f ownGeom %d",
                              dummy->ps2.pos[0], dummy->ps2.pos[1], std::atan2(delta.up[2], delta.up[1]) * 57.29578f,
                              std::atan2(rawDelta.up[2], rawDelta.up[1]) * 57.29578f, pcRest.right[0], ps2Rest.right[0], dummy->geom);
                std::lock_guard<std::mutex> lock(g_statMutex);
                g_trace.push_back(t);
            }
            Mat pcLive = mul(pcRest, delta);                // the PC part moved the same way
            if (gm.sharedWheel && gm.wheelConv && dummy && dummy->geom < 0 && g_wheelPc.load(std::memory_order_relaxed))
            {
                // [sa] wheelpc: as the PC game: the dummy's parent's scale after the game's spin / steer, the wheel on the dummy
                Mat lin = pcLive;
                for (int k = 0; k < 3; ++k)
                    lin.pos[k] = 0.0f;
                lin = mul(dummy->pcParentLin, lin);
                for (int k = 0; k < 3; ++k)
                    lin.pos[k] = pcLive.pos[k];
                pcLive = mul(lin, gm.wheelLocalInv); // (the part's correction puts the wheel frame's local back: cancelled)
                g_wheelPcDraws.fetch_add(1, std::memory_order_relaxed);
            }
            if (m.fitZ != 0.0f && g_fit.load(std::memory_order_relaxed)) // [sa] the PC model stands on the console wheels
            {
                Mat lower;
                lower.pos[2] = m.fitZ;
                pcLive = mul(lower, pcLive);
            }
            if (g_traceLeft.load(std::memory_order_relaxed) > 0 && gm.sharedWheel)
            {
                char t[300];
                std::snprintf(t, sizeof(t), "wheel placement: live %.2f %.2f %.2f ps2Rest %.2f %.2f %.2f pcRest %.2f %.2f %.2f pcLive %.2f %.2f %.2f dummyGeom %d",
                              live.pos[0], live.pos[1], live.pos[2], ps2Rest.pos[0], ps2Rest.pos[1], ps2Rest.pos[2], pcRest.pos[0], pcRest.pos[1],
                              pcRest.pos[2], pcLive.pos[0], pcLive.pos[1], pcLive.pos[2], dummy ? dummy->geom : -9);
                std::lock_guard<std::mutex> lock(g_statMutex);
                g_trace.push_back(t);
            }
            if (g_traceLeft.load(std::memory_order_relaxed) > 0 && !gm.sharedWheel)
            {
                char t[400];
                std::snprintf(t, sizeof(t), "part placement: geom %d live pos %.2f %.2f %.2f right %.2f %.2f %.2f up %.2f %.2f %.2f ps2Rest pos %.2f %.2f %.2f right %.2f %.2f %.2f up %.2f %.2f %.2f",
                              gm.pcAtomic, live.pos[0], live.pos[1], live.pos[2], live.right[0], live.right[1], live.right[2], live.up[0], live.up[1], live.up[2],
                              ps2Rest.pos[0], ps2Rest.pos[1], ps2Rest.pos[2], ps2Rest.right[0], ps2Rest.right[1], ps2Rest.right[2], ps2Rest.up[0], ps2Rest.up[1], ps2Rest.up[2]);
                std::string line = t;
                if (gm.spin[1] != 0.0f || gm.spin[2] != 0.0f) // where the mesh's middle ends up (it must stand still as it turns)
                {
                    float at[3];
                    apply(pcLive, gm.spin, at);
                    std::snprintf(t, sizeof(t), " axle %.3f %.3f %.3f turn %.1f", at[0], at[1], at[2], std::atan2(delta.up[2], delta.up[1]) * 57.29578f);
                    line += t;
                }
                std::lock_guard<std::mutex> lock(g_statMutex);
                g_trace.push_back(line);
            }
            return mul(inverse(live), pcLive);              // in the console part's object space
        }

        // a part's console mesh may lack a colour tag its PC part has (a door console mesh without the paint tag): the car's
        void carColours(Pending &p)
        {
            for (const auto &[tag, c] : g_car.colours)
                p.colours.emplace(tag, c);
        }

        void drawPlaced(Pending &p, bool againstCar)
        {
            const GeomMap &gm = p.model->geoms[size_t(p.geom)];
            Mat rel;
            if (againstCar && relativeToCar(p, rel))
            {
                carColours(p);
                g_placed.fetch_add(1, std::memory_order_relaxed);
                const Mat T = placed(*p.model, gm, rel, &p.geom);
                g_drawCar = g_car.hasState ? &g_car.state : nullptr;
                g_path = "waited-placed";
                drawAtomic(p, T);
                g_drawCar = nullptr;
            }
            else
            {
                g_unplaced.fetch_add(1, std::memory_order_relaxed);
                g_path = "UNPLACED";
                drawAtomic(p, gm.fallback);
            }
        }

        void flushWaiting(bool againstCar)
        {
            for (Pending &w : g_waiting)
                drawPlaced(w, againstCar && w.model == g_car.model);
            g_waiting.clear();
        }
        // [sa] FARWHEELS: the leftovers are drawn when the FIRST part that waits is of an older frame, and then all of them were,
        // the parts this frame queued too. The parts whose chassis never comes (the wheels of a far car: it draws chassis_vlo
        // only) so came twice in one frame and not at all in the next: far wheels flickered. Only the older frame's parts are
        // drawn; this frame's wait on (their chassis, or the next frame). SA_MODDRAW_LEFTOLD=0 / `moddraw leftold off`: all, as before
        std::atomic<bool> g_leftOld{sa_env::defaultOn("SA_MODDRAW_LEFTOLD")};
        void flushLeftovers()
        {
            if (!g_leftOld.load(std::memory_order_relaxed))
                return flushWaiting(false);
            const uint32_t frame = gameFrame();
            const int64_t now = nowMs();
            std::vector<Pending> all, keep;
            all.swap(g_waiting);
            for (Pending &w : all)
                if (w.queuedFrame != frame || now - w.queuedMs > 200)
                    drawPlaced(w, false);
                else
                    keep.push_back(std::move(w));
            g_waiting = std::move(keep);
        }

        // [sa] The game draws some parts of all cars in one run (the wheels of every car near each other, before any of
        // their chassis): parts of several models wait together, each model's drawn when its chassis comes.
        // SA_MODDRAW_WAITALL=0: as before (a part of another model drew what waited, unplaced: wheels at the console
        // model's wheel positions).
        std::atomic<bool> g_waitAll{true};
        // [sa] a part whose console mesh another disc model shares (the slot found first is that model's): the same mesh
        // of `m`, the model whose chassis it goes with. `hidden`: that model hides the part (not drawn)
        bool retarget(Pending &p, Model *m, bool &hidden)
        {
            hidden = false;
            if (!g_shareFix.load(std::memory_order_relaxed) || !m || !p.reg || p.model == m || p.slot < 0 ||
                size_t(p.slot) >= p.reg->slots.size())
                return false;
            const Slot &s = p.reg->slots[size_t(p.slot)];
            const auto range = p.reg->bySig.equal_range(s.sig);
            for (auto it = range.first; it != range.second; ++it)
            {
                const Slot &o = p.reg->slots[size_t(it->second)];
                if (o.model != m || o.mesh != s.mesh)
                    continue;
                if (o.hide)
                {
                    hidden = true;
                    return true;
                }
                if (m->state.load(std::memory_order_acquire) != 2)
                    return false;
                p.model = m;
                p.geom = o.geom;
                p.slot = it->second;
                g_retargeted.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
            return false;
        }

        void flushWaitingFor(Model *m)
        {
            std::vector<Pending> keep;
            std::unordered_map<int, int> doneW; // [sa] geometries drawn for this chassis by this flush
            for (Pending &w : g_waiting)
            {
                if (w.model != m)
                {
                    // a mesh another model shares: this car's part only if it sits where that part sits on this car
                    const int slot = g_shareFix.load(std::memory_order_relaxed) && !w.idKnown ? sharedSlot(w, m) : -1;
                    Mat rel;
                    if (slot >= 0 && relativeTo(g_car.A, w, m->radius, rel))
                    {
                        const Slot &sl = w.reg->slots[size_t(slot)];
                        if (size_t(sl.geom) < m->geoms.size() && (sl.hide || m->geoms[size_t(sl.geom)].pcAtomic >= 0) &&
                            plausible(*m, m->geoms[size_t(sl.geom)], rel))
                        {
                            if (sl.hide)
                            {
                                auditEvt(0, w.model, w.geom, 'R');
                                w.reg.reset();
                                continue;
                            }
                            bool hidden = false;
                            retarget(w, m, hidden);
                        }
                    }
                }
                if (w.model == m && g_frameSync.load(std::memory_order_relaxed) && w.geom >= 0 && size_t(w.geom) < m->geoms.size())
                {
                    // [sa] a part of this model: placed against this chassis if it sits on it, drawn once per car; a part of
                    // another car of the model (another chassis comes) waits on
                    const GeomMap &gm = m->geoms[size_t(w.geom)];
                    Mat rel;
                    if (!relativeToCar(w, rel) || !plausible(*m, gm, rel))
                    {
                        keep.push_back(std::move(w));
                        continue;
                    }
                    const int allowedW = drawsAllowed(*m, gm);
                    if (doneW[w.geom]++ >= allowedW)
                    {
                        auditEvt(g_car.hasState ? g_car.state.addr : 0u, m, w.geom, 'X');
                        g_dupDropped.fetch_add(1, std::memory_order_relaxed);
                        continue;
                    }
                    const int drawnGeom = w.geom;
                    const uint64_t drawnHash = w.matrixHash;
                    drawPlaced(w, true);
                    ++g_car.seen[drawnGeom];
                    if (!g_recentCars.empty() && g_recentCars.back().model == m)
                    {
                        ++g_recentCars.back().seen[drawnGeom];
                        noteRecentHash(g_recentCars.back(), drawnGeom, drawnHash);
                    }
                }
                else if (w.model == m)
                {
                    const int drawnGeom = w.geom;
                    const uint64_t drawnHash = w.matrixHash;
                    drawPlaced(w, true);
                    ++g_car.seen[drawnGeom];
                    if (!g_recentCars.empty() && g_recentCars.back().model == m)
                    {
                        ++g_recentCars.back().seen[drawnGeom];
                        noteRecentHash(g_recentCars.back(), drawnGeom, drawnHash);
                    }
                }
                else
                    keep.push_back(std::move(w));
            }
            g_waiting.swap(keep);
        }

        void drawPending()
        {
            Pending &p = g_pending;
            if (!p.valid)
                return;
            p.valid = false;
            Model *m = p.model;
            {
                static int logged = 0;
                if (g_log && m && logged < 60)
                {
                    ++logged;
                    std::fprintf(stderr, "[moddraw] pending %s geom %d chassis %d waiting %zu car %s\n", m->name.c_str(), p.geom, m->chassisGeom,
                                 g_waiting.size(), g_car.model ? g_car.model->name.c_str() : "-");
                }
            }
            if (m && m->ped.active)
            {
                drawPed(p);
                return;
            }
            if (!m || !g_relative || m->chassisGeom < 0)
            {
                g_path = "plain";
                drawAtomic(p, m ? m->geoms[size_t(p.geom)].fallback : Mat{});
                return;
            }
            if (p.geom == m->chassisGeom)
            {
                // a new car: its chassis, then the parts that waited for it
                g_car.model = m;
                columnMatrix(p, g_car.A);
                g_car.seen.clear();
                g_car.seen[p.geom] = 1;
                g_car.colours = p.colours;
                {
                    // [sa] vehicle features: the vehicle object of this chassis, by its camera depth row (model root space)
                    double wrow[4];
                    const Mat &C = m->ps2Chassis;
                    const Mat Ci = inverse(C);
                    const double *w = g_car.A[2];
                    const float *cols[3] = {Ci.right, Ci.up, Ci.at};
                    for (int j = 0; j < 3; ++j)
                        wrow[j] = w[0] * cols[j][0] + w[1] * cols[j][1] + w[2] * cols[j][2];
                    wrow[3] = w[0] * Ci.pos[0] + w[1] * Ci.pos[1] + w[2] * Ci.pos[2] + w[3];
                    g_car.hasState = vehfeat::carFor(g_procView ? g_procView->drawn.cars.get() : nullptr, g_procView ? g_procView->queued.cars.get() : nullptr, wrow, g_car.state, g_carModelCheck ? modelIdOfKey(m->key.load(std::memory_order_relaxed)) : -1);
                }
                g_drawCar = g_car.hasState ? &g_car.state : nullptr;
                if (g_car.hasState)
                    sa::paintjobs::learn(g_car.state.model, m->name);
                {
                    // [sa] the chassis with the PC model lowered onto the console wheels (see g_fit), else its rest placement
                    const GeomMap &cg = m->geoms[size_t(p.geom)];
                    Mat T = cg.fallback;
                    if (m->fitZ != 0.0f && g_fit.load(std::memory_order_relaxed))
                    {
                        Mat lower;
                        lower.pos[2] = m->fitZ;
                        T = mul(inverse(cg.ps2Ltm), mul(lower, cg.pcRef));
                    }
                    g_path = "chassis";
                    drawAtomic(p, T);
                }
                g_drawCar = nullptr;
                {
                    RecentCar rc;
                    rc.model = m;
                    std::memcpy(rc.A, g_car.A, sizeof(rc.A));
                    rc.colours = g_car.colours;
                    rc.hasState = g_car.hasState;
                    rc.state = g_car.state;
                    rc.ms = nowMs();
                    rc.frame = gameFrame();
                    rc.seen[p.geom] = 1;
                    noteRecentHash(rc, p.geom, p.matrixHash);
                    while (!g_recentCars.empty() && (g_recentCars.size() >= 48 || rc.ms - g_recentCars.front().ms > 40))
                        g_recentCars.pop_front();
                    g_recentCars.push_back(std::move(rc));
                }
                if (g_waitAll)
                    flushWaitingFor(m);
                else
                    flushWaiting(true);
                return;
            }
            if (p.geom == m->chassisVloGeom && g_chassisVloFix.load(std::memory_order_relaxed))
            {
                const GeomMap &cg = m->geoms[size_t(p.geom)];
                Mat T = cg.fallback;
                if (m->fitZ != 0.0f && g_fit.load(std::memory_order_relaxed))
                {
                    Mat lower;
                    lower.pos[2] = m->fitZ;
                    T = mul(inverse(cg.ps2Ltm), mul(lower, cg.pcRef));
                }
                g_path = "chassis_vlo";
                drawAtomic(p, T);
                return;
            }
            // a part after its chassis (each geometry once a car; the console wheel once per wheel dummy)
            const GeomMap &gm = m->geoms[size_t(p.geom)];
            const int allowed = drawsAllowed(*m, gm);
            if (g_car.model == m && g_car.seen[p.geom] < allowed)
            {
                Mat rel;
                if (relativeToCar(p, rel))
                {
                    ++g_car.seen[p.geom];
                    if (!g_recentCars.empty() && g_recentCars.back().model == m)
                    {
                        ++g_recentCars.back().seen[p.geom];
                        noteRecentHash(g_recentCars.back(), p.geom, p.matrixHash);
                    }
                    carColours(p);
                    g_placed.fetch_add(1, std::memory_order_relaxed);
                    const Mat T = placed(*m, gm, rel, &p.geom);
                    g_drawCar = g_car.hasState ? &g_car.state : nullptr;
                    g_path = "direct";
                    drawAtomic(p, T);
                    g_drawCar = nullptr;
                    return;
                }
            }
            // [sa] after another car's chassis: the car drawn lately it belongs to
            bool already = false; // [sa] this mesh's part was drawn for a car it sits on already
            if (g_recentOn.load(std::memory_order_relaxed))
            {
                const int64_t now = nowMs();
                for (auto it = g_recentCars.rbegin(); it != g_recentCars.rend(); ++it)
                {
                    RecentCar &c = *it;
                    if (g_frameSync.load(std::memory_order_relaxed) ? c.frame != gameFrame() : now - c.ms > 40)
                    {
                        // [sa] chainfix: the first chain of a frame number may still be the previous frame's tail
                        if (!(g_frameSync.load(std::memory_order_relaxed) && g_chainFix.load(std::memory_order_relaxed) && g_chainInFrame == 0 &&
                              c.frame + 1u == gameFrame()))
                            break;
                        g_lateRecent.fetch_add(1, std::memory_order_relaxed);
                    }
                    const int slot = c.model == m ? p.slot : (g_shareFix.load(std::memory_order_relaxed) && !p.idKnown ? sharedSlot(p, c.model) : -1);
                    if (c.model != m && slot < 0)
                        continue;
                    const Slot *sl = slot >= 0 ? &p.reg->slots[size_t(slot)] : nullptr;
                    if (sl && sl->hide)
                        continue;
                    const int geom = sl ? sl->geom : p.geom;
                    if (c.model->state.load(std::memory_order_acquire) != 2 || size_t(geom) >= c.model->geoms.size())
                        continue;
                    const GeomMap &cg = c.model->geoms[size_t(geom)];
                    Mat rel;
                    if (cg.pcAtomic < 0 || !relativeTo(c.A, p, c.model->radius, rel) || !plausible(*c.model, cg, rel))
                        continue;
                    if (g_frameSync.load(std::memory_order_relaxed))
                    {
                        // [sa] a console atomic split into several marks (a mesh another model shares) came here once per mark
                        // and drew the whole PC part each time: one draw per part and car
                        const int allowedC = drawsAllowed(*c.model, cg);
                        if (c.seen[geom] >= allowedC)
                        {
                            // [sa] newerwait (EXPERIMENT, off by default: SA_MODDRAW_NEWERWAIT=1 / `moddraw newerwait on`): the
                            // frame number read at a chain's kick jitters (two frames can share one), so the car drawn lately can be
                            // the PREVIOUS frame's: a part with a window matrix none of its drawn parts had may be the next frame's
                            // (its chassis comes after it) rather than a mark of a part on screen already: it waits for its chassis
                            // instead of being dropped. Counted either way (newer_parts). Not verified on screen: may draw twice.
                            if (const auto ht = c.hashes.find(geom);
                                ht == c.hashes.end() || std::find(ht->second.begin(), ht->second.end(), p.matrixHash) == ht->second.end())
                                g_newerParts.fetch_add(1, std::memory_order_relaxed);
                            {
                                bool sameHash = false;
                                if (drawnInThisChain(c, geom, p.matrixHash, sameHash))
                                    ++g_dupCount[kDupSame];
                                else
                                {
                                    ++g_dupCount[sameHash ? kDupCrossHash : kDupCross];
                                    if (g_dupChain.load(std::memory_order_relaxed))
                                        continue; // [sa] dupchain: not this chain's copy: another frame's part
                                }
                            }
                            if (g_newerWait.load(std::memory_order_relaxed))
                            {
                                const auto ht = c.hashes.find(geom);
                                if (ht == c.hashes.end() || std::find(ht->second.begin(), ht->second.end(), p.matrixHash) == ht->second.end())
                                    continue;
                            }
                            already = true;
                            continue;
                        }
                        ++c.seen[geom];
                        noteRecentHash(c, geom, p.matrixHash);
                    }
                    if (c.model != m)
                    {
                        p.model = c.model;
                        p.geom = geom;
                        p.slot = slot;
                        g_retargeted.fetch_add(1, std::memory_order_relaxed);
                    }
                    for (const auto &[tag, col] : c.colours)
                        p.colours.emplace(tag, col);
                    g_placed.fetch_add(1, std::memory_order_relaxed);
                    g_recentPlaced.fetch_add(1, std::memory_order_relaxed);
                    const Mat T = placed(*c.model, cg, rel, &p.geom);
                    g_drawCar = c.hasState ? &c.state : nullptr;
                    g_path = "recent";
                    drawAtomic(p, T);
                    g_drawCar = nullptr;
                    return;
                }
            }
            if (already)
            {
                // [sa] the rest of a console atomic split into several marks: its PC part is on screen already
                auditEvt(0, p.model, p.geom, 'A');
                g_dupDropped.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            // before its chassis: waits (a part of another model first draws what waited, unplaced)
            g_car.model = nullptr;
            if (!g_waiting.empty() && ((!g_waitAll && g_waiting.front().model != m) || g_waiting.size() >= 96))
                flushWaiting(false);
            auditEvt(0, p.model, p.geom, 'W');
            p.queuedMs = nowMs();
            p.queuedFrame = gameFrame();
            g_waiting.push_back(std::move(p));
            p.reg.reset();
            p.colours.clear();
        }

        // [sa] `moddraw palettelog N`: per ped mark, which palette slots (VU1 data 716 + 4 * slot) changed since the previous ped mark
        std::atomic<int> g_palLogLeft{0};
        std::atomic<bool> g_palMerge{true}; // [sa] SA_MODDRAW_PED_PALMERGE=0 / `moddraw palmerge off`: the first mark's palette only
        std::vector<std::string> g_palLog; // (g_statMutex)
        void logPaletteMark(const uint8_t *vd, const Slot &sl)
        {
            static uint8_t prev[(1008 - kPaletteQ) * 16];
            static bool have = false;
            const uint8_t *cur = vd + kPaletteQ * 16;
            std::string ch;
            int n = 0;
            for (uint32_t k = 0; k < kMaxPaletteSlots; ++k)
                if (!have || std::memcmp(cur + k * 64, prev + k * 64, 64) != 0)
                {
                    ch += " " + std::to_string(k);
                    ++n;
                }
            std::memcpy(prev, cur, sizeof(prev));
            have = true;
            const uint32_t *vi = reinterpret_cast<const uint32_t *>(vd + 1008 * 16);
            char t[160];
            std::snprintf(t, sizeof(t), "%s mesh %d/%d win %08x %08x: %d slots changed:", sl.model->name.c_str(), sl.mesh, sl.numMeshes, vi[0], vi[4], n);
            if (sa_env::isSet("PS2X_LOG_UNPACK_RANGE"))
                std::fprintf(stderr, "[palmark] %s%s\n", t, ch.c_str());
            std::lock_guard<std::mutex> lock(g_statMutex);
            g_palLog.push_back(std::string(t) + ch);
            --g_palLogLeft;
        }

        uint32_t markHandler(PS2Memory &mem, uint32_t imm16, const uint8_t *next, uint32_t avail)
        {
            const uint32_t imm = ps2chain::markImm(imm16, next, avail);
            const uint32_t parity = (imm >> kSlotBits) & 1u;
            std::shared_ptr<Registry> reg = g_procView ? g_procView->reg : nullptr; // [sa] the one this chain was marked with
            if (!reg || (reg->parity & 1u) != parity)
            {
                std::lock_guard<std::mutex> lock(g_regsMutex);
                reg = g_regs[parity];
            }
            const uint32_t slot = imm & kMaxSlots;
            if (!reg || slot >= reg->slots.size())
                return 0u;
            const Slot &sl = reg->slots[slot];
            if (sl.hide)
            {
                auditEvt(0, sl.model, sl.geom, 'H');
                g_hidden.fetch_add(1, std::memory_order_relaxed);
                return 0u;
            }
            if (sl.mesh == 0)
                auditEvt(0, sl.model, sl.geom, 'M');
            const uint8_t *vd = mem.getVU1Data();
            if (!vd)
                return 0u;
            const uint64_t mh = fnv(vd + 1008 * 16, 64);
            if (sl.ped && g_palLogLeft.load(std::memory_order_relaxed) > 0) // [sa] `moddraw palettelog N`
                logPaletteMark(vd, sl);
            Pending &p = g_pending;
            if (p.valid && p.carried)
            {
                // [sa] chainfix: an atomic cut by the previous chain's end: this mark goes on with it, or it is drawn as it was
                const bool goesOn = p.model == sl.model && p.geom == sl.geom && p.matrixHash == mh && sl.mesh == p.lastMesh + 1;
                (goesOn ? g_cutJoined : g_cutBroken).fetch_add(1, std::memory_order_relaxed);
                p.carried = false;
                if (!goesOn)
                    drawPending();
            }
            if (p.valid && (p.model != sl.model || p.geom != sl.geom || p.matrixHash != mh))
                drawPending();
            if (!p.valid)
            {
                p.valid = true;
                p.carried = false;
                p.numMeshes = sl.numMeshes;
                p.reg = reg;
                p.model = sl.model;
                p.geom = sl.geom;
                p.matrixHash = mh;
                p.slot = static_cast<int>(slot);
                p.idKnown = sl.shared && g_carId.load(std::memory_order_relaxed);
                p.colours.clear();
                p.pedScale[0] = p.pedScale[3] = -1.0f;
                p.worldScale[0] = -1.0f;
                std::memcpy(p.vu, vd + kVuFrom * 16, sizeof(p.vu));
                std::memcpy(p.palSeen, vd + kPaletteQ * 16, sizeof(p.palSeen));
                p.prog = identify(mem.getVU1Code());
                if (p.prog == 0)
                    g_otherProg.fetch_add(1, std::memory_order_relaxed);
                if (g_progStats.load(std::memory_order_relaxed)) // [sa] `moddraw progs`: by program (else its word at 0x1038) and model
                {
                    uint32_t w = 0;
                    if (const uint8_t *code = mem.getVU1Code(); code && p.prog == 0)
                        std::memcpy(&w, code + 0x1038u, 4);
                    char key[96];
                    if (p.prog)
                        std::snprintf(key, sizeof(key), "prog%d %s", p.prog, sl.model->name.c_str());
                    else
                        std::snprintf(key, sizeof(key), "w1038=%08x %s", w, sl.model->name.c_str());
                    std::lock_guard<std::mutex> lock(g_statMutex);
                    ++g_otherProgs[key];
                }
            }
            else if (sl.ped && g_palMerge.load(std::memory_order_relaxed))
            {
                // [sa] a later mesh of the same ped: the palette slots its packet uploaded since the previous mark (a mesh uploads
                // the bones it uses; the snapshot of the first mark held stale slots for the others) replace the snapshot's
                const uint8_t *cur = vd + kPaletteQ * 16;
                for (uint32_t k = 0; k < kMaxPaletteSlots; ++k)
                    if (std::memcmp(cur + k * 64, p.palSeen + k * 64, 64) != 0)
                        std::memcpy(p.vu + (kPaletteQ - kVuFrom) * 16 + k * 64, cur + k * 64, 64);
                std::memcpy(p.palSeen, cur, sizeof(p.palSeen));
            }
            // the material colour scale the game uploaded for this console mesh
            std::array<float, 4> d1019;
            std::memcpy(d1019.data(), vd + 1019 * 16, 16);
            if (sl.model->world && p.worldScale[0] < 0.0f)
            {
                // [sa] a world object: the game's colour scale of its first console mesh against that mesh's material colour
                // (the building programs scale the prelit colours by data 1019 = material colour x the game's brightness)
                for (int c = 0; c < 4; ++c)
                    p.worldScale[c] = std::clamp(sl.matColor[c] ? d1019[size_t(c)] * 255.0f / sl.matColor[c] : d1019[size_t(c)], 0.0f, 4.0f);
                if (g_worldTraceLeft.load(std::memory_order_relaxed) > 0)
                {
                    --g_worldTraceLeft;
                    const float *f = reinterpret_cast<const float *>(vd);
                    uint32_t mode[4];
                    std::memcpy(mode, vd + 1023 * 16, 16);
                    char t[400];
                    std::snprintf(t, sizeof(t), "%s prog %d mat %u %u %u %u d974 %.3f %.3f %.3f %.3f d975 %.3f %.3f %.3f %.3f d1019 %.4f %.4f %.4f %.4f "
                                  "d1020 %.3f %.3f %.3f %.3f mode %x %x %x %x",
                                  sl.model->name.c_str(), p.prog, sl.matColor[0], sl.matColor[1], sl.matColor[2], sl.matColor[3],
                                  f[974 * 4], f[974 * 4 + 1], f[974 * 4 + 2], f[974 * 4 + 3], f[975 * 4], f[975 * 4 + 1], f[975 * 4 + 2], f[975 * 4 + 3],
                                  d1019[0], d1019[1], d1019[2], d1019[3], f[1020 * 4], f[1020 * 4 + 1], f[1020 * 4 + 2], f[1020 * 4 + 3],
                                  mode[0], mode[1], mode[2], mode[3]);
                    std::lock_guard<std::mutex> lock(g_statMutex);
                    g_worldTrace.push_back(t);
                }
            }
            if (sl.ped)
            {
                // the ped's colour scale (its darkness, a fade): the largest material channel against the game's value
                if (p.pedScale[0] < 0.0f)
                {
                    int k = 0;
                    for (int c = 1; c < 3; ++c)
                        if (sl.matColor[c] > sl.matColor[k])
                            k = c;
                    p.pedScale[0] = sl.matColor[k] ? d1019[size_t(k)] * 255.0f / sl.matColor[k] : d1019[size_t(k)];
                    p.pedScale[3] = sl.matColor[3] ? d1019[3] * 255.0f / sl.matColor[3] : d1019[3];
                    for (int c : {0, 3})
                        p.pedScale[c] = std::clamp(p.pedScale[c], 0.0f, 4.0f);
                }
            }
            else if (sl.tag)
            {
                p.colours[sl.tag] = d1019;
                if (g_log)
                {
                    std::lock_guard<std::mutex> lock(g_statMutex);
                    g_lastTagColours[sl.tag] = d1019;
                }
            }
            else if (sl.matColor[0] > 64)
            {
                const float sc = d1019[0] * 255.0f / sl.matColor[0];
                if (sc > 0.01f && sc < 4.0f)
                    g_scale.store(sc, std::memory_order_relaxed);
            }
            p.lastMesh = sl.mesh;
            if (sl.mesh == sl.numMeshes - 1)
                drawPending();
            return 0u;
        }

        void processingObserver(const void *key, bool begin)
        {
            if (!begin)
            {
                const bool fix = g_chainFix.load(std::memory_order_relaxed);
                Pending &p = g_pending;
                if (fix && p.valid && !p.carried && p.lastMesh + 1 < p.numMeshes && p.model && !p.model->world && !p.model->ped.active)
                {
                    // [sa] chainfix: the chain ended inside an atomic: finished in the next chain
                    p.carried = true;
                    g_cutAtomics.fetch_add(1, std::memory_order_relaxed);
                }
                else
                    drawPending();
                if (fix && g_frameSync.load(std::memory_order_relaxed) && !g_waiting.empty() && (g_waiting.front().queuedFrame != gameFrame() || nowMs() - g_waiting.front().queuedMs > 200))
                {
                    // [sa] chainfix: leftovers of an older frame number, at the end of this chain (their chassis could come in it)
                    if (!(p.valid && p.carried))
                    {
                        g_leftoverFlushes.fetch_add(1, std::memory_order_relaxed);
                        g_car.model = nullptr;
                        flushLeftovers();
                    }
                }
                return;
            }
            ++g_chainSerial; // [sa] dupchain
            bool found = false;
            {
                std::lock_guard<std::mutex> lock(g_chainFrameMutex);
                const auto it = g_chainFrame.find(key);
                found = it != g_chainFrame.end();
                if (it != g_chainFrame.end())
                {
                    if (const auto view = std::static_pointer_cast<const KickView>(it->second)) // [sa]
                    {
                        g_procFrame = view->frame;
                        g_procView = view;
                    }
                    g_chainFrame.erase(it);
                }
            }
            {
                static uint32_t lastTag = 0;
                g_chainInFrame = g_procFrame != lastTag ? 0 : g_chainInFrame + 1;
                lastTag = g_procFrame;
            }
            if (!g_auditDisplay.load(std::memory_order_relaxed))
                auditRoll(g_procFrame); // [sa] part audit
            if (g_audit.load(std::memory_order_relaxed))
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                ++g_audChainNo;
                g_audChains.push_back({g_procFrame, guestFrame(), found});
                while (g_audChains.size() > 600)
                    g_audChains.pop_front();
            }
            // parts whose chassis never came (a chain of their own, the low-detail model, a detached part): drawn where the
            // console part is, once they have waited a frame
            if (!g_waiting.empty() && !(g_chainFix.load(std::memory_order_relaxed) && g_frameSync.load(std::memory_order_relaxed)) &&
                (g_frameSync.load(std::memory_order_relaxed) ? (g_waiting.front().queuedFrame != gameFrame() || nowMs() - g_waiting.front().queuedMs > 200)
                                                             : nowMs() - g_waiting.front().queuedMs > 20))
            {
                g_car.model = nullptr;
                flushWaiting(false);
            }
            // a rescan (mods reload, the mod manager's switches, an install): the registry made again on the worker
            if (ModDisc *mods = gtasa::mods::current())
            {
                const uint64_t gen = mods->generation();
                if (gen != g_builtGen.load(std::memory_order_relaxed) && gen != g_asked.load(std::memory_order_relaxed))
                {
                    g_asked = gen;
                    requestRebuild();
                }
            }
        }
    }

    void frameDrawn()
    {
        if (!g_installed || gtasa::pardraw::frameIsOut()) // SA_PARDRAW: the drawing thread's copy holds still meanwhile (makeView)
            return;
        g_drawn.state = modelsInUse(current()) ? gameState() : GameState{};
        g_drawn.frame = guestFrame();
        g_drawn.queued = false;
    }

    void chainQueued(uint32_t firstTag)
    {
        if (!g_installed)
            return;
        if (g_queuedViews.size() > 64u) // (never: the queue's chains are kicked)
            g_queuedViews.clear();
        if (const auto [it, added] = g_queuedViews.try_emplace(tagKey(firstTag)); added)
        {
            it->second = makeView();
            g_viewsQueued.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void flushPending()
    {
        if (g_pending.valid)
            drawPending();
    }

    // [sa] DOUBLELAMPS: any thread. The game registers its own rear corona pairs (ids vehicle + 8..11, at the disc model's lamp
    // dummies) whatever the car looks like; a PC model with rear lamps of its own (tail / brake materials) shows them lit AND a
    // glow, so the corona was a second set of red lamps (at the disc car's lamp places, not the PC car's). Only a model that is
    // loaded and drawn by the host and has the lamps (and the lamp features on) takes the corona's place.
    bool ownsRearLamps(uint32_t modelKey)
    {
        if (!g_enabled.load(std::memory_order_relaxed) || !g_ownRearCoronas.load(std::memory_order_relaxed) || !modelKey ||
            !vehfeat::on(vehfeat::F_LIGHTS) || !vehfeat::on(vehfeat::F_GLOW))
            return false;
        const std::shared_ptr<Registry> reg = current();
        if (!reg)
            return false;
        const auto it = reg->byKey.find(modelKey);
        if (it == reg->byKey.end())
            return false;
        const Model &m = *reg->models[size_t(it->second)];
        if (m.state.load(std::memory_order_relaxed) != 2)
            return false;
        const std::shared_ptr<Loaded> ld = std::atomic_load(&m.loaded);
        if (!ld || !ld->ownRear)
            return false;
        g_rearCoronasDropped.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    void registerFormats()
    {
        if (sa_env::off("SA_MODDRAW"))
            return;
        namespace formats = gtasa::mods::formats;
        // cheap checks only: the files are read for real when the game first draws the model
        if (const formats::Handler *dff = formats::find(".dff"))
        {
            formats::Handler h = *dff;
            h.hostDrawable = true;
            h.acceptPc = [](const formats::HostFile &f, std::string &note) {
                if (!f.data || dffPlatform(f.data->data(), f.data->size()) != "PC")
                {
                    note = "not a PC model";
                    return false;
                }
                note = "read when first drawn";
                if (clumpStart(f.data->data(), f.data->size()) > 0)
                    note += g_uvAnim.load() ? "; it has moving textures" : "; it has a moving texture, which stands still here (SA_MODDRAW_UVANIM=0)";
                return true;
            };
            formats::registerHandler(h);
        }
        if (const formats::Handler *txd = formats::find(".txd"))
        {
            formats::Handler h = *txd;
            h.hostDrawable = true;
            h.acceptPc = [](const formats::HostFile &f, std::string &note) {
                std::vector<std::string> names;
                if (!f.data || !listTxdNames(f.data->data(), f.data->size(), names))
                {
                    note = "not readable";
                    return false;
                }
                note = std::to_string(names.size()) + " textures";
                return true;
            };
            formats::registerHandler(h);
        }
    }

    namespace
    {
        // `moddraw NAME on|off`: true (and the switch set) when args is exactly "NAME on" or "NAME off"
        template <class Flag>
        bool onOff(const std::string &args, const char *name, Flag &flag)
        {
            const size_t n = std::strlen(name);
            if (args.compare(0, n, name) != 0)
                return false;
            if (args.compare(n, std::string::npos, " on") == 0)
                flag = true;
            else if (args.compare(n, std::string::npos, " off") == 0)
                flag = false;
            else
                return false;
            return true;
        }
        // the reply of a `moddraw <log> [N]` command: out, then " ;; " + each logged line; the log is emptied and the next N
        // (the number at args[at]; 0 without one) are logged
        template <class Left>
        std::string takeLog(std::string out, std::vector<std::string> &log, Left &left, const std::string &args, size_t at)
        {
            for (const auto &t : log)
                out += " ;; " + t;
            log.clear();
            left = args.size() > at ? std::atoi(args.c_str() + at) : 0;
            return out;
        }
        // the part audit's switch and counters, "audit=on|off FRAMES=N gap_frames=N ...", at most cap - 1 characters (the
        // `moddraw audit` reply and the `moddraw` line name the frame count differently)
        std::string auditText(const char *framesKey, size_t cap)
        {
            char b[256];
            std::snprintf(b, std::min(cap, sizeof(b)), "audit=%s %s=%llu gap_frames=%llu gaps=%llu car_gaps=%llu wait_gaps=%llu frame_skips=%llu chassis_twice=%llu",
                          g_audit ? "on" : "off", framesKey, ull(g_audFrames), ull(g_audGapFrames), ull(g_audGaps), ull(g_audCarGaps),
                          ull(g_audWaitGaps), ull(g_audSkips), ull(g_audChassisTwice));
            return b;
        }
        // one switch of a `moddraw NAME on|off` table (an atomic or a plain bool)
        struct OnOff
        {
            const char *name;
            std::atomic<bool> *a = nullptr;
            bool *b = nullptr;
            OnOff(const char *n, std::atomic<bool> *f) : name(n), a(f) {}
            OnOff(const char *n, bool *f) : name(n), b(f) {}
        };
        // onOff for the switches of one table (names distinct: at most one matches)
        bool onOffAny(const std::string &args, std::initializer_list<OnOff> table)
        {
            for (const OnOff &s : table)
                if (s.a ? onOff(args, s.name, *s.a) : onOff(args, s.name, *s.b))
                    return true;
            return false;
        }
    }

    void registerSettings()
    {
        // [sa] PCLOOK: Image > Effects. PC: PC car mods shine as in the PC game; Console: the console cars' matte look (as before)
        const settings::Rows imageEffects{"Image", "Effects"}; // util/settings_rows.h
        imageEffects.choice("graphics.car_mods_look", "Car mods look",
                            "How PC car mods shine. PC: reflections and a sun highlight as in the PC game. Console: matte, like the console cars.",
                            {{"Console", 0}, {"PC", 1}}, 1, "SA_MODDRAW_PCLOOK", [](int v) { g_carLook.store(v == 1 ? 1 : 0); });
    }

    void install(PS2Runtime &runtime)
    {
        gtasa::diag::health::add("moddraw", "PC .dff / .txd models drawn by the host (SA_MODDRAW=0: off)",
                                 !sa_env::off("SA_MODDRAW") && gtasa::mods::current(), [] { g_enabled = false; });
        if (sa_env::off("SA_MODDRAW"))
            return;
        if (!gtasa::mods::current())
            return;
        g_log = sa_env::isSet("SA_MODDRAW_LOG");
        if (sa_env::isSet("SA_MODDRAW_PED_PALBASE")) // [sa] PEDBROKEN: VU1 palette slot of HAnim node 0 (1; 0 = before)
            g_palBase = std::clamp(sa_env::intOr("SA_MODDRAW_PED_PALBASE", 0), 0, 2);
        if (sa_env::isSet("SA_MODDRAW_PED_FIX")) // [sa] PC peds posed with their own skeleton
        {
            g_pedFix = std::clamp(sa_env::intOr("SA_MODDRAW_PED_FIX", 0), 0, 2);
            g_pedFixMap = g_pedFix.load() != 0;
        }
        if (sa_env::isSet("SA_MODDRAW_LITK")) // [sa]
            g_litK = std::clamp(float(sa_env::doubleOr("SA_MODDRAW_LITK", 0.0)), 0.1f, 8.0f);
        if (sa_env::isSet("SA_MODDRAW_HINGE")) // [sa]
            g_hinge = sa_env::firstIs("SA_MODDRAW_HINGE", '2') ? 2 : sa_env::defaultOn("SA_MODDRAW_HINGE");
        // [sa] the parts' switches: SA_MODDRAW_<X> set, even to "": its first character != '0' turns the part on, '0' off;
        // unset: the default above (sa_env::optSet; one table per variable type)
        for (const auto &[name, on] : std::initializer_list<std::pair<const char *, std::atomic<bool> *>>{
                 {"SA_MODDRAW_ENV", &g_env},
                 {"SA_MODDRAW_HIDE", &g_hide},
                 {"SA_MODDRAW_PED_PALMERGE", &g_palMerge}, // [sa] later meshes' palette uploads merged into the snapshot
                 {"SA_MODDRAW_WAITALL", &g_waitAll},
                 {"SA_MODDRAW_FIT", &g_fit}, // [sa]
                 {"SA_MODDRAW_WHEELSPIN", &g_wheelSpin}, // [sa]
                 {"SA_MODDRAW_WHEELPC", &g_wheelPc}, // [sa] HDPARTS
                 {"SA_MODDRAW_MULTIWHEEL", &g_multiWheel}, // [sa] HDCARS4
                 {"SA_MODDRAW_BOGIES", &g_bogies}, // [sa] WHEELZ
                 {"SA_MODDRAW_CARID", &g_carId}, // [sa]
                 {"SA_MODDRAW_CUTCAR", &g_cutCar}, // [sa] CUTCAR
                 {"SA_MODDRAW_FRAMESYNC", &g_frameSync}, // [sa]
                 {"SA_MODDRAW_ENV_TME", &g_envTmeFix}, // [sa]
                 {"SA_MODDRAW_REGFIX", &g_regFix}, // [sa]
                 {"SA_MODDRAW_PRIMFIX", &g_primFix}, // [sa]
                 {"SA_MODDRAW_TEXFIX", &g_texFix}, // [sa]
                 {"SA_MODDRAW_ENVDECAL", &g_envDecal}, // [sa] DOORS
                 {"SA_MODDRAW_ZWRITE", &g_zwrite}, // [sa] DOORSEE
                 {"SA_MODDRAW_ZTEST", &g_ztest}, // [sa] WHEELZ
                 {"SA_MODDRAW_ATEST", &g_atest}, // [sa] LAMPBAND
                 {"SA_MODDRAW_SHARED", &g_shareFix},
                 {"SA_MODDRAW_PED_TOPS", &g_pedTops}, // [sa] PEDTPOSE
                 {"SA_MODDRAW_RECENT", &g_recentOn},
                 {"SA_MODDRAW_CUTPROG", &g_cutProg}, // [sa]
                 {"SA_MODDRAW_MATLIT", &g_vehMatLit}, // [sa]
                 {"SA_MODDRAW_CHASSIS_VLO", &g_chassisVloFix}, // [sa]
                 {"SA_MODDRAW_CARSHINE", &g_carShine}, // [sa] CARSHINE
                 {"SA_MODDRAW_LIGHTFOLD", &g_lightFold}, // [sa] CARLIGHTS
                 {"SA_MODDRAW_CARLIT", &g_carLit}, // [sa] CARLIT
                 {"SA_MODDRAW_CARPARTS", &g_carParts}, // [sa] CARPARTS
             })
            if (const auto v = sa_env::optSet(name))
                *on = *v;
        for (const auto &[name, on] : std::initializer_list<std::pair<const char *, bool *>>{
                 {"SA_MODDRAW_PLACE", &g_relative},
                 {"SA_MODDRAW_PEDS", &g_pedMap},
                 {"SA_MODDRAW_CARFIX", &g_carFix}, // [sa]
                 {"SA_MODDRAW_AMBFB", &g_ambFallback}, // [sa]
                 {"SA_MODDRAW_WHEELN", &g_wheelN}, // [sa]
                 {"SA_MODDRAW_HINGEKIND", &g_hingeKind}, // [sa] HINGEKIND
                 {"SA_MODDRAW_KNEE", &g_litKnee}, // [sa]
                 {"SA_MODDRAW_ENVOBJ", &g_envObj}, // [sa]
                 {"SA_MODDRAW_DAMREST", &g_damRest},
             })
            if (const auto v = sa_env::optSet(name))
                *on = *v;
        if (sa_env::off("SA_MODDRAW_WORLD")) // [sa] world objects / buildings
            g_worldMap = g_world = false;
        // [sa] the budget follows the computer's RAM (platform::memoryInfo): a third of it, at least the old 768 MB. A phone keeps 768 MB.
        // Models over it are dropped least-recently-drawn first, never one drawn in the last 10 s (see evict()), so a model near the camera
        // is not dropped for memory. SA_MODDRAW_BUDGET_AUTO=0: 768 MB as before; SA_MODDRAW_BUDGET_MB=N: N MB.
        if (sa_env::defaultOn("SA_MODDRAW_BUDGET_AUTO"))
        {
            const platform::MemoryInfo mi = platform::memoryInfo();
            if (!mi.phone && mi.totalBytes > 0)
                g_budgetBytes = std::max<int64_t>(int64_t(768) << 20, static_cast<int64_t>(mi.totalBytes / 3));
        }
        if (const int e = sa_env::intOr("SA_MODDRAW_BUDGET_MB", 0); e > 0)
            g_budgetBytes = int64_t(e) << 20;
        gsHwSetHostTextureReload(&reloadHook);
        g_ram = runtime.memory().getRDRAM();
        // the registry is made on the worker (the PC files are read there): the game starts meanwhile with its own models
        {
            int n = int(std::thread::hardware_concurrency()) - 2;
            n = std::clamp(n, 1, 4);
            if (const int e = sa_env::intOr("SA_MODDRAW_WORKERS", 0); e > 0)
                n = std::min(e, 8);
            g_workers = n;
            std::thread(workerMain).detach();
            for (int i = 1; i < n; ++i)
                std::thread(loadWorkerMain).detach();
        }
        g_asked = gtasa::mods::current()->generation();
        requestRebuild();
        ps2chain::addTagObserver(&tagObserver);
        ps2chain::setMarkHandler(&markHandler);
        ps2chain::setDirectHandler(&directHandler); // [sa] part audit: display frames
        ps2chain::addChainObservers(&queuedObserver, &processingObserver);
        ps2chain::setObserverActive(&observerActive);
        ps2chain::setKickRecordSource(&viewForKick);
        ps2chain::setAsyncWithObserver(true);    // tagObserver reads the game's state in the chain's KickView only
        g_installed = true;
        ps2chain::setChainImagesWithObserver(true); // never inside a marked packet (the walker's rule)
        // moddraw [on|off|colours|models|env on|off|F|hide on|off|trace N]
        ps2control::addCommand("moddraw", [](const std::string &args, ps2control::Reply reply) {
            if (args == "off")
                g_enabled = false;
            else if (args == "on")
                g_enabled = true;
            else if (onOff(args, "env", g_env)) {}
            else if (args.rfind("env ", 0) == 0)
                g_envStrength = static_cast<float>(std::atof(args.c_str() + 4));
            else if (onOffAny(args, {
                                        {"hide", &g_hide},
                                        {"place", &g_relative},
                                        {"lod", &g_lod}, // [sa] distance LOD of PC vehicle meshes
                                    }))
            {
            }
            else if (args.rfind("lod ", 0) == 0) // `moddraw lod K [NEAR]`
            {
                float k = 0, nr = 0;
                const int n = std::sscanf(args.c_str() + 4, "%f %f", &k, &nr);
                if (n >= 1)
                    g_lodK = k, g_lod = true;
                if (n >= 2)
                    g_lodNear = nr;
            }
            else if (onOffAny(args, {
                                        {"envobj", &g_envObj}, // [sa] weapons / objects: own env texture, coefficient as given
                                        {"muzzle", &g_muzzle}, // [sa] MUZZLE: SA_MODDRAW_MUZZLE
                                    }))
            {
            }
            else if (onOff(args, "uvanim", g_uvAnim)) {} // [sa] UVANIM: SA_MODDRAW_UVANIM
            else if (args == "uvanim") // [sa] UVANIM: the switch and the draws whose texture moved so far
                return reply(std::string("ok uvanim=") + (g_uvAnim ? "on" : "off") + " moved_draws=" + std::to_string(g_uvAnimDraws.load()));
            else if (args == "muzzle") // [sa] MUZZLE: the switch and the PC flash meshes drawn / skipped so far
                return reply(std::string("ok muzzle=") + (g_muzzle ? "on" : "off") + " shown=" + std::to_string(g_muzzleShown.load()) +
                             " hidden=" + std::to_string(g_muzzleHidden.load()));
            else if (onOffAny(args, {
                                        {"envtme", &g_envTmeFix}, // [sa]
                                        {"regfix", &g_regFix}, // [sa] SA_MODDRAW_REGFIX
                                        {"primfix", &g_primFix}, // [sa] SA_MODDRAW_PRIMFIX
                                        {"texfix", &g_texFix}, // [sa] SA_MODDRAW_TEXFIX
                                        {"envdecal", &g_envDecal}, // [sa] DOORS: SA_MODDRAW_ENVDECAL
                                        {"carfix", &g_carFix}, // [sa] HD car fixes (colours / shine now; parts: at model load)
                                        {"ambfb", &g_ambFallback}, // [sa] a vehicle part with no light in its packet
                                    }))
            {
            }
            else if (onOff(args, "zwrite", g_zwrite)) {} // [sa] DOORSEE: SA_MODDRAW_ZWRITE
            else if (onOff(args, "ztest", g_ztest)) {} // [sa] WHEELZ: SA_MODDRAW_ZTEST
            else if (onOff(args, "atest", g_atest)) {} // [sa] LAMPBAND: SA_MODDRAW_ATEST
            else if (args.rfind("nozw ", 0) == 0) // [sa] DOORSEE test: `moddraw nozw NAME|off`
            {
                std::lock_guard<std::mutex> lock(g_noZMutex);
                g_noZPart = args.substr(5);
                g_noZDebug = g_noZPart != "off" && !g_noZPart.empty();
            }
            else if (args.rfind("litk ", 0) == 0) // [sa] light scale of PC vehicle models
                g_litK = std::clamp(float(std::atof(args.c_str() + 5)), 0.1f, 8.0f);
            else if (onOff(args, "carshine", g_carShine)) {} // [sa] CARSHINE: SA_MODDRAW_CARSHINE
            else if (onOff(args, "lightfold", g_lightFold)) {} // [sa] CARLIGHTS: SA_MODDRAW_LIGHTFOLD
            else if (onOff(args, "carlit", g_carLit)) {} // [sa] CARLIT: SA_MODDRAW_CARLIT
            else if (args.rfind("pclook", 0) == 0 && (args.size() == 6 || args[6] == ' ')) // [sa] PCLOOK: `moddraw pclook [on|off|env K|spec K|power P|fresnel B K|gametex on|off|viewer far|local]`
            {
                std::istringstream in(args.substr(6));
                std::string what;
                in >> what;
                float a = 0.0f, b = 0.0f;
                if (what == "on" || what == "off")
                    g_carLook = what == "on" ? 1 : 0;
                else if (what == "env" && (in >> a))
                    g_pcEnvK = std::clamp(a, 0.0f, 4.0f);
                else if (what == "spec" && (in >> a))
                    g_pcSpecK = std::clamp(a, 0.0f, 16.0f);
                else if (what == "power" && (in >> a))
                    g_pcSpecPow = std::clamp(a, 1.0f, 512.0f);
                else if (what == "fresnel" && (in >> a >> b))
                    g_pcFresBase = std::clamp(a, 0.0f, 2.0f), g_pcFresK = std::clamp(b, 0.0f, 4.0f);
                else if (what == "gametex")
                {
                    in >> what;
                    g_pcGameTex = what == "on";
                }
                else if (what == "viewer")
                {
                    in >> what;
                    g_specFarEye = what != "local";
                }
                else if (!what.empty())
                    return reply("error moddraw pclook [on|off|env K|spec K|power P|fresnel BASE K|gametex on|off|viewer far|local]");
                char b2[320];
                std::snprintf(b2, sizeof(b2), "ok pclook=%s env=%.2f spec=%.2f power=%.0f fresnel=%.2f,%.2f gametex=%s viewer=%s parts=%llu env_draws=%llu spec_draws=%llu gametex_draws=%llu",
                              g_carLook.load() == 1 ? "on" : "off", double(g_pcEnvK.load()), double(g_pcSpecK.load()), double(g_pcSpecPow.load()),
                              double(g_pcFresBase.load()), double(g_pcFresK.load()), g_pcGameTex ? "on" : "off", g_specFarEye ? "far" : "local", ull(g_pcParts), ull(g_pcEnvDraws),
                              ull(g_pcSpecDraws), ull(g_pcGameTexDraws));
                return reply(b2);
            }
            else if (args.rfind("specfar ", 0) == 0) // [sa] CARSHINE: highlight distance (metres)
                g_specFar = std::clamp(float(std::atof(args.c_str() + 8)), 0.0f, 1000.0f);
            else if (onOffAny(args, {
                                        {"framesync", &g_frameSync}, // [sa] leftover parts / recent cars by game frame
                                        {"carid", &g_carId}, // [sa] a console mesh several models share: the owner's part
                                        {"cutcar", &g_cutCar}, // [sa] CUTCAR: cutscene cars drawn with the PC cars (at the next registry)
                                        {"idresign", &g_idResign}, // [sa] HDCARS5: stale mark cache entries signed again
                                        {"idhide", &g_idHide}, // [sa] HDCARS5: unidentified car meshes hidden
                                        {"paintmem", &g_paintMem}, // [sa] HDCARS5: body colours remembered per vehicle
                                    }))
            {
            }
            else if (args == "idstats" || args == "idstats clear") // [sa] HDCARS5: unresolved / mismatched meshes, most first
            {
                std::lock_guard<std::mutex> lock(g_idStatMutex);
                std::vector<std::pair<uint64_t, std::string>> v;
                for (const auto &[k, n] : g_idStats)
                    v.emplace_back(n, k);
                std::sort(v.rbegin(), v.rend());
                std::string out = "ok";
                for (size_t i = 0; i < v.size() && i < 60; ++i)
                    out += " ;; " + std::to_string(v[i].first) + " " + v[i].second;
                if (args == "idstats clear")
                    g_idStats.clear();
                return reply(out);
            }
            else if (args == "idreset") // [sa] zero the identity counters (before a measured scene)
            {
                g_idResolved = g_idNoPc = g_idUnresolved = g_idMismatch = g_idChanged = g_idChecked = g_wrongModel = 0;
            }
            else if (onOff(args, "cachecheck", g_cacheCheck)) {}
            else if (onOff(args, "cachedata", g_cacheData)) {}
            else if (args == "cachestale")
                return reply("ok stale=" + std::to_string(g_cacheStale.load()) + " dupDropped=" + std::to_string(g_dupDropped.load()));
            else if (onOff(args, "wheeln", g_wheelN)) {} // [sa] a console wheel part called wheel2 (at model load)
            else if (args == "hingekind on" || args == "hingekind off") // [sa] HINGEKIND (at model load: every model made again)
            {
                g_hingeKind = args == "hingekind on";
                ++g_reloadGen;
                g_asked = 0;
                requestRebuild();
            }
            else if (args == "carparts on" || args == "carparts off") // [sa] CARPARTS (at model load: every model made again)
            {
                g_carParts = args == "carparts on";
                ++g_reloadGen;
                g_asked = 0;
                requestRebuild();
            }
            else if (args == "hinge on" || args == "hinge off" || args == "hinge generic") // [sa] bonet_ok / hinge-matched parts (at model load)
            {
                g_hinge = args == "hinge on" ? 1 : args == "hinge generic" ? 2 : 0;
                ++g_reloadGen;
                g_asked = 0;
                requestRebuild();
            }
            else if (args.rfind("lightlog", 0) == 0) // [sa] the game's vehicle light of the next N PC vehicle draws
            {
                return reply(takeLog("ok", g_lightLog, g_lightLogLeft, args, 9));
            }
            else if (onOffAny(args, {
                                        {"modelcheck", &g_carModelCheck},
                                        {"knee", &g_litKnee},
                                    }))
            {
            }
            else if (args == "reload") // [sa] every PC model made again (the part matching runs again)
            {
                ++g_reloadGen;
                g_asked = 0;
                requestRebuild();
            }
            else if (onOffAny(args, {
                                        {"fit", &g_fit}, // [sa] the PC model lowered / raised onto the console wheels
                                        {"wheelspin", &g_wheelSpin}, // [sa] left PC wheels spin the right way round
                                        {"wheelpc", &g_wheelPc}, // [sa] HDPARTS: shared wheel scaled / placed as the PC game does
                                        {"multiwheel", &g_multiWheel}, // [sa] HDCARS4 (at model load: `moddraw reload` after)
                                        {"bogies", &g_bogies}, // [sa] WHEELZ (at model load: `moddraw reload` after)
                                        {"waitall", &g_waitAll}, // [sa] parts of several cars wait for their chassis
                                        {"shared", &g_shareFix}, // [sa] meshes several disc models share
                                        {"recent", &g_recentOn}, // [sa] parts placed against the cars drawn lately
                                        {"peds", &g_peds},
                                        {"pedtops", &g_pedTops}, // [sa] PEDTPOSE: A/B of the top-bone posing
                                    }))
            {
            }
            else if (args == "pedfix on" || args == "pedfix off" || args == "pedfix own") // [sa] PC ped posing (A/B)
                g_pedFix = args == "pedfix own" ? 2 : args == "pedfix on" ? 1 : 0;
            else if (onOff(args, "palmerge", g_palMerge)) {} // [sa] A/B of the palette merge
            else if (args == "palbase 0" || args == "palbase 1" || args == "palbase 2") // [sa] PEDBROKEN: A/B of the palette base
                g_palBase = args.back() - '0';
            else if (onOffAny(args, {
                                        {"cutprog", &g_cutProg}, // [sa] the cutscene object program recognised
                                        {"matlit", &g_vehMatLit}, // [sa] consistent ambient/diffuse lighting across vehicle parts
                                        {"vlo", &g_chassisVloFix}, // [sa] draw chassis_vlo directly instead of queuing
                                    }))
            {
            }
            else if (args == "pedcheck" || args.rfind("pedcheck ", 0) == 0) // the result of the previous check, and a check of the next ped drawn
            {                                                                  // ([sa] NAME: of that model)
                std::lock_guard<std::mutex> lock(g_statMutex);
                g_pedCheckName = args.size() > 9 ? args.substr(9) : std::string();
                std::string out = "ok";
                for (const auto &t : g_trace)
                    out += " ;; " + t;
                g_trace.clear();
                g_pedCheck = true;
                return reply(out);
            }
            else if (args.rfind("palettelog", 0) == 0)
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                return reply(takeLog("ok", g_palLog, g_palLogLeft, args, 11));
            }
            else if (args.rfind("bounds ", 0) == 0)
            {
                // [sa] `moddraw bounds NAME|all`: PC body box vs the PC file's COL box vs the console chassis' sphere, and each
                // wheel dummy in both models (pc - console, vehicle space: x right, y forward, z up). Read-only report.
                std::string out = "ok";
                const std::string want = args.substr(7);
                if (const std::shared_ptr<Registry> rr = current())
                    for (const auto &m : rr->models)
                        if ((want == "all" || m->name == want) && m->chassisGeom >= 0)
                        {
                            char b[480];
                            std::snprintf(b, sizeof(b), " ;; %s: pcbody %s[%.2f %.2f %.2f .. %.2f %.2f %.2f] size %.2f x %.2f x %.2f", m->name.c_str(),
                                          m->pcBody ? "" : "(none) ", m->pcMin[0], m->pcMin[1], m->pcMin[2], m->pcMax[0], m->pcMax[1], m->pcMax[2],
                                          m->pcMax[0] - m->pcMin[0], m->pcMax[1] - m->pcMin[1], m->pcMax[2] - m->pcMin[2]);
                            out += b;
                            std::snprintf(b, sizeof(b), " | col %s [%.2f %.2f %.2f .. %.2f %.2f %.2f] r %.2f", m->pcCol ? m->colTag : "(none)", m->colMin[0],
                                          m->colMin[1], m->colMin[2], m->colMax[0], m->colMax[1], m->colMax[2], m->colRadius);
                            out += b;
                            std::snprintf(b, sizeof(b), " | console chassis sphere c %.2f %.2f %.2f r %.2f", m->ps2Sphere[0], m->ps2Sphere[1], m->ps2Sphere[2],
                                          m->ps2Sphere[3]);
                            out += b;
                            std::snprintf(b, sizeof(b), " | fitZ %.2f (%s)", m->fitZ, g_fit.load() ? "on" : "off");
                            out += b;
                            float cx = 0, cy = 0, cz = 0, px = 0, py = 0, pz = 0;
                            for (size_t w = 0; w < m->wheels.size(); ++w)
                            {
                                const WheelDummy &d = m->wheels[w];
                                std::snprintf(b, sizeof(b), " | %s console %.2f %.2f %.2f pc %.2f %.2f %.2f delta %.2f %.2f %.2f",
                                              w < m->wheelNames.size() ? m->wheelNames[w].c_str() : "wheel", d.ps2.pos[0], d.ps2.pos[1], d.ps2.pos[2],
                                              d.pc.pos[0], d.pc.pos[1], d.pc.pos[2], d.pc.pos[0] - d.ps2.pos[0], d.pc.pos[1] - d.ps2.pos[1],
                                              d.pc.pos[2] - d.ps2.pos[2]);
                                out += b;
                                cx = std::max(cx, std::fabs(d.ps2.pos[0]));
                                cy = std::max(cy, std::fabs(d.ps2.pos[1]));
                                px = std::max(px, std::fabs(d.pc.pos[0]));
                                py = std::max(py, std::fabs(d.pc.pos[1]));
                                cz += d.ps2.pos[2];
                                pz += d.pc.pos[2];
                            }
                            if (!m->wheels.empty())
                            {
                                const float n = float(m->wheels.size());
                                std::snprintf(b, sizeof(b), " | halfTrack console %.2f pc %.2f, halfBase console %.2f pc %.2f, wheelZ console %.2f pc %.2f", cx, px,
                                              cy, py, cz / n, pz / n);
                                out += b;
                            }
                        }
                return reply(out);
            }
            else if (args.rfind("sigs ", 0) == 0)
            {
                // [sa] `moddraw sigs NAME`: per console mesh of that model its signature, hidden flag and the other slots (model:part)
                // with the very same signature (meshes the tag observer cannot tell apart)
                std::string out = "ok";
                if (const std::shared_ptr<Registry> rr = current())
                    for (const auto &m : rr->models)
                        if (m->name == args.substr(5))
                            for (size_t si = 0; si < rr->slots.size(); ++si)
                            {
                                const Slot &sl = rr->slots[si];
                                if (sl.model != m.get())
                                    continue;
                                auto partName = [&](const Slot &x) {
                                    std::string nm = "?";
                                    for (const auto &a : x.model->ps2.atomics)
                                        if (a.geometry == x.geom)
                                            nm = x.model->ps2.frames[size_t(a.frame)].name;
                                    return nm;
                                };
                                char b[96];
                                std::snprintf(b, sizeof(b), " ;; slot %zu %s mesh %d/%d sig %016llx%s same:", si, partName(sl).c_str(), sl.mesh, sl.numMeshes,
                                              static_cast<unsigned long long>(sl.sig), sl.hide ? " HIDE" : "");
                                out += b;
                                const auto range = rr->bySig.equal_range(sl.sig);
                                for (auto it = range.first; it != range.second; ++it)
                                    if (it->second != static_cast<int>(si))
                                    {
                                        const Slot &o = rr->slots[size_t(it->second)];
                                        out += " " + o.model->name + ":" + partName(o) + (o.mesh != sl.mesh ? "(mesh" + std::to_string(o.mesh) + ")" : "");
                                    }
                            }
                return reply(out);
            }
            else if (args.rfind("notes ", 0) == 0)
            {
                // [sa] `moddraw notes NAME`: how the part matching went for that model (which PC part took which console
                // part, which were hidden, kept or not drawn), and the PC / console frame names
                std::string out = "ok";
                if (const std::shared_ptr<Registry> rr = current())
                    for (const auto &m : rr->models)
                        if (m->name == args.substr(6))
                            if (auto l = std::atomic_load(&m->loaded))
                            {
                                for (const auto &n : m->notes)
                                    out += " ;; " + n;
                                for (size_t i = 0; i < m->pc.atomics.size(); ++i)
                                    out += " ;; pcatomic " + m->pc.frames[size_t(m->pc.atomics[i].frame)].name + " tris " +
                                           std::to_string(m->pc.geometries[size_t(m->pc.atomics[i].geometry)].numTriangles);
                                for (size_t i = 0; i < m->pc.atomics.size(); ++i)
                                {
                                    std::string mats;
                                    for (const Material &mt : m->pc.geometries[size_t(m->pc.atomics[i].geometry)].materials)
                                    {
                                        char b[96];
                                        const auto tl = l->textures.find(mt.texture);
                                        std::snprintf(b, sizeof(b), " [%d,%d,%d,%d %s env%d %.2f lum%.2f]", mt.color[0], mt.color[1], mt.color[2], mt.color[3], mt.texture.c_str(), int(mt.envMap), mt.envCoef, tl != l->textures.end() ? tl->second.lum : -1.0f);
                                        mats += b;
                                    }
                                    out += " ;; pcmat " + m->pc.frames[size_t(m->pc.atomics[i].frame)].name + mats;
                                }
                                for (const auto &a : m->ps2.atomics)
                                {
                                    // [sa] WHEELZ: its geometry and rest position (atomics sharing a geometry)
                                    const Mat &L = m->ps2.frames[size_t(a.frame)].ltm;
                                    char b[96];
                                    std::snprintf(b, sizeof(b), " geom %d at %.2f %.2f %.2f", a.geometry, L.pos[0], L.pos[1], L.pos[2]);
                                    out += " ;; ps2atomic " + m->ps2.frames[size_t(a.frame)].name + b;
                                }
                                for (size_t i = 0; i < m->pc.atomics.size(); ++i)
                                {
                                    const Mat &L = m->pc.frames[size_t(m->pc.atomics[i].frame)].ltm;
                                    char b[64];
                                    std::snprintf(b, sizeof(b), " at %.2f %.2f %.2f", L.pos[0], L.pos[1], L.pos[2]);
                                    out += " ;; pcpos " + m->pc.frames[size_t(m->pc.atomics[i].frame)].name + b;
                                }
                            }
                return reply(out);
            }
            else if (onOffAny(args, {
                                        {"chainfix", &g_chainFix}, // [sa] SA_MODDRAW_CHAINFIX
                                        {"secpaint", &g_secPaint}, // [sa] SA_MODDRAW_SECPAINT
                                        {"damok", &g_damOk}, // [sa] SA_MODDRAW_DAMOK (at the next registry)
                                        {"envown", &g_envOwn}, // [sa] SA_MODDRAW_ENVOWN
                                        {"passalpha", &g_passAlpha}, // [sa] SA_MODDRAW_PASSALPHA
                                        {"platetex", &g_plateTex},   // [sa] SA_MODDRAW_PLATETEX
                                        {"dupchain", &g_dupChain}, // [sa] SA_MODDRAW_DUPCHAIN (HDCARS6)
                                        {"leftold", &g_leftOld},   // [sa] SA_MODDRAW_LEFTOLD (FARWHEELS)
                                        {"rearcorona", &g_ownRearCoronas}, // [sa] SA_MODDRAW_REARCORONA (DOUBLELAMPS)
                                        {"hold", &g_hold}, // [sa] SA_MODDRAW_HOLD (CARS8; takes effect at the next mods scan)
                                        {"hotswap", &g_hotSwap}, // [sa] SA_MODDRAW_HOTSWAP (takes effect at the next mods scan)
                                        {"standinhide", &g_standInHide}, // [sa] SA_MODDRAW_STANDINHIDE (CARS8)
                                        {"holdstable", &g_holdStable}, // [sa] SA_MODDRAW_HOLDSTABLE (CARS9; holds made after the switch)
                                        {"framefix", &sa::framefix::g_on}, // [sa] SA_MODDRAW_FRAMEFIX (CARS9; at the next mods scan)
                                        {"framefixpair", &sa::framefix::g_pair}, // [sa] SA_FRAMEFIX_PAIR (FIX2; at the next mods scan)
                                        {"framefixevict", &sa::framefix::g_evict}, // [sa] SA_FRAMEFIX_EVICT (FIX2)
                                        {"framefixwheels", &sa::framefix::g_wheels}, // [sa] SA_FRAMEFIX_WHEELS (WHEELSTALE)
                                        {"framefixrot", &sa::framefix::g_rot}, // [sa] SA_FRAMEFIX_ROT (MODREVERT)
                                        {"newerwait", &g_newerWait}, // [sa] SA_MODDRAW_NEWERWAIT (experiment, off)
                                        {"audit", &g_audit}, // [sa] part audit (HD car flicker)
                                        {"audit display", &g_auditDisplay}, // [sa] audit frames: draw buffer switches / frame numbers
                                    }))
            {
            }
            else if (args == "audit fbp")
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                std::string out = "ok serial=" + std::to_string(g_dispSerial);
                for (const auto &[f, c] : g_fbpLog)
                    out += " " + std::to_string(f) + "@c" + std::to_string(c);
                return reply(out);
            }
            else if (args == "audit chains") // [sa] the last chains: tag(? not found)/counter now:chassis/draws
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                std::string out = "ok";
                for (const AuditChain &c : g_audChains)
                    out += " " + std::to_string(c.tag) + (c.found ? "" : "?") + "/" + std::to_string(c.now) + ":" + std::to_string(c.chassis) + "/" + std::to_string(c.draws);
                return reply(out);
            }
            else if (args == "audit" || args == "audit clear")
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                std::string out = "ok " + auditText("frames", 256 - 3);
                for (const auto &t : g_audLog)
                    out += " ;; " + t;
                if (args == "audit clear")
                {
                    g_audLog.clear();
                    g_audFrames = g_audGapFrames = g_audGaps = g_audCarGaps = g_audWaitGaps = g_audSkips = g_audChassisTwice = 0;
                }
                return reply(out);
            }
            else if (args.rfind("trace", 0) == 0)
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                return reply(takeLog("ok", g_trace, g_traceLeft, args, 6));
            }
            const std::shared_ptr<Registry> r = current();
            size_t ready = 0, failed = 0, peds = 0, pedFallbacks = 0;
            int64_t bytes = 0;
            std::string list;
            if (r)
                for (const auto &m : r->models)
                {
                    const int st = m->state.load();
                    ready += st == 2;
                    failed += st == 3;
                    peds += m->ped.active;
                    pedFallbacks += m->pedFallback.load();
                    if (args == "peds" && m->ped.active)
                        list += " ;; " + m->name + " (" + m->mod + ") state " + std::to_string(st) + ", " + std::to_string(m->pcTris) + " tris, " +
                                std::to_string(m->ped.corrs.size()) + " bone matrices (" + std::to_string(m->ped.remapped) + " PC bones on an ancestor), drawn " +
                                std::to_string(m->pedGood.load()) + ", bad palette " + std::to_string(m->pedBad.load()) + (m->pedFallback ? ", DISC PED" : "");
                    if (auto l = std::atomic_load(&m->loaded))
                    {
                        bytes += l->bytes;
                        if (args == "models")
                            list += " ;; " + m->name + " (" + m->mod + ") " + std::to_string(m->pcTris) + " tris " + std::to_string(l->bytes >> 20) + " MB";
                    }
                }
            char buf[800];
            std::snprintf(buf, sizeof(buf),
                          "ok %s models=%zu loaded=%zu failed=%zu loaded_mb=%.1f tex_mb=%.1f meshes=%zu gen=%llu build_ms=%lld swaps=%llu loads=%llu "
                          "load_ms_avg=%.0f load_ms_max=%lld evictions=%llu calls=%llu marked=%llu hidden=%llu not_ready=%llu atomics=%llu draws=%llu "
                          "env_draws=%llu placed=%llu unplaced=%llu missing=%llu other_prog=%llu scale=%.4f env=%s %.2f hide=%s lod=%s lod_k=%.4f lod_near=%.1f lod_seen=%llu lod_skipped=%llu shared=\"%s\"",
                          g_enabled ? "on" : "off", r ? r->models.size() : 0, ready, failed, bytes / 1048576.0, g_texBytes.load() / 1048576.0,
                          r ? r->slots.size() : 0, (unsigned long long)(r ? r->modsGen : 0), (long long)(r ? r->buildMs : 0),
                          ull(g_swaps), ull(g_loads),
                          g_loads.load() ? double(g_loadMsTotal.load()) / double(g_loads.load()) : 0.0, (long long)g_loadMsMax.load(),
                          ull(g_evictions), ull(g_calls), ull(g_marked),
                          ull(g_hidden), ull(g_notReady), ull(g_atomicsDrawn),
                          ull(g_meshDraws), ull(g_envDraws), ull(g_placed),
                          ull(g_unplaced), ull(g_missingLoad),
                          ull(g_otherProg), g_scale.load(), g_env ? "on" : "off", g_envStrength.load(), g_hide ? "on" : "off",
                          g_lod ? "on" : "off", g_lodK.load(), g_lodNear.load(), ull(g_lodSeen),
                          ull(g_lodSkipped),
                          [] { std::lock_guard<std::mutex> lock(g_sharedMutex); return g_sharedNote; }().c_str());
            std::string out = buf + list;
            {
                const GSHwHostTexStats hs = gsHwHostTextureStats();
                {
                    std::vector<int32_t> l;
                    {
                        std::lock_guard<std::mutex> lk(g_latMutex);
                        l = g_latMs;
                    }
                    std::sort(l.begin(), l.end());
                    char lb[160];
                    std::snprintf(lb, sizeof(lb), " workers=%d ready_ms=%zu/p50=%d/p95=%d/max=%d", g_workers, l.size(), l.empty() ? 0 : l[l.size() / 2],
                                  l.empty() ? 0 : l[l.size() * 95 / 100], l.empty() ? 0 : l.back());
                    out += lb;
                }
                char hb[300];
                std::snprintf(hb, sizeof(hb), " budget_mb=%lld host_tex=%llu host_tex_cpu_mb=%.1f host_tex_dropped=%llu host_tex_dropped_mb=%.1f reloads_asked=%llu reloads_done=%llu reloads_failed=%llu reloads_mismatch=%llu",
                              (long long)(g_budgetBytes >> 20), (unsigned long long)hs.textures, hs.cpuBytes / 1048576.0, (unsigned long long)hs.droppedTextures,
                              hs.droppedBytesTotal / 1048576.0, (unsigned long long)hs.reloadsAsked, ull(g_reloadsDone),
                              ull(g_reloadsFailed), ull(g_reloadsMismatch));
                out += hb;
                out += " tex_shared=" + std::to_string(g_dictTexShared.load()) + " tex_made=" + std::to_string(g_dictTexMade.load()); // [sa] COPLAND (g_dictTex)
            }
            {
                char pb[160];
                {
                    uint64_t rr = 0, sa = 0, sz = 0;
                    uint64_t tr = 0, tc = 0;
                    GS::context1Stats(rr, sa, sz, &tr, &tc);
                    char rb[256];
                    std::snprintf(rb, sizeof(rb), " texfix=%s tex_restores=%llu tex_changed=%llu", g_texFix ? "on" : "off", (unsigned long long)tr, (unsigned long long)tc);
                    out += rb;
                    std::snprintf(rb, sizeof(rb), " regfix=%s primfix=%s regs_restored=%llu regs_stale_alpha=%llu regs_stale_zbuf=%llu", g_regFix ? "on" : "off", g_primFix ? "on" : "off",
                                  (unsigned long long)rr, (unsigned long long)sa, (unsigned long long)sz);
                    out += rb;
                    std::snprintf(rb, sizeof(rb), " envdecal=%s env_decal_draws=%llu", g_envDecal ? "on" : "off", ull(g_envDecalDraws)); // [sa] DOORS
                    out += rb;
                    std::snprintf(rb, sizeof(rb), " zwrite=%s parts_nozwrite=%llu zbuf_kept_nowrite=%llu", g_zwrite ? "on" : "off", ull(g_partsNoZWrite), (unsigned long long)GS::context1KeptNoZWrite()); // [sa] DOORSEE
                    out += rb;
                    std::snprintf(rb, sizeof(rb), " ztest=%s ztest_kept_off=%llu", g_ztest ? "on" : "off", (unsigned long long)GS::context1KeptNoZTest()); // [sa] WHEELZ
                    out += rb;
                }
                std::snprintf(pb, sizeof(pb), " peds=%zu ped_draws=%llu ped_bad=%llu ped_fallbacks=%zu peds_on=%s", peds, ull(g_pedDraws),
                              ull(g_pedBadPalette), pedFallbacks, g_peds ? "on" : "off");
                out += pb;
            }
            {
                char vb[256];
                std::snprintf(vb, sizeof(vb), " wheelpc=%s wheelpc_draws=%llu lamp_draws=%llu glow_draws=%llu steer_draws=%llu retargeted=%llu recent_placed=%llu cutprog=%s",
                              g_wheelPc.load() ? "on" : "off", ull(g_wheelPcDraws),
                              ull(g_lampDraws), ull(g_glowDraws), ull(g_steerDraws),
                              ull(g_retargeted), ull(g_recentPlaced), g_cutProg ? "on" : "off");
                out += vb;
                std::snprintf(vb, sizeof(vb), " cutcar=%s cut_aliases=%llu", g_cutCar.load() ? "on" : "off", ull(g_cutAliases)); // [sa] CUTCAR
                out += vb;
                std::snprintf(vb, sizeof(vb), " multiwheel=%s multiwheel_skips=%llu", g_multiWheel.load() ? "on" : "off",
                              ull(g_multiWheelSkips));
                out += vb;
                std::snprintf(vb, sizeof(vb), " bogies=%s bogie_rear_draws=%llu", g_bogies.load() ? "on" : "off", ull(g_bogieRearDraws)); // [sa] WHEELZ
                out += vb;
            }
            {
                char ib[360];
                std::snprintf(ib, sizeof(ib),
                              " carid=%s id_same=%llu id_changed=%llu id_no_pc=%llu id_unresolved=%llu id_mismatch=%llu id_index_rebuilds=%llu id_checked=%llu wrong_model_parts=%llu veh_model_rejects=%llu knee_draws=%llu",
                              g_carId ? "on" : "off", ull(g_idResolved), ull(g_idChanged),
                              ull(g_idNoPc), ull(g_idUnresolved), ull(g_idMismatch),
                              ull(g_idRebuilds), ull(g_idChecked), ull(g_wrongModel), (unsigned long long)vehfeat::modelRejects(), ull(g_kneeDraws));
                out += ib;
                std::snprintf(ib, sizeof(ib), " idresign=%s id_resigned=%llu id_resign_none=%llu idhide=%s id_hidden=%llu", g_idResign ? "on" : "off",
                              ull(g_idResigned), ull(g_idResignNone), g_idHide ? "on" : "off",
                              ull(g_idHidden));
                out += ib; // [sa] HDCARS5
                std::snprintf(ib, sizeof(ib), " kick_views=%llu (%llu at the queue) view_us=%.1f view_us_max=%.1f", ull(g_views), ull(g_viewsQueued),
                              g_views ? double(g_viewNs) / 1000.0 / double(g_views) : 0.0, double(g_viewNsMax) / 1000.0);
                out += ib;
                std::snprintf(ib, sizeof(ib), " cachedata=%s cache_data_miss=%llu", g_cacheData ? "on" : "off", ull(g_cacheDataMiss));
                out += ib; // [sa] BOATLAND
                {
                    std::lock_guard<std::mutex> lock(g_plateMutex);
                    std::snprintf(ib, sizeof(ib), " platetex=%s plate_draws=%llu plates_made=%llu plates_held=%zu plate_bad=%llu", g_plateTex ? "on" : "off",
                                  ull(g_plateDraws), ull(g_plateMade), g_plates.size(), ull(g_plateBad));
                }
                out += ib; // [sa] PLATETEX
                std::snprintf(ib, sizeof(ib), " paintmem=%s paint_missing=%llu paint_filled=%llu", g_paintMem ? "on" : "off",
                              ull(g_paintMissing), ull(g_paintFilled));
                out += ib;
                std::snprintf(ib, sizeof(ib), " carlit=%s carshine=%s shine_parts=%llu shine_env_draws=%llu shine_spec_draws=%llu shine_spec_verts=%llu specfar=%.0f lightfold=%s lights_folded=%llu",
                              g_carLit ? "on" : "off", g_carShine ? "on" : "off", ull(g_shineParts), ull(g_shineEnvDraws), ull(g_shineSpecDraws), ull(g_shineSpecVerts),
                              double(g_specFar.load()), g_lightFold ? "on" : "off", ull(g_lightsFolded));
                out += ib; // [sa] CARSHINE / CARLIGHTS
                out += g_carParts ? " carparts=on" : " carparts=off"; // [sa] CARPARTS
                out += std::string(" secpaint=") + (g_secPaint ? "on" : "off") + " sec_painted=" + std::to_string(g_secPainted.load()); // [sa] SECPAINT
            }
            {
                char cb[200]; // [sa] chainfix
                std::snprintf(cb, sizeof(cb), " chainfix=%s cut_atomics=%llu cut_joined=%llu cut_broken=%llu leftover_flushes=%llu late_recent=%llu newer_parts=%llu newerwait=%s",
                              g_chainFix ? "on" : "off", ull(g_cutAtomics), ull(g_cutJoined),
                              ull(g_cutBroken), ull(g_leftoverFlushes), ull(g_lateRecent),
                              ull(g_newerParts), g_newerWait ? "on" : "off");
                out += cb;
                out += " " + auditText("audit_frames", 200 - 1); // [sa] part audit
            }
            {
                // [sa] dupchain (HDCARS6)
                out += std::string(" dupchain=") + (g_dupChain ? "on" : "off");
                out += std::string(" rearcorona=") + (g_ownRearCoronas ? "on" : "off") + " rear_coronas_dropped=" + std::to_string(g_rearCoronasDropped.load());
                const char *dupNames[kDupKinds] = {"dup_same", "dup_cross", "dup_cross_hash"};
                for (int k = 0; k < kDupKinds; ++k)
                    out += std::string(" ") + dupNames[k] + "=" + std::to_string(g_dupCount[k].load());
            }
            {
                // [sa] CARS8 resident hold / stand-in hide
                const std::shared_ptr<Registry> hr = current();
                out += std::string(" hold=") + (g_hold ? "on" : "off") + " held=" + std::to_string(hr ? hr->holds.size() : 0) + " holds_made=" + std::to_string(g_holdsMade.load()) +
                       " holds_released=" + std::to_string(g_holdsReleased.load()) + " hotswap=" + (g_hotSwap ? "on" : "off") + " standinhide=" + (g_standInHide ? "on" : "off") +
                       " standin_hidden=" + std::to_string(g_standInHidden.load()) + " holdstable=" + (g_holdStable ? "on" : "off") + sa::framefix::moddrawFields();
                if (hr)
                    for (const Registry::Hold &h : hr->holds)
                        out += " held:" + h.name + (h.discRef ? "(disc_ref)" : h.suppress ? "(console)" : "(old_pc)");
            }
            if (args == "progs") // [sa] the atomics drawn since the first call, by VU1 program (prog1 ce54, prog2 da89, prog3 dd4c,
            {                    // prog4 the cutscene object program 1173, else its word at 0x1038) and model
                g_progStats = true;
                std::lock_guard<std::mutex> lock(g_statMutex);
                for (const auto &[k, n] : g_otherProgs)
                    out += " ;; " + k + " " + std::to_string(n);
            }
            if (args == "colours")
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                for (const auto &[tag, c] : g_lastTagColours)
                {
                    char t[96];
                    std::snprintf(t, sizeof(t), " ;; tag %06x -> %.3f %.3f %.3f %.3f", tag, c[0], c[1], c[2], c[3]);
                    out += t;
                }
            }
            reply(out);
        });
        // [sa] worldobj [on|off|list|trace N]: PC models of map objects / buildings (counters; `list`: each matched model with its
        // state, console meshes, triangles, draws by the building programs / others and the last program; `trace N`: the
        // game's data of the next N world objects drawn, returned by the next call)
        ps2control::addCommand("worldobj", [](const std::string &args, ps2control::Reply reply) {
            if (args == "off" || args == "on")
                g_world = args == "on";
            std::string out = "ok";
            if (args.rfind("trace", 0) == 0)
            {
                std::lock_guard<std::mutex> lock(g_statMutex);
                return reply(takeLog(out, g_worldTrace, g_worldTraceLeft, args, 6));
            }
            const std::shared_ptr<Registry> r = current();
            size_t models = 0, ready = 0, slots = 0;
            std::string list;
            if (r)
                for (const auto &m : r->models)
                {
                    if (!m->world)
                        continue;
                    ++models;
                    ready += m->state.load() == 2;
                    slots += m->slots.size();
                    if (args == "list")
                    {
                        static const char *kState[] = {"not loaded", "loading", "ready", "failed"};
                        const int st = std::clamp(m->state.load(), 0, 3);
                        list += " ;; " + m->name + " (" + m->mod + ") " + kState[st] + ", " + std::to_string(m->slots.size()) + " console meshes, triangles " +
                                std::to_string(m->ps2Tris) + " -> " + std::to_string(m->pcTris) + ", drawn " + std::to_string(m->worldDraws.load()) +
                                " (other programs " + std::to_string(m->otherDraws.load()) + ", last program " + std::to_string(m->lastProg.load()) + ")";
                    }
                }
            char buf[400];
            std::snprintf(buf, sizeof(buf), " %s models=%zu ready=%zu console_meshes=%zu marked=%llu atomics=%llu meshes=%llu uploads=%llu other_prog=%llu",
                          g_world ? "on" : "off", models, ready, slots, ull(g_worldMarked), ull(g_worldAtomics),
                          ull(g_worldMeshes), ull(g_worldUploads), ull(g_worldOtherProg));
            reply(out + buf + list);
        });
    }
}
