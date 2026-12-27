// [sa] See sa_net_look_parts.h.
#include "game/sa_net_look_parts.h"

#include "core/guest/hook.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_wideids.h"
#include "runtime/ps2_overlay_table.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <utility>

namespace gtasa::net::look::parts
{
    namespace
    {
        namespace l = ::gtasa::addr::look;
        using ::gtasa::addr::worldrender::drawdist::kTxdPoolPtr;
        using sa_guest::rd32;
        using sa_guest::wr32;
        using trainer::GuestStep;

        // places on the job's stack
        constexpr uint32_t kDescAt = 0x100u, kBeforeAt = 0x180u, kOutAt = 0x200u, kShapesAt = 0x240u, kOneAt = 0x280u;

        bool builderCall(GuestStep &s, uint32_t fn, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0)
        {
            s.addr = fn, s.a[0] = a0, s.a[1] = a1, s.a[2] = a2, s.a[3] = a3;
            return true;
        }
        bool weighted(GuestStep &s, float thin, float fat, float muscular) { return s.hasF = true, s.f[0] = thin, s.f[1] = fat, s.f[2] = muscular, true; }
        void writeDesc(uint32_t at, const uint32_t (&words)[kWords])
        {
            for (int k = 0; k < kWords; ++k)
                wr32(at + 4u * static_cast<uint32_t>(k), words[k]);
        }

