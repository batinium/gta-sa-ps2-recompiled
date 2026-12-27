// See swap.h.
#include "swap.h"

#include "rhi/rhi.h" // maxTextureSide
#include "runtime/gs/gs_backend.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/gs/gs_hw_host.h" // gsHwHostTextureReady, kGsNativeNearerSlot
#include "util/bytes.h"
#include "util/clock.h"
#include "util/env.h"
#include "util/strfmt.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace core::modelswap
{
    namespace
    {
        // the RenderWare chunks that hold others on the way to a geometry's Native Data PLG
        bool holdsOthers(uint32_t type) { return type == 0x10u || type == 0x1Au || type == 0x0Fu || type == 0x03u || type == 0x510u; }

        void eachNative(const uint8_t *p, size_t size, uint32_t parent, std::vector<std::pair<const uint8_t *, size_t>> &out, int depth)
        {
            for (size_t at = 0; at + 12 <= size && depth < 8;)
            {
                const uint32_t type = sa_util::le32(p + at), bytes = sa_util::le32(p + at + 4);
                if (bytes > size - at - 12)
                    return;
                if (parent == 0x510u && type == 0x01u)
                    out.emplace_back(p + at + 12, bytes);
                else if (holdsOthers(type))
                    eachNative(p + at + 12, bytes, type, out, depth + 1);
                at += 12 + size_t{bytes};
            }
        }

        // the VIF stream a mesh packet sends: each DMA tag's two VIF codes, then its data (after the tag, or at a REF's offset)
        std::vector<uint8_t> vifStream(const uint8_t *pkt, size_t size)
        {
            std::vector<uint8_t> s;
            for (size_t at = 0; at + 16 <= size;)
            {
                const uint32_t lo = sa_util::le32(pkt + at), addr = sa_util::le32(pkt + at + 4), id = lo >> 28 & 7u, qwc = lo & 0xFFFFu;
                s.insert(s.end(), pkt + at + 8, pkt + at + 16);
                const size_t n = size_t{qwc} * 16u;
                if (id == 3u)
                {
                    if (size_t{addr} * 16u + n > size)
                        break;
                    s.insert(s.end(), pkt + size_t{addr} * 16u, pkt + size_t{addr} * 16u + n);
                    at += 16;
                }
                else if (id == 1u || id == 6u)
                {
                    if (at + 16 + n > size)
                        break;
                    s.insert(s.end(), pkt + at + 16, pkt + at + 16 + n);
                    if (id == 6u)
                        break;
                    at += 16 + n;
                }
                else
                    break;
            }
            return s;
        }

        // the bytes of an UNPACK's data, and of what follows any other VIF code
        size_t unpackBytes(uint32_t cmd, uint32_t n)
        {
            const uint32_t parts = (cmd >> 2 & 3u) + 1u, vl = cmd & 3u, bits = parts == 4u && vl == 3u ? 16u : (32u >> vl) * parts;
            return (size_t{bits} * n + 31u) / 32u * 4u;
        }
        size_t otherBytes(uint32_t cmd, uint32_t num, uint32_t imm)
        {
            switch (cmd)
            {
            case 0x20: return 4;                                                    // STMASK
            case 0x30: case 0x31: return 16;                                        // STROW / STCOL
            case 0x4A: return size_t{num ? num : 256u} * 8u;                        // MPG
            case 0x50: case 0x51: return size_t{imm ? imm : 65536u} * 16u;          // DIRECT(HL)
            default: return 0;
            }
        }

        // the VIF stream of each of the file's meshes
        void eachMesh(const uint8_t *file, size_t size, const std::function<void(const std::vector<uint8_t> &)> &mesh)
        {
            std::vector<std::pair<const uint8_t *, size_t>> natives;
            eachNative(file, size, 0, natives, 0);
            for (const auto &[p, n] : natives)
            {
                if (n < 4 || sa_util::le32(p) != 4u) // the PS2's platform number
                    continue;
                for (size_t at = 4; at + 8 <= n;)
                {
                    const uint32_t bytes = sa_util::le32(p + at);
                    if (bytes > n - at - 8)
                        break;
                    mesh(vifStream(p + at + 8, bytes));
                    at += 8 + size_t{bytes};
                }
            }
        }

        // the key of the stream's first UNPACK before its first MSCAL; false when there is none
        bool firstKey(const std::vector<uint8_t> &s, uint64_t &key)
        {
            for (size_t i = 0; i + 4 <= s.size();)
            {
                const uint32_t code = sa_util::le32(s.data() + i), cmd = code >> 24 & 0x7Fu, num = code >> 16 & 0xFFu, imm = code & 0xFFFFu;
                i += 4;
                if ((cmd & 0x60u) == 0x60u)
                {
                    const uint32_t vn = cmd >> 2 & 3u, vl = cmd & 3u, n = num ? num : 256u, parts = vn + 1u;
                    const size_t bytes = (size_t{32u >> vl} * parts * n + 31u) / 32u * 4u;
                    if (i + bytes > s.size() || parts < 3u || vl == 3u)
                        return false;
                    const bool unsignedValues = (imm >> 14 & 1u) != 0u;
                    key = kKeyStart;
                    for (uint32_t v = 0; v < n; ++v)
                        for (uint32_t lane = 0; lane < 3u; ++lane)
                        {
                            const size_t k = size_t{v} * parts + lane;
                            uint32_t w;
                            if (vl == 0u)
                                w = sa_util::le32(s.data() + i + k * 4u);
                            else if (vl == 1u)
                            {
                                uint16_t h;
                                std::memcpy(&h, s.data() + i + k * 2u, 2);
                                w = unsignedValues ? h : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(h)));
                            }
                            else
                            {
                                const uint8_t b = s[i + k];
                                w = unsignedValues ? b : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(b)));
                            }
                            key = keyStep(key, w);
                        }
                    return true;
                }
                if (cmd == 0x14u || cmd == 0x15u || cmd == 0x17u) // a program started without positions
                    return false;
                i += otherBytes(cmd, num, imm);
            }
            return false;
        }

        enum State : int { Idle, Loading, Ready, Failed };
        constexpr int kHolders = 8;
        struct Entry
        {
            std::string name;
            Loader load;
            std::atomic<int> state{Idle};
            std::atomic<bool> off{false};   // setOne
            std::atomic<bool> again{false}; // loadAgain() came while it was loading
            std::shared_ptr<const HostModel> model;
            std::atomic<uint64_t> drawn{0};
            float lo[3] = {}, hi[3] = {}; // the host model's box (set on the loading thread before it is Ready)
            // a host model that holds covered ones: its last draw, the inverse of its window matrix then (the drawing thread's)
            int64_t drawnAt = 0;
            double unwindow[16] = {};
            // a covered console model (addCovered): the host models that hold it, set on the loading thread
            bool covered = false;
            std::atomic<Entry *> heldBy[kHolders] = {};
            std::atomic<int> holders{0};
        };
        struct Key // a mesh of a console model whose first batch has this key: the model, the mesh's place in it (0: the first)
        {
            Entry *entry;
            uint32_t index;
        };
        std::vector<std::unique_ptr<Entry>> g_entries;
        // Made before the game draws, read only after. Models with the same geometry share keys (a lamp _ON / _OFF, day and night
        // screens, NOGO_ / WALKABLE_ pairs): every model that has a key is kept, in the order they were added (findBatch picks)
        std::unordered_map<uint64_t, std::vector<Key>> g_keys;
        std::unordered_map<std::string, Entry *> g_coveredByName; // the same
        std::mutex g_pictureLock;
        std::unordered_map<uint64_t, uint64_t> g_pictureBytes; // of each picture uploadPicture made
        std::atomic<uint64_t> g_textureId{1}, g_textureBytes{0}, g_left{0}, g_waitedMs{0};
        std::atomic<bool> g_on{true}, g_covering{true}, g_nights{true};
        std::atomic<float> g_decalNearer{0.0f}, g_blendNearer{0.0f}; // setDecalNearer
        // findBatch on a shared key: a model's first mesh taken over another's later one (it vanished before), a model's later
        // mesh taken as its own (another model's PC model or its leaving out before), two firsts (the first model added wins)
        std::atomic<uint64_t> g_sharedFirst{0}, g_sharedLater{0}, g_sharedBoth{0};
        std::atomic<bool> g_byModel{true}; // setKeysByModel: off, one model a key, the first added (as before)

        // a covered console model is left out while a host model that holds it was drawn this long ago at most (a frame or two:
        // its window matrix is then the same camera's) and its origin lies inside that model's box, give or take kHeldRoom
        constexpr int64_t kHeldMs = 100;
        constexpr float kHeldRoom = 1.0f;

        // the inverse of a 4 x 4 matrix (false: none)
        bool invert(const float *m, double *out)
        {
            double a[4][8];
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 8; ++c)
                    a[r][c] = c < 4 ? double(m[r * 4 + c]) : (c - 4 == r ? 1.0 : 0.0);
            for (int c = 0; c < 4; ++c)
            {
                int pivot = c;
                for (int r = c + 1; r < 4; ++r)
                    if (std::abs(a[r][c]) > std::abs(a[pivot][c]))
                        pivot = r;
                if (std::abs(a[pivot][c]) < 1e-30)
                    return false;
                std::swap(a[c], a[pivot]);
                const double d = a[c][c];
                for (double &v : a[c])
                    v /= d;
                for (int r = 0; r < 4; ++r)
                    if (r != c && a[r][c] != 0.0)
                    {
                        const double f = a[r][c];
                        for (int k = 0; k < 8; ++k)
                            a[r][k] -= f * a[c][k];
                    }
            }
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    out[r * 4 + c] = a[r][c + 4];
            return true;
        }

        // does the origin of the model drawn with `window` lie inside `holder`'s box? (window = W_c, the holder's W_h: the point
        // [0 0 0 1] W_c W_h^-1 in the holder's space; the camera parts cancel)
        bool originInside(const Entry &holder, const float *window)
        {
            double q[4];
            for (int c = 0; c < 4; ++c)
                q[c] = window[12] * holder.unwindow[c] + window[13] * holder.unwindow[4 + c] + window[14] * holder.unwindow[8 + c] +
                       window[15] * holder.unwindow[12 + c];
            if (std::abs(q[3]) < 1e-12)
                return false;
            for (int i = 0; i < 3; ++i)
            {
                const double v = q[i] / q[3];
                if (v < holder.lo[i] - kHeldRoom || v > holder.hi[i] + kHeldRoom)
                    return false;
            }
            return true;
        }

        // a host model just loaded: the covered console models it holds learn of it
        void linkHolds(Entry &holder)
        {
            for (const std::string &name : holder.model->holds)
            {
                const auto it = g_coveredByName.find(name);
                if (it == g_coveredByName.end())
                    continue;
                Entry &c = *it->second;
                const int n = c.holders.load(std::memory_order_relaxed);
                bool known = false;
                for (int i = 0; i < n; ++i)
                    known = known || c.heldBy[i].load(std::memory_order_relaxed) == &holder;
                if (known || n >= kHolders)
                    continue;
                c.heldBy[n].store(&holder, std::memory_order_relaxed);
                c.holders.store(n + 1, std::memory_order_release); // only the loading thread writes
            }
        }

        // models loadAgain() put aside: the renderer may still have draws of them (the loading thread's)
        std::vector<std::pair<int64_t, std::shared_ptr<const HostModel>>> g_retired;
        constexpr int64_t kRetiredMs = 2000;

        // loadAgain() came while the model was loading: from the start, when it is asked for next
        void onceMore(Entry &e)
        {
            int now = e.state.load(std::memory_order_acquire);
            if ((now == Ready || now == Failed) && e.again.exchange(false))
                e.state.compare_exchange_strong(now, Idle);
        }

        void loadNow(Entry *e)
        {
            while (!g_retired.empty() && sa_clock::nowMs() - g_retired.front().first > kRetiredMs)
                g_retired.erase(g_retired.begin());
            std::string why;
            std::shared_ptr<const HostModel> m = loadCatching(e->load, why); // cannot be read or does not fit: the console model stays
            if (e->model)
                g_retired.emplace_back(sa_clock::nowMs(), std::move(e->model));
            if (m && !m->meshes.empty())
            {
                e->model = std::move(m);
                for (int i = 0; i < 3; ++i)
                    e->lo[i] = 1e30f, e->hi[i] = -1e30f;
                for (const HostMesh &mesh : e->model->meshes)
                    for (const Vertex &v : mesh.strip)
                        for (int i = 0; i < 3; ++i)
                            e->lo[i] = std::min(e->lo[i], v.pos[i]), e->hi[i] = std::max(e->hi[i], v.pos[i]);
                // The renderer makes the GPU copies of its pictures as they are registered (gs_hw_host.h gsHwHostTextureReady): the
                // console model stays until they are made, so the first frame that draws this one does not wait for them (a
                // hitch while walking past a model with hundreds of MB of pictures). SA_MODELS_TEXTURES_FIRST=0: as before
                static const bool texturesFirst = sa_env::defaultOn("SA_MODELS_TEXTURES_FIRST");
                const int64_t waitFrom = sa_clock::nowMs();
                if (texturesFirst)
                    for (const HostMesh &mesh : e->model->meshes)
                        if (mesh.texture)
                            gsHwHostTextureReady(mesh.texture, 5000);
                g_waitedMs.fetch_add(static_cast<uint64_t>(sa_clock::nowMs() - waitFrom), std::memory_order_relaxed);
                linkHolds(*e);
                e->state.store(Ready, std::memory_order_release);
                std::fprintf(stderr, "[models] %s: %zu meshes, %zu KB of pictures\n", e->name.c_str(), e->model->meshes.size(), e->model->textureBytes >> 10);
            }
            else
            {
                e->state.store(Failed, std::memory_order_release);
                std::fprintf(stderr, "[models] %s: not used (%s)\n", e->name.c_str(), why.empty() ? "nothing to draw" : why.c_str());
            }
            onceMore(*e);
        }

        void startLoading(Entry &e)
        {
            int idle = Idle;
            if (e.state.compare_exchange_strong(idle, Loading))
                runOnLoadingThread([&e] { loadNow(&e); });
        }
    }

    void releasePictures(const std::vector<uint64_t> &keys)
    {
        if (keys.empty())
            return;
        gsHwReleaseHost(keys, {});
        std::lock_guard<std::mutex> hold(g_pictureLock);
        for (const uint64_t key : keys)
            if (const auto it = g_pictureBytes.find(key); it != g_pictureBytes.end())
            {
                g_textureBytes -= it->second;
                g_pictureBytes.erase(it);
            }
    }

    void loadAgain(const std::function<bool(const std::string &name)> &which)
    {
        for (const auto &e : g_entries)
        {
            if (e->covered || e->state.load(std::memory_order_acquire) == Idle || !which(e->name))
                continue;
            e->again = true;
            onceMore(*e); // still loading: loadNow does it
        }
    }

    void runOnLoadingThread(std::function<void()> job)
    {
        static std::mutex lock;
        static std::condition_variable wake;
        static std::deque<std::function<void()>> queue;
        static bool worker = false;
        std::lock_guard<std::mutex> hold(lock);
        if (!worker)
        {
            std::thread([] {
                for (;;)
                {
                    std::function<void()> next;
                    {
                        std::unique_lock<std::mutex> wait(lock);
                        wake.wait(wait, [] { return !queue.empty(); });
                        next = std::move(queue.front());
                        queue.pop_front();
                    }
                    next();
                }
            }).detach();
            worker = true;
        }
        queue.push_back(std::move(job));
        wake.notify_one();
    }

    std::vector<uint64_t> firstBatchKeys(const uint8_t *file, size_t size)
    {
        std::vector<uint64_t> keys;
        eachMesh(file, size, [&keys](const std::vector<uint8_t> &stream) {
            if (uint64_t key; firstKey(stream, key))
                keys.push_back(key);
        });
        return keys;
    }

    uint64_t uploadPicture(core::rw::teximage::Image image, uint32_t side)
    {
        uint32_t w = image.width, h = image.height;
        core::rw::teximage::fitSide(w, h, image.rgba, side ? std::min(side, rhi::maxTextureSide()) : rhi::maxTextureSide());
        for (uint32_t &v : image.rgba) // alpha into the PS2's 0..128
            v = (v & 0x00FFFFFFu) | (((v >> 24) * 128u + 127u) / 255u) << 24;
        auto pixels = std::make_shared<std::vector<uint32_t>>(std::move(image.rgba));
        auto mips = std::make_shared<std::vector<uint32_t>>();
        gsHwBuildMipChain(*pixels, w, h, *mips);
        const uint64_t key = 0xF2F7ull << 48 | g_textureId.fetch_add(1);
        const uint64_t bytes = (pixels->size() + mips->size()) * 4u;
        g_textureBytes += bytes;
        {
            std::lock_guard<std::mutex> hold(g_pictureLock);
            g_pictureBytes[key] = bytes;
        }
        gsHwRegisterHostTextureMips(key, w, h, std::move(pixels), std::move(mips));
        return key;
    }

    std::vector<DiscVertex> dayAndNight(const uint8_t *file, size_t size)
    {
        std::vector<DiscVertex> out;
        eachMesh(file, size, [&out](const std::vector<uint8_t> &s) {
            const uint8_t *place = nullptr, *day = nullptr;
            uint32_t places = 0, days = 0;
            for (size_t i = 0; i + 4 <= s.size();)
            {
                const uint32_t code = sa_util::le32(s.data() + i), cmd = code >> 24 & 0x7Fu, num = code >> 16 & 0xFFu, imm = code & 0xFFFFu;
                i += 4;
                if ((cmd & 0x60u) == 0x60u)
                {
                    const uint32_t n = num ? num : 256u, format = cmd & 0xFu, to = imm & 0x3FFu;
                    const size_t bytes = unpackBytes(cmd, n);
                    if (i + bytes > s.size())
                        return;
                    if (format == 0x9u && to == 0u) // V3-16
                        place = s.data() + i, places = n, days = 0;
                    else if (format == 0xFu && to == 2u) // V4-5
                        day = s.data() + i, days = n;
                    else if (format == 0xFu && to == 3u && places == n && days == n)
                        for (uint32_t v = 0; v < n; ++v)
                        {
                            DiscVertex d;
                            const uint32_t a = sa_util::le16(day + v * 2u), b = sa_util::le16(s.data() + i + v * 2u);
                            for (uint32_t lane = 0; lane < 3u; ++lane)
                            {
                                d.pos[lane] = static_cast<float>(static_cast<int16_t>(sa_util::le16(place + (v * 3u + lane) * 2u))) * 0.0078125f;
                                d.day[lane] = static_cast<uint8_t>((a >> (5u * lane) & 31u) << 3);
                                d.night[lane] = static_cast<uint8_t>((b >> (5u * lane) & 31u) << 3);
                            }
                            out.push_back(d);
                        }
                    i += bytes;
                    continue;
                }
                i += otherBytes(cmd, num, imm);
            }
        });
        return out;
    }

    void nightsOrder(std::vector<DiscVertex> &disc)
    {
        std::sort(disc.begin(), disc.end(), [](const DiscVertex &a, const DiscVertex &b) { return a.pos[0] < b.pos[0]; });
    }

    namespace
    {
        // The console model's vertex nearest to the host mesh's vertex `i` (`disc` in nightsOrder), none within kOwn units: nullptr (a part
        // of another model that was joined into this one). Two walls meet in one point with a colour each: of the vertices as near as
        // the nearest (kSame) the one whose colour by day is the most like the host's is taken
        const DiscVertex *nearestTo(const nif::Mesh &mesh, size_t i, const std::vector<DiscVertex> &disc)
        {
            constexpr float kOwn = 5.0f, kSame = 0.05f;
            const float *p = &mesh.positions[i * 3u];
            const uint32_t c = mesh.colours[i];
            float nearest = kOwn, bestApart = 0.0f;
            const DiscVertex *best = nullptr;
            const auto look = [&](const DiscVertex &d) {
                const float x = d.pos[0] - p[0], y = d.pos[1] - p[1], z = d.pos[2] - p[2], far = std::sqrt(x * x + y * y + z * z);
                if (far > nearest + kSame)
                    return;
                float apart = 0.0f;
                for (int lane = 0; lane < 3; ++lane)
                    apart += std::abs(static_cast<float>(d.day[lane]) - static_cast<float>(c >> (8 * lane) & 0xFFu));
                if (far < nearest - kSame || !best || apart < bestApart)
                    best = &d, bestApart = apart;
                nearest = std::min(nearest, far);
            };
            const auto from = std::lower_bound(disc.begin(), disc.end(), p[0], [](const DiscVertex &d, float x) { return d.pos[0] < x; });
            for (auto up = from; up != disc.end() && up->pos[0] - p[0] <= nearest + kSame; ++up)
                look(*up);
            for (auto down = from; down != disc.begin() && p[0] - (down - 1)->pos[0] <= nearest + kSame; --down)
                look(*(down - 1));
            return best;
        }
        uint32_t packed(const uint8_t *c) { return c[0] | static_cast<uint32_t>(c[1]) << 8 | static_cast<uint32_t>(c[2]) << 16; }
    }

    std::vector<uint32_t> nightsOf(const nif::Mesh &mesh, const std::vector<DiscVertex> &disc)
    {
        if (disc.empty())
            return {};
        std::vector<uint32_t> out(mesh.colours.size());
        double days[3] = {}, darks[3] = {}; // of the whole model, for a vertex with none near
        for (const DiscVertex &d : disc)
            for (int lane = 0; lane < 3; ++lane)
                days[lane] += d.day[lane], darks[lane] += d.night[lane];
        for (size_t i = 0; i < out.size(); ++i)
        {
            const DiscVertex *const best = nearestTo(mesh, i, disc);
            for (int lane = 0; lane < 3; ++lane)
            {
                const float times = best ? (static_cast<float>(best->night[lane]) + 0.5f) / (static_cast<float>(best->day[lane]) + 0.5f)
                                         : static_cast<float>((darks[lane] + 1.0) / (days[lane] + 1.0));
                out[i] |= static_cast<uint32_t>(std::min(255.0f, static_cast<float>(mesh.colours[i] >> (8 * lane) & 0xFFu) * times)) << (8 * lane);
            }
        }
        return out;
    }

    std::vector<uint32_t> ownLights(nif::Mesh &mesh, const std::vector<DiscVertex> &disc)
    {
        if (disc.empty())
            return {};
        std::vector<uint32_t> out(mesh.colours);
        for (size_t i = 0; i < out.size(); ++i)
            if (const DiscVertex *const best = nearestTo(mesh, i, disc))
            {
                mesh.colours[i] = (mesh.colours[i] & 0xFF000000u) | packed(best->day);
                out[i] = packed(best->night);
            }
        return out;
    }

    HostMesh meshOf(const nif::Mesh &mesh, uint64_t texture, float colourScale, const std::vector<uint32_t> &nights)
    {
        HostMesh out;
        out.texture = texture;
        out.blend = mesh.blend;
        out.cutout = mesh.alphaTest;
        const auto vertex = [&](uint32_t i) {
            Vertex v{};
            std::copy_n(&mesh.positions[size_t{i} * 3u], 3, v.pos);
            v.uv[0] = mesh.uvs[size_t{i} * 2u], v.uv[1] = mesh.uvs[size_t{i} * 2u + 1u], v.uv[2] = 1.0f;
            const uint32_t c = mesh.colours[i];
            for (int lane = 0; lane < 3; ++lane)
                v.colour[lane] = static_cast<uint8_t>(std::min(255.0f, static_cast<float>(c >> (8 * lane) & 0xFFu) * colourScale));
            v.colour[3] = static_cast<uint8_t>(c >> 24);
            for (int lane = 0; i < nights.size() && lane < 3; ++lane)
                v.night |= static_cast<uint32_t>(std::min(255.0f, static_cast<float>(nights[i] >> (8 * lane) & 0xFFu) * colourScale)) << (8 * lane);
            return v;
        };
        uint64_t key = kKeyStart;
        for (size_t t = 0; t + 2 < mesh.triangles.size(); t += 3)
        {
            const Vertex a = vertex(mesh.triangles[t]), b = vertex(mesh.triangles[t + 1]), c = vertex(mesh.triangles[t + 2]);
            if (!out.strip.empty()) // two degenerate triangles to the next one
            {
                const Vertex last = out.strip.back();
                out.strip.push_back(last);
                out.strip.push_back(a);
            }
            out.strip.insert(out.strip.end(), {a, b, c});
        }
        for (const Vertex &v : out.strip)
        {
            uint32_t w[8];
            std::memcpy(w, &v, sizeof(w));
            for (const uint32_t x : w)
                key = keyStep(key, x);
        }
        out.meshKey = 0xF3ull << 56 | (key & 0x00FFFFFFFFFFFFFFull); // a host model's mesh: never evicted
        return out;
    }

    void addModel(const std::string &name, const std::vector<uint64_t> &keys, Loader load)
    {
        auto e = std::make_unique<Entry>();
        e->name = name;
        e->load = std::move(load);
        for (size_t i = 0; i < keys.size(); ++i)
            g_keys[keys[i]].push_back(Key{e.get(), static_cast<uint32_t>(i)});
        g_entries.push_back(std::move(e));
    }

    void addCovered(const std::string &name, const std::vector<uint64_t> &keys)
    {
        if (keys.empty() || g_coveredByName.count(name))
            return;
        auto e = std::make_unique<Entry>();
        e->name = name;
        e->covered = true;
        for (size_t i = 0; i < keys.size(); ++i) // added after the host models: a key both have is a host model's first
            g_keys[keys[i]].push_back(Key{e.get(), static_cast<uint32_t>(i)});
        g_coveredByName[name] = e.get();
        g_entries.push_back(std::move(e));
    }

    bool isCovered(const std::string &name) { return g_coveredByName.count(name) != 0; }

    size_t modelCount() { return g_entries.size() - g_coveredByName.size(); }

    void setDrawing(bool on) { g_on = on; }
    void setDecalNearer(float decalModels, float blendedMeshes)
    {
        g_decalNearer.store(std::max(0.0f, decalModels), std::memory_order_relaxed);
        g_blendNearer.store(std::max(0.0f, blendedMeshes), std::memory_order_relaxed);
    }
    size_t setOne(const std::string &name, bool on)
    {
        size_t n = 0;
        for (const auto &e : g_entries)
            if (e->name == name)
                e->off = !on, ++n;
        return n;
    }
    void setNights(bool on) { g_nights = on; }
    void setCovering(bool on) { g_covering = on; }

    void setKeysByModel(bool on) { g_byModel = on; }

    namespace
    {
        // the console model findBatch is in: the model and the window matrix of its first mesh (the game thread's)
        thread_local struct
        {
            const Entry *entry = nullptr;
            float window[16] = {};
            bool hasWindow = false;
        } t_now;

        bool sameWindow(const float *window)
        {
            return window && t_now.hasWindow && std::memcmp(window, t_now.window, sizeof t_now.window) == 0;
        }

        // a mesh of a console model: what to do with it (`first`: its first mesh, which draws the host model)
        Hit batchOf(Entry &e, bool first, const float *window)
        {
            if (first)
            {
                t_now.entry = &e, t_now.hasWindow = window != nullptr;
                if (window)
                    std::memcpy(t_now.window, window, sizeof t_now.window);
            }
            if (e.covered)
            {
                const int n = e.holders.load(std::memory_order_acquire);
                if (!n || !g_covering.load(std::memory_order_relaxed))
                    return {};
                const int64_t now = sa_clock::nowMs();
                for (int i = 0; i < n; ++i)
                {
                    const Entry *h = e.heldBy[i].load(std::memory_order_relaxed);
                    if (h->state.load(std::memory_order_acquire) == Ready && now - h->drawnAt <= kHeldMs && window && originInside(*h, window))
                    {
                        if (first)
                            e.drawn.fetch_add(1, std::memory_order_relaxed); // counts the times it was left out
                        return {nullptr, false, true};
                    }
                }
                return {};
            }
            if (e.off.load(std::memory_order_relaxed))
                return {};
            const int state = e.state.load(std::memory_order_acquire);
            if (state == Idle)
                startLoading(e);
            if (state != Ready)
                return {};
            if (first)
            {
                e.drawn.fetch_add(1, std::memory_order_relaxed);
                if (!e.model->holds.empty() && window && invert(window, e.unwindow))
                    e.drawnAt = sa_clock::nowMs();
            }
            return {e.model.get(), first};
        }
    }

    Hit findBatch(uint64_t key, const float *window)
    {
        if (g_keys.empty() || !g_on.load(std::memory_order_relaxed))
            return {};
        const auto it = g_keys.find(key);
        if (it == g_keys.end())
            return {};
        const std::vector<Key> &claims = it->second;
        if (!g_byModel || claims.size() == 1) // one model has it (or the old way: the model added first owns the key)
            return batchOf(*claims.front().entry, claims.front().index == 0, window);
        // Shared by several models. Their meshes come one after another with the same window matrix: a later mesh of the model
        // being drawn goes with it; else a model's first mesh starts that model; else a later mesh of no model in sight is drawn
        // from the disc (before, it was left out for whichever model had the key: a model whose first mesh was another's later
        // one vanished, and a later mesh that was another's first drew that model's PC model in its place)
        const Key *first = nullptr;
        for (const Key &k : claims)
        {
            if (k.index != 0 && k.entry == t_now.entry && sameWindow(window))
            {
                g_sharedLater.fetch_add(1, std::memory_order_relaxed);
                return batchOf(*k.entry, false, window);
            }
            if (k.index == 0 && !first)
                first = &k;
        }
        if (first)
        {
            const bool twoFirsts = std::count_if(claims.begin(), claims.end(), [&](const Key &k) { return k.index == 0 && k.entry != first->entry; }) != 0;
            (twoFirsts ? g_sharedBoth : g_sharedFirst).fetch_add(1, std::memory_order_relaxed);
            return batchOf(*first->entry, true, window);
        }
        return {};
    }

    bool submit(GS &gs, const HostModel &model, const float *constants, const float *colour, uint64_t prim, float night)
    {
        bool any = false;
        for (const HostMesh &m : model.meshes)
        {
            if (!m.texture || m.strip.size() < 3)
            {
                g_left.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            GSNativeDraw d;
            d.kind = GSNativeDraw::VcsWorld;
            d.vertexStride = sizeof(Vertex);
            d.vertexCount = d.drawCount = static_cast<uint32_t>(m.strip.size());
            d.meshKey = m.meshKey;
            d.vertices = m.strip.data(); // read only when the renderer does not have the mesh yet
            d.hostTexture = m.texture;
            std::copy_n(constants, 60, d.constants);
            for (int lane = 0; lane < 4; ++lane)
                d.constants[28 + lane] = colour[lane], d.constants[32 + lane] = 0.0f, d.constants[36 + lane] = 255.0f;
            d.constants[60] = model.nights && g_nights.load(std::memory_order_relaxed) ? std::clamp(night, 0.0f, 1.0f) : 0.0f;
            d.constantCount = 61;
            // read by the renderer, not by the shader
            d.constants[kGsNativeNearerSlot] = std::max(model.decal ? g_decalNearer.load(std::memory_order_relaxed) : 0.0f,
                                                        m.blend || m.cutout ? g_blendNearer.load(std::memory_order_relaxed) : 0.0f);
            any = gs.submitNative((prim & ~7ull) | 4u | (m.blend ? 1ull << 6 : 0ull), d) || any;
        }
        return any;
    }

    std::string sharedKeys()
    {
        size_t firsts = 0, firstLater = 0, laters = 0;
        std::unordered_map<const Entry *, int> touched; // bit 1: shares its first mesh's key, bit 2: a later one
        for (const auto &[key, claims] : g_keys)
        {
            size_t models = 0, firstOf = 0;
            for (size_t i = 0; i < claims.size(); ++i)
            {
                bool seen = false;
                for (size_t j = 0; j < i; ++j)
                    seen = seen || claims[j].entry == claims[i].entry;
                models += !seen;
                firstOf += claims[i].index == 0;
            }
            if (models < 2)
                continue;
            (firstOf >= 2 ? firsts : firstOf == 1 ? firstLater : laters) += 1;
            for (const Key &k : claims)
                touched[k.entry] |= k.index == 0 ? 1 : 2;
        }
        size_t byFirst = 0;
        for (const auto &[e, how] : touched)
            byFirst += (how & 1) != 0;
        return sa_str::fmt("%zu keys shared by several models (%zu two first meshes, %zu a first and a later one, %zu later ones only), "
                           "%zu models touched (%zu by their first mesh)",
                           firsts + firstLater + laters, firsts, firstLater, laters, touched.size(), byFirst);
    }

    std::string report()
    {
        uint64_t premade = 0, premadeUsed = 0;
        gsHwHostPremadeStats(premade, premadeUsed);
        std::string s = sa_str::fmt("ok %s, joined %s, keys %s, %zu models, %zu batch keys, %llu MB of pictures, %llu meshes without a picture; "
                                    "shared keys met: %llu first, %llu later, %llu two firsts;",
                                    g_on ? "on" : "off", g_covering ? "on" : "off", g_byModel ? "by model" : "old", modelCount(), g_keys.size(),
                                    static_cast<unsigned long long>(g_textureBytes.load() >> 20), static_cast<unsigned long long>(g_left.load()),
                                    static_cast<unsigned long long>(g_sharedFirst.load()), static_cast<unsigned long long>(g_sharedLater.load()),
                                    static_cast<unsigned long long>(g_sharedBoth.load()));
        s += sa_str::fmt(" pictures made ahead %llu (taken by a draw %llu), %llu ms waited for them on the loading thread;",
                         static_cast<unsigned long long>(premade), static_cast<unsigned long long>(premadeUsed),
                         static_cast<unsigned long long>(g_waitedMs.load()));
        for (const auto &e : g_entries)
        {
            if (e->covered)
            {
                if (const int n = e->holders.load(); n)
                {
                    s += sa_str::fmt(" %s held by", e->name.c_str());
                    for (int i = 0; i < n; ++i)
                        s += " " + e->heldBy[i].load()->name;
                    s += sa_str::fmt(", left out %llu;", static_cast<unsigned long long>(e->drawn.load()));
                }
                continue;
            }
            const int state = e->state.load();
            if (state != Idle)
                s += sa_str::fmt(" %s %s %llu;", e->name.c_str(), state == Ready ? "drawn" : state == Loading ? "loading" : "failed",
                                 static_cast<unsigned long long>(e->drawn.load()));
        }
        return s;
    }
}