        const Work *g_shapesOf = nullptr; // the builder runs for this one, whose shapes are there
        PS2Runtime::RecompiledFunction g_readShapes = nullptr;
        PS2_GUEST_CC void readShapesHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!g_shapesOf || ctx->pc != l::kFnReadShapes)
                return g_readShapes(rdram, ctx, runtime);
            const uint32_t to = getRegU32(ctx, 4);
            for (uint32_t k = 0; k < kShapes; ++k)
                wr32(to + 4u * k, g_shapesOf->shape[k]);
            ctx->pc = getRegU32(ctx, 31);
        }

        // The builder reads the list of PLAYER.IMG again, name by name from the disc: 50 ms of waiting. In the last part the list is there already
        PS2Runtime::RecompiledFunction g_readDirectory = nullptr;
        PS2_GUEST_CC void readDirectoryHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!g_shapesOf || !g_shapesOf->pieces || getRegU32(ctx, 4) != l::kDirectory)
                return g_readDirectory(rdram, ctx, runtime);
            wr32(l::kDirectory + 8u, g_shapesOf->pieces);
            ctx->pc = getRegU32(ctx, 31);
        }

        class List
        {
        public:
            std::vector<Op> ops;
            void add(Op op) { ops.push_back(std::move(op)); }
            void rest() { ops.emplace_back(); }
            void restFirst() { add([](Work &w, uint32_t, uint32_t, GuestStep &) { return w.alone = true, false; }), rest(); }

            // a piece from PLAYER.IMG into a texture slot; none for the number 0
            void ask(std::function<uint32_t(const Work &)> key)
            {
                add([key = std::move(key)](Work &w, uint32_t scratch, uint32_t, GuestStep &s) { return request(key(w), scratch, s); });
                add(&took);
            }
            void askNamed(uint32_t name)
            {
                add([name](Work &, uint32_t, uint32_t, GuestStep &s) { return builderCall(s, l::kFnKeyOf, rd32(name)); });
                add([](Work &, uint32_t scratch, uint32_t v0, GuestStep &s) { return request(v0, scratch, s); });
                add(&took);
            }
            // the first picture of the piece onto `under`, or a copy of it when there is none yet; the piece goes
            void lay(uint32_t Work::*under)
            {
                add([under](Work &w, uint32_t scratch, uint32_t, GuestStep &s) { return w.slot >= 0 && builderCall(s, l::kFnLayPicture, w.*under, static_cast<uint32_t>(w.slot), 0, scratch + kOutAt); });
                add([under](Work &w, uint32_t, uint32_t v0, GuestStep &) {
                    if (w.slot >= 0)
                        w.*under = v0, w.slot = -1;
                    return false;
                });
            }
            // the pictures of these names in the piece
            void find(std::initializer_list<uint32_t> names)
            {
                add([](Work &w, uint32_t, uint32_t, GuestStep &s) { return w.slot < 0 ? (w.bad = "a piece of the body is missing", false) : builderCall(s, l::kFnLoadAll, 1); });
                int k = 0;
                for (const uint32_t name : names)
                {
                    add([name](Work &w, uint32_t, uint32_t, GuestStep &s) {
                        const uint32_t from = rd32(rd32(rd32(kTxdPoolPtr)) + 12u * static_cast<uint32_t>(w.slot));
                        return sa_guest::inRam(from, 16) ? builderCall(s, l::kFnFindPicture, from, rd32(name)) : (w.bad = "a piece of the body was not read", false);
                    });
                    add([k](Work &w, uint32_t, uint32_t v0, GuestStep &) { return w.picture[k] = v0, false; });
                    ++k;
                }
            }
            void copyFirst()
            {
                add([](Work &w, uint32_t, uint32_t, GuestStep &s) { return w.picture[0] && builderCall(s, l::kFnCopyPicture, w.picture[0]); });
                add([](Work &w, uint32_t, uint32_t v0, GuestStep &) { return w.body = v0, false; });
            }
            // Reading the piece and mixing its pictures are the two longest calls: a frame each. A piece with nothing to mix (a head of one picture) is not
            // held: with our reference gone the game would throw it out before that picture is copied
            void hold()
            {
                add([](Work &w, uint32_t, uint32_t, GuestStep &s) {
                    w.held = w.body && w.picture[1], w.loose = !w.held, w.alone = w.held;
                    return w.held && builderCall(s, l::kFnTxdAddRef, static_cast<uint32_t>(w.slot));
                });
                rest();
            }
            void dropPiece()
            {
                add([](Work &w, uint32_t, uint32_t, GuestStep &s) { return w.held && (w.held = false, builderCall(s, l::kFnTxdRemoveRef, static_cast<uint32_t>(w.slot))); });
                add([](Work &w, uint32_t, uint32_t, GuestStep &s) {
                    const uint32_t id = wideids::kTxdBase + static_cast<uint32_t>(w.slot);
                    return w.slot = -1, builderCall(s, l::kFnDropModel, id);
                });
            }
            // thin, fat and muscular become one, with the tattoos over it
            void body(uint32_t piece, std::initializer_list<uint32_t> names, bool tattooed)
            {
                askNamed(piece), find(names), copyFirst();
                add([](Work &w, uint32_t, uint32_t, GuestStep &) { return w.bad = w.body && w.picture[1] && w.picture[2] ? "" : "a picture of the body is missing", false; });
                hold();
                add([tattooed](Work &w, uint32_t, uint32_t, GuestStep &s) {
                    builderCall(s, tattooed && w.tattoos ? l::kFnMixTattoo : l::kFnMixThree, w.body, w.picture[1], w.picture[2], l::kMostColours);
                    s.t[0] = tattooed ? w.tattoos : 0;
                    return weighted(s, w.weight[0], w.weight[1], w.weight[2]);
                });
                dropPiece();
            }
            void done(int place)
            {
                const uint32_t name = l::kPictureNames + 4u * static_cast<uint32_t>(place);
                add([name](Work &w, uint32_t, uint32_t, GuestStep &s) { return w.body && builderCall(s, l::kFnNamePicture, w.body, rd32(name)); });
                add([](Work &w, uint32_t, uint32_t, GuestStep &s) {
                    const uint32_t picture = w.body;
                    return w.body = 0, picture && builderCall(s, l::kFnAddPicture, w.dictionary, picture);
                });
                rest();
            }

        private:
            static bool request(uint32_t key, uint32_t scratch, GuestStep &s)
            {
                wr32(scratch + kOutAt, ~0u);
                return key && builderCall(s, l::kFnLayPicture, 0, ~0u, key, scratch + kOutAt); // on nothing, from nothing: it only asks for the next
            }
            static bool took(Work &w, uint32_t scratch, uint32_t, GuestStep &) { return w.slot = static_cast<int>(rd32(scratch + kOutAt)), false; }
        };
        std::function<uint32_t(const Work &)> pictureOf(int part)
        {
            return [part](const Work &w) { return w.ready[kShapes + part]; };
        }

        void theRules(List &list, float &muscle)
        {
            list.add([](Work &, uint32_t, uint32_t, GuestStep &s) { return builderCall(s, l::kFnDirectoryInit, l::kDirectory, l::kDirectoryRoom, l::kDirectoryPlace); });
            list.add([](Work &, uint32_t, uint32_t, GuestStep &s) { return builderCall(s, l::kFnDirectoryRead, l::kDirectory, l::kDirectoryName); });
            list.rest(); // (that was the disc)
            list.add([](Work &w, uint32_t scratch, uint32_t, GuestStep &) { return w.pieces = rd32(l::kDirectory + 8u), writeDesc(scratch + kDescAt, w.desc), false; });
            for (uint32_t k = 0; k < 5; ++k) // nothing on a part of the body: the bare one
                list.add([k](Work &, uint32_t scratch, uint32_t, GuestStep &s) { return !rd32(scratch + kDescAt + 4u * k) && builderCall(s, l::kFnWearShape, scratch + kDescAt, rd32(l::kBareNames + 16u * k), k); });
            list.add([](Work &, uint32_t scratch, uint32_t, GuestStep &s) { return builderCall(s, l::kFnRules, scratch + kDescAt); });
            list.add([&muscle](Work &w, uint32_t scratch, uint32_t, GuestStep &s) { return muscle = w.muscle, builderCall(s, l::kFnWeights, scratch + kDescAt, scratch + kOutAt, scratch + kOutAt + 4, scratch + kOutAt + 8); });
            list.add([&muscle](Work &w, uint32_t scratch, uint32_t, GuestStep &) {
                muscle = -1.0f;
                for (int k = 0; k < kWords; ++k)
                    w.ready[k] = rd32(scratch + kDescAt + 4u * static_cast<uint32_t>(k));
                for (uint32_t k = 0; k < 3; ++k)
                    w.weight[k] = sa_guest::asFloat(rd32(scratch + kOutAt + 4u * k));
                return false;
            });
        }
        void thePictures(List &list)
        {
            for (int part = 4; part < 13; ++part) // the tattoos, one over the other
                list.ask(pictureOf(part)), list.lay(&Work::tattoos), list.rest();
            list.body(l::kNakedTorso, {l::kTorsoPictures, l::kTorsoPictures + 4, l::kTorsoPictures + 8}, true);
            list.add([](Work &w, uint32_t, uint32_t, GuestStep &s) {
                const uint32_t picture = w.tattoos;
                return w.tattoos = 0, picture && builderCall(s, l::kFnPictureGone, picture);
            });
            list.rest();
            list.ask(pictureOf(0)), list.lay(&Work::body), list.done(0);

            list.body(l::kNakedLegs, {l::kLegsPictures, l::kLegsPictures + 4, l::kLegsPictures + 8}, false);
            list.rest();
            list.ask(pictureOf(2)), list.lay(&Work::body), list.done(3);

            // the head: a thin and a fat one, or one for all
            list.add([](Work &w, uint32_t, uint32_t, GuestStep &s) { return !w.ready[kShapes + 1] && builderCall(s, l::kFnKeyOf, rd32(l::kBareHead)); });
            list.add([](Work &w, uint32_t, uint32_t v0, GuestStep &) { return w.ready[kShapes + 1] = w.ready[kShapes + 1] ? w.ready[kShapes + 1] : v0, false; });
            list.ask(pictureOf(1)), list.find({l::kHeadPictures, l::kHeadPictures + 4}), list.copyFirst();
            list.hold();
            list.add([](Work &w, uint32_t, uint32_t, GuestStep &s) {
                const float thin = w.weight[0], fat = w.weight[1], muscular = w.weight[2], all = thin + (muscular + fat);
                return w.body && w.picture[1] && builderCall(s, l::kFnMixTwo, w.body, w.picture[1], l::kMostColours) && weighted(s, (muscular + thin) / all, fat / (fat + (muscular + thin)), 0);
            });
            list.add([](Work &w, uint32_t, uint32_t, GuestStep &s) { return w.held && (w.held = false, builderCall(s, l::kFnTxdRemoveRef, static_cast<uint32_t>(w.slot))); });
            list.add([](Work &w, uint32_t scratch, uint32_t, GuestStep &s) { // (no such names: the first picture there is)
                const uint32_t slot = static_cast<uint32_t>(w.slot);
                return w.body ? builderCall(s, l::kFnDropModel, wideids::kTxdBase + slot) : builderCall(s, l::kFnLayPicture, 0, slot, 0, scratch + kOutAt);
            });
            list.add([](Work &w, uint32_t, uint32_t v0, GuestStep &) { return w.body = w.body ? w.body : v0, w.slot = -1, false; });
            list.done(1);

            // shoes, then what is worn over all: a copy each
            list.add([](Work &w, uint32_t, uint32_t, GuestStep &s) { return !w.ready[kShapes + 3] && builderCall(s, l::kFnKeyOf, rd32(l::kBareFeet)); });
            list.add([](Work &w, uint32_t, uint32_t v0, GuestStep &) { return w.ready[kShapes + 3] = w.ready[kShapes + 3] ? w.ready[kShapes + 3] : v0, false; });
            static constexpr int kSingle[][2] = {{3, 4}, {13, 5}, {14, 6}, {15, 7}, {16, 8}, {17, 9}}; // the part of the description, the picture's place
            for (const auto &one : kSingle)
                list.ask(pictureOf(one[0])), list.lay(&Work::body), list.done(one[1]);
        }
        void theShapes(List &list)
        {
            for (uint32_t k = 0; k < kShapes; ++k)
            {
                list.add([k](Work &w, uint32_t scratch, uint32_t, GuestStep &s) {
                    if (!w.ready[k])
                        return false;
                    for (uint32_t at = 0; at < kShapes; ++at) // this one alone
                        wr32(scratch + kOneAt + 4u * at, at == k ? w.ready[k] : 0);
                    return builderCall(s, l::kFnReadShapes, scratch + kShapesAt, scratch + kOneAt) && weighted(s, w.weight[0], w.weight[1], w.weight[2]);
                });
                list.add([k](Work &w, uint32_t scratch, uint32_t, GuestStep &) { return w.shape[k] = w.ready[k] ? rd32(scratch + kShapesAt + 4u * k) : 0, false; });
                list.rest();
            }
        }
        // the builder itself. `rest`: only what is left, for it is told that nothing but a shape has changed, and gets the shapes from here
        void theBody(List &list, float &muscle, bool rest)
        {
            if (rest)
                list.restFirst();
            list.add([&muscle, rest](Work &w, uint32_t scratch, uint32_t, GuestStep &s) {
                writeDesc(scratch + kDescAt, w.desc), writeDesc(scratch + kBeforeAt, w.desc);
                wr32(scratch + kBeforeAt, ~w.desc[0]);
                muscle = w.muscle, g_shapesOf = rest ? &w : nullptr;
                return builderCall(s, l::kFnBuild, w.base, w.dictionary, scratch + kDescAt, rest ? scratch + kBeforeAt : 0);
            });
            list.add([&muscle](Work &w, uint32_t, uint32_t v0, GuestStep &) {
                muscle = -1.0f, g_shapesOf = nullptr, w.clump = v0;
                std::fill(std::begin(w.shape), std::end(w.shape), 0u); // the builder has thrown them away
                return w.bad = v0 ? "" : "the builder gave nothing", false;
            });
        }
    }

    void clothesLoaded(PS2Runtime &runtime)
    {
        static bool tried = false;
        if (tried)
            return;
        tried = true;
        const auto fn = runtime.lookupFunction(l::kFnReadShapes);
        if (fn && ps2_overlay::wrap(fn, &readShapesHook))
            g_readShapes = fn;
        else
            std::fprintf(stderr, "[sa-look] cannot hook the shapes of CLOTHES.NM: a look is built in one go\n");
    }
    void install(PS2Runtime &runtime)
    {
        if (!g_readDirectory)
            core::hook::replace(runtime, l::kFnDirectoryRead, &readDirectoryHook, g_readDirectory, "look");
    }
    bool canSplit() { return g_readShapes != nullptr; }
    void dropShapes() { g_shapesOf = nullptr; }

    std::vector<Op> inParts(float &muscle)
    {
        List list;
        theRules(list, muscle), thePictures(list), theShapes(list), theBody(list, muscle, true);
        return std::move(list.ops);
    }
    std::vector<Op> inOneGo(float &muscle)
    {
        List list;
        theBody(list, muscle, false);
        return std::move(list.ops);
    }
    std::vector<Op> releaseLookParts()
    {
        List list;
        list.add([](Work &w, uint32_t, uint32_t, GuestStep &s) { return std::exchange(w.held, false) && builderCall(s, l::kFnTxdRemoveRef, static_cast<uint32_t>(w.slot)); });
        list.add([](Work &w, uint32_t, uint32_t, GuestStep &s) {
            const int slot = std::exchange(w.slot, -1);
            return slot >= 0 && builderCall(s, l::kFnDropModel, wideids::kTxdBase + static_cast<uint32_t>(slot));
        });
        const auto gone = [&list](auto place, uint32_t fn) {
            list.add([place, fn](Work &w, uint32_t, uint32_t, GuestStep &s) {
                const uint32_t it = place(w);
                return place(w) = 0, it && builderCall(s, fn, it);
            });
        };
        gone([](Work &w) -> uint32_t & { return w.tattoos; }, l::kFnPictureGone);
        gone([](Work &w) -> uint32_t & { return w.body; }, l::kFnPictureGone);
        for (int k = 0; k < kShapes; ++k)
            gone([k](Work &w) -> uint32_t & { return w.shape[k]; }, l::kFnShapeGone);
        return std::move(list.ops);
    }

    Sums lookSum(const Work &w)
    {
        const uint8_t *ram = trainer::guestRam();
        constexpr uint64_t kBegin = 1469598103934665603ull, kTimes = 1099511628211ull;
        const auto sum = [ram](uint32_t at, uint32_t bytes) {
            uint64_t h = kBegin;
            if (sa_guest::inRam(at, bytes))
                for (uint32_t k = 0; k < bytes; ++k)
                    h = (h ^ ram[(at & 0x1FFFFFFFu) + k]) * kTimes;
            return h;
        };
        Sums all;
        for (const uint32_t word : w.desc)
            all.asked = (all.asked ^ word) * kTimes;
        std::vector<std::string> pictures;
        const uint32_t head = w.dictionary + 8u; // (the pictures lie in the dictionary in another order)
        for (uint32_t link = rd32(head), n = 0; link && link != head && n < 32u; link = rd32(link), ++n)
        {
            const uint32_t raster = rd32(link - 8u), wide = rd32(raster + 0xCu), high = rd32(raster + 0x10u);
            std::string name;
            for (uint32_t k = 0; k < 16; ++k)
                if (const char c = static_cast<char>(ram[((link + 8u) & 0x1FFFFFFFu) + k]); std::isalnum(static_cast<unsigned char>(c)))
                    name += c;
                else
                    break;
            const auto part = static_cast<uint32_t>(sum(rd32(raster + 4u), high * rd32(raster + 0x18u)) + 3u * sum(rd32(raster + 8u), 1024u));
            pictures.push_back(name + ":" + std::to_string(wide) + "x" + std::to_string(high) + ":" + std::to_string(part));
        }
        std::sort(pictures.begin(), pictures.end());
        for (const std::string &one : pictures)
            all.pictures += (all.pictures.empty() ? "" : "+") + one;
        const uint32_t packed = rd32(l::kStreamingBuffer), bytes = std::min(rd32(packed + 4u), 1u << 20);
        if (sa_guest::inRam(packed, bytes))
            for (uint32_t k = 0; k < bytes / 4u; ++k)
                if (const uint32_t word = rd32(packed + 4u * k); !sa_guest::inRam(word, 4)) // (a place in memory is another one each time)
                    all.body = (all.body ^ word) * kTimes;
        return all;
    }
}
