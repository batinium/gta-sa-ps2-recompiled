// [sa] See sa_quicksave.h. Everything runs on the game thread but the public functions marked otherwise and the file writing.
#include "game/sa_quicksave.h"

#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "core/guest/hook.h"
#include "game/sa_cleo_memshim.h"
#include "game/sa_mapsave.h"
#include "game/sa_newids.h"
#include "game/sa_paintjobs.h"
#include "game/sa_quicksave_car.h"
#include "game/sa_tuning.h"
#include "game/sa_net.h"
#include "game/sa_net_create.h"
#include "game/sa_net_fight.h"
#include "game/sa_overlay_swap.h"
#include "game/sa_overlays.h"
#include "game/sa_script.h"
#include "game/sa_textmod.h"
#include "game/sa_trainer.h"
#include "game/sa_trainer_places.h"
#include "core/input/tool_keys.h"
#include "core/session/quick_save.h"
#include "platform/platform.h"
#include "ps2_runtime.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_overlay_table.h"
#include "settings/settings.h"
#include "ui/ask_card.h"
#include "ui/gametext.h"
#include "ui/settings_menu.h"
#include "util/clock.h"
#include "util/env.h"
#include "util/playtime.h"
#include "util/settings_rows.h"
#include "util/strfmt.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace gtasa::quicksave
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::quicksave;
        namespace a = ::gtasa::addr;
        namespace files = sa_util::quicksave;
        using sa_guest::rd32, sa_guest::rd8;
        using sa_str::fmt;
        using Fn = PS2Runtime::RecompiledFunction;

                constexpr double kAskSeconds = 4.0;

        bool g_on = false;
        PS2Runtime *g_runtime = nullptr;

        void logSave(const std::string &text) { std::fprintf(stderr, "[quicksave] %s\n", text.c_str()); }

        // ---- the card: while one of these is set, the game's card functions work on it and never touch the memory card ----
        std::optional<std::string> g_writing; // a save: what the game has written so far
        struct Reading
        {
            std::string bytes;
            size_t at = 0;
            int closed = 0; // the load opens the file twice: for the header, then for all of it
        };
        std::optional<Reading> g_reading;
        bool diverted() { return g_writing || g_reading; }

        double g_played = 0.0; // seconds of play since the last save of any kind

        // a load that has a car to put back: it waits for the world around CJ, then a job creates the car and seats him
        struct CarWait
        {
            gtasa::quicksave::car::Record rec;
            double until = 0.0, since = 0.0; // gives up at; the world has been ready since
            bool posted = false;
        };
        std::optional<CarWait> g_car;
        std::string g_carLast = "none"; // what the last load did with the car (the control command shows it)

        Fn g_folder = nullptr, g_open = nullptr, g_size = nullptr, g_read = nullptr, g_write = nullptr, g_close = nullptr;
        constexpr uint32_t kOpenToWrite = 0x203u;

        void answer(uint8_t *rdram, R5900Context *ctx, uint32_t v0)
        {
            sa_guest::writeIn(rdram, kCardAnswer, static_cast<uint8_t>(kCardOk));
            SET_GPR_U32(ctx, 2, v0);
            ctx->pc = GPR_U32(ctx, 31);
        }
        PS2_GUEST_CC void folderHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!diverted() || ctx->pc != kFnCardFolder)
                return g_folder(rdram, ctx, runtime);
            answer(rdram, ctx, 1u);
        }
        PS2_GUEST_CC void cardOpenHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!diverted() || ctx->pc != kFnCardOpen)
            {
                if (ctx->pc == kFnCardOpen && GPR_U32(ctx, 7) == kOpenToWrite)
                    g_played = 0.0; // a save of the player's own: the autosave starts counting again
                return g_open(rdram, ctx, runtime);
            }
            if (g_reading)
                g_reading->at = 0;
            answer(rdram, ctx, 1u);
        }
        PS2_GUEST_CC void sizeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!diverted() || ctx->pc != kFnCardSize)
                return g_size(rdram, ctx, runtime);
            answer(rdram, ctx, files::kSaveSize);
        }
        // (card, handle, data, size) -> size
        PS2_GUEST_CC void readHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!g_reading || ctx->pc != kFnCardRead)
                return g_read(rdram, ctx, runtime);
            const uint32_t data = GPR_U32(ctx, 6) & sa_guest::kKsegMask, size = GPR_U32(ctx, 7);
            if (sa_guest::inRam(data, size) && g_reading->at + size <= files::kSaveSize)
                std::memcpy(rdram + data, g_reading->bytes.data() + g_reading->at, size), g_reading->at += size;
            answer(rdram, ctx, size);
        }
        PS2_GUEST_CC void writeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!g_writing || ctx->pc != kFnCardWrite)
                return g_write(rdram, ctx, runtime);
            const uint32_t data = GPR_U32(ctx, 6) & sa_guest::kKsegMask, size = GPR_U32(ctx, 7);
            if (sa_guest::inRam(data, size) && g_writing->size() + size <= files::kSaveSize)
                g_writing->append(reinterpret_cast<const char *>(rdram + data), size);
            answer(rdram, ctx, size);
        }
        PS2_GUEST_CC void closeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!diverted() || ctx->pc != kFnCardClose)
                return g_close(rdram, ctx, runtime);
            if (g_reading)
                ++g_reading->closed;
            answer(rdram, ctx, 1u);
        }

        // ---- when ----
        uint32_t pedNow() { return rd32(a::kPlayersPed); }
        // dup-ok: the quick save's own mission check (with script names); sa_net's missionRuns answers the multiplayer host
        bool missionRuns(std::string *names = nullptr) // and, for the checks, the names of all scripts
        {
            uint32_t s = rd32(a::kActiveScripts);
            bool mission = false;
            for (int i = 0; i < 200 && sa_guest::inRam(s, 0xE0); ++i, s = rd32(s))
            {
                mission |= rd8(s + kScriptMission) != 0;
                if (names)
                    *names += " " + sa_guest::readCString(trainer::guestRam(), s + kScriptName, 8) + (rd8(s + kScriptExternal) ? "*" : "") + (rd8(s + kScriptMission) ? "!" : "");
            }
            return mission;
        }

        // in a car or on a bike that drives: CJ can stand where it is. Not a plane, boat or train, not in the middle of a jump
        bool onWheels(uint32_t vehicle)
        {
            const uint32_t type = rd8(vehicle + kVehType);
            return (type <= 2 || type == 9 || type == 10) && std::fabs(sa_guest::rdf(vehicle + a::net::kMoveSpeed + 8)) < 0.06f;
        }

        // ---- the car CJ sits in: the game's save has no place for it (sa_quicksave_car.h) ----
        namespace car = ::gtasa::quicksave::car;
        constexpr uint32_t kCarModel = 0x22u, kCarFlags394 = 0x394u, kCarNitroCount = 0x492u, kCarDirt = 0x4B8u, kCarNitroFlag = 0x80000u, kCarSize = 0xA80u;
        bool quickCarOn()
        {
            static const bool on = sa_env::defaultOn("SA_QUICKSAVE_CAR"); // SA_QUICKSAVE_CAR=0: the car is neither kept nor put back
            return on;
        }
        // the record of the car CJ sits in, "" on foot (or when the game thread cannot read it)
        std::string captureCar()
        {
            const uint32_t ped = pedNow();
            if (!quickCarOn() || !ped || !(rd32(ped + a::net::kPedFlags) & a::net::kPedInVehicle))
                return "";
            const uint32_t veh = rd32(ped + a::net::kPedVehicle), m = veh ? rd32(veh + a::net::kEntMatrix) : 0u;
            if (!sa_guest::inRam(veh, kCarSize) || !sa_guest::inRam(m, 0x40))
                return "";
            car::Record r;
            r.model = static_cast<int>(sa_guest::rd16(veh + kCarModel)), r.type = rd8(veh + kVehType);
            if (rd32(veh + a::net::kVehDriver) != ped)
                for (uint32_t k = 0; k < 8; ++k)
                    if (rd32(veh + a::net::kVehPassengers + 4 * k) == ped)
                        r.seat = static_cast<int>(k) + 1;
            for (uint32_t row = 0; row < 3; ++row)
                for (uint32_t c = 0; c < 3; ++c)
                    r.m[3 * row + c] = sa_guest::rdf(m + 0x10u * row + 4u * c);
            for (uint32_t c = 0; c < 3; ++c)
                r.m[9 + c] = sa_guest::rdf(m + a::net::kMatrixPos + 4u * c);
            for (uint32_t c = 0; c < 4; ++c)
                r.colours[c] = rd8(veh + a::kVehColours + c);
            r.hostPaintjob = sa::paintjobs::virtualOf(veh, r.model) > 0;
            r.paintjob = tuning::paintjob(veh);
            r.parts = tuning::fittedAll(veh);
            r.nitro = tuning::nitroCharges(veh);
            r.health = sa_guest::rdf(veh + a::net::kVehHealth);
            r.dirt = sa_guest::rdf(veh + kCarDirt);
            return car::toLine(r);
        }

        // Why the game can't be saved at this moment, "" when it can
        const char *unsafeNow()
        {
            if (net::connected()) // the others' world goes on, and the place, the car and the weapons may belong to a race or a fight
                return TR_NOOP("You can't save in a multiplayer game.");
            if (net::create::creating()) // free roam: CJ stands half dressed before the camera
                return TR_NOOP("You can't save right now.");
            if (g_car) // a load that is still putting the car back: a save now would have CJ on foot
                return TR_NOOP("You can't save right now.");
            const uint32_t ped = pedNow();
            if (!ped || trainer::pictureCovered() || rd8(kLeaveGame))
                return TR_NOOP("You can't save right now.");
            if (missionRuns() || trainer::missionReplay() || sa_guest::onMission())
                return TR_NOOP("You can't save during a mission.");
            if (rd32(kGangWarState))
                return TR_NOOP("You can't save during a gang war.");
            const uint32_t flags = rd32(ped + a::net::kPedFlags);
            const bool driving = flags & a::net::kPedInVehicle;
            if (driving && !onWheels(rd32(ped + a::net::kPedVehicle)))
                return TR_NOOP("Get out of the vehicle first.");
            if (!driving && !(flags & a::net::kPedOnGround))
                return TR_NOOP("You can't save in the air or in water.");
            if (rd32(a::kCurrArea))
                return TR_NOOP("Go outside first.");
            if (sa_guest::rd16(a::kPad0DisableControls) || rd8(a::kFadeValue) || rd32(ped + a::net::kPedHealth) == 0) // a fade: a script moves CJ, or the hospital
                return TR_NOOP("You can't save right now.");
            return "";
        }

        // ---- saving ----
        OverlaySwap g_card;
        std::atomic<int> g_askSlot{0};
        std::atomic<bool> g_askSave{false}, g_force{false}; // force: a check asks what a save at an unsafe moment does
        bool g_busy = false, g_due = false; // due: an autosave waits for a safe moment
        double g_beforeAt = 0.0;             // when the save before a mission was made, 0: none in this run
        int g_beforeSchool = 0;              // it was made at this school (files::School)
        std::atomic<bool> g_retryOffer{false}; // that mission failed: Quick load takes the save before it too
        double g_dueAt = 0.0;                // the one after a mission, 0: none
        double g_lastMs = 0.0;
        std::string g_last = "none";

        std::mutex g_filesMu;
        std::vector<Info> g_files;
        std::array<Info, files::kSlots> g_slots;
        bool g_filesKnown = false, g_slotsKnown = false;
        void filesChanged()
        {
            std::lock_guard<std::mutex> l(g_filesMu);
            g_filesKnown = g_slotsKnown = false;
        }

        // one file at a time, off the game thread; the end of the program waits for it
        struct Writer
        {
            std::thread t;
            void wait()
            {
                if (t.joinable())
                    t.join();
            }
            ~Writer() { wait(); }
        } g_writer;

        std::filesystem::path slotFolder() { return PS2Runtime::getIoPaths().mcRoot / files::kSlotFolder; }
        // The car of a slot's save: the game's file has no place for it (and none of ours behind it), so quicksaves/slotN.car holds it, with the
        // sum the game's bytes end in: a save the game writes over the slot later does not get this car.
        std::filesystem::path slotCarFile(int slot) { return PS2Runtime::getIoPaths().mcRoot / files::kFolder / sa_util::pathOf("slot" + std::to_string(slot) + ".car"); }
        uint32_t sumOf(const std::string &save) { return sa_util::le32(reinterpret_cast<const uint8_t *>(save.data()) + files::kSaveSize - 4); }
        void slotCar(int slot, const std::string &save, const std::string &line)
        {
            const std::filesystem::path file = slotCarFile(slot);
            std::error_code ec;
            if (line.empty())
                return void(std::filesystem::remove(file, ec));
            std::filesystem::create_directories(file.parent_path(), ec);
            sa_util::writeFileAtomic(file, "SA-QUICKSAVE-CAR 1\nsum=" + std::to_string(sumOf(save)) + "\n" + line + "\n");
        }
        // the car record of a save we are about to load: from the file's own trailer, for a slot from its sidecar; "" none
        std::string savedCarLine(const std::filesystem::path &file, const std::string &bytes, const Info &info)
        {
            if (!quickCarOn())
                return "";
            if (!info.car.empty())
                return info.car;
            const int slot = files::saveSlotOf(sa_util::u8(file.filename()));
            std::string text;
            if (!slot || !sa_util::readFile(slotCarFile(slot), text) || text.rfind("SA-QUICKSAVE-CAR 1\nsum=", 0) != 0)
                return "";
            const size_t eol = text.find('\n', 19), end = eol == std::string::npos ? eol : text.find('\n', eol + 1);
            if (end == std::string::npos || std::strtoull(text.c_str() + 23, nullptr, 10) != sumOf(bytes))
                return "";
            return text.substr(eol + 1, end - eol - 1);
        }
        void writeOut(std::string save, Info info, int slot)
        {
            g_writer.wait();
            g_writer.t = std::thread([save = std::move(save), info, slot]() mutable {
                const std::string why = slot ? files::storeSlot(slotFolder(), save, slot, info) : files::storeSave(quickFolder(), save, info);
                if (slot && why.empty())
                    slotCar(slot, save, info.car);
                filesChanged();
                logSave(why.empty() ? "saved " + sa_util::u8(info.path.filename()) : "not saved: " + why);
                if (why.empty() && info.kind == Kind::Mission) // silent: it is made at every visit
                    return;
                if (why.empty() && slot)
                    return trainer::showToast(ui::gametext::tagged("Saved in slot {0}", {std::to_string(slot)}));
                trainer::showToast(!why.empty() ? TR_NOOP("Not saved: the file could not be written.") : info.kind == Kind::Auto ? TR_NOOP("Autosaved") : TR_NOOP("Quick save made"));
            });
        }

        // the named zone the player stands in, the smallest one: where its text key is, 0 outside all of them
        uint32_t zoneKey()
        {
            const uint32_t at = rd32(pedNow() + a::net::kEntMatrix);
            const float pos[3] = {sa_guest::rdf(at + 0x30), sa_guest::rdf(at + 0x34), sa_guest::rdf(at + 0x38)};
            uint32_t best = 0;
            int smallest = INT32_MAX;
            for (uint32_t i = 0, n = std::min(sa_guest::rd16(kZoneCount), 400u); i < n; ++i)
            {
                const uint32_t zone = kZones + i * kZoneSize;
                int lo[3], hi[3];
                bool inside = true;
                for (uint32_t k = 0; k < 3; ++k)
                {
                    lo[k] = sa_guest::rd16s(zone + kZoneBox + 2 * k), hi[k] = sa_guest::rd16s(zone + kZoneBox + 6 + 2 * k);
                    inside = inside && pos[k] >= static_cast<float>(lo[k]) && pos[k] <= static_cast<float>(hi[k]);
                }
                if (const int size = hi[0] - lo[0] + hi[1] - lo[1]; inside && size < smallest)
                    smallest = size, best = zone + kZoneKey;
            }
            return best;
        }
        float headingDegrees() // counter-clockwise from north, as SET_CHAR_HEADING takes it
        {
            const uint32_t at = rd32(pedNow() + a::net::kEntMatrix);
            const float degrees = std::atan2(-sa_guest::rdf(at + 0x10), sa_guest::rdf(at + 0x14)) * 57.29578f;
            return degrees < 0.0f ? degrees + 360.0f : degrees;
        }

        void saveFailed(const std::string &why)
        {
            g_last = "failed: " + why;
            logSave(g_last);
            trainer::showToast(TR_NOOP("You can't save right now."));
        }

        struct Job
        {
            Info info;
            std::string save;
            int slot = 0; // the player's own, 0: a quick save or autosave
        };
        // The game leaves a player who sits in a vehicle out of the save (0x895774), and a load without one never ends: for the length
        // of the save call he counts as on foot. The save then has him standing where the vehicle is, without the vehicle.
        bool g_wasDriving = false;
        void countAsOnFoot(bool onFoot)
        {
            const uint32_t at = pedNow() + a::net::kPedFlags, flags = rd32(at);
            if (onFoot)
                g_wasDriving = flags & a::net::kPedInVehicle;
            if (g_wasDriving)
                sa_guest::writeIn(trainer::guestRam(), at, onFoot ? flags & ~a::net::kPedInVehicle : flags | a::net::kPedInVehicle);
        }

        // what the game wrote is complete: "" or why not
        std::string taken(Job &job, uint32_t answer)
        {
            g_lastMs = sa_clock::nowMsF() - g_lastMs;
            g_card.out();
            countAsOnFoot(false);
            job.save = std::move(*g_writing);
            g_writing.reset();
            g_last = fmt<96>("ok v0=%u bytes=%zu ms=%.2f", answer, job.save.size(), g_lastMs);
            if (answer == 0)
                return "the game could not save";
            job.info.time = std::time(nullptr);
            job.info.heading = headingDegrees();
            job.info.title = sa::textmod::gameToUtf8(job.save.substr(9, 100).c_str());
            return files::saveProblem(job.save);
        }

        // the steps: the game's save function, the name of the place, the file
        trainer::GuestStep saveStep(Job &job, uint32_t v0, int stage)
        {
            trainer::GuestStep s;
            if (stage == 0)
            {
                std::string why;
                if (!g_card.in("mc.nm", why))
                    return g_busy = false, saveFailed(why), s;
                mapsave::overlayLoaded(*g_runtime, "mc.nm"), cardOverlayLoaded(*g_runtime, "mc.nm");
                if (!g_on)
                    return g_card.out(), g_busy = false, saveFailed("no hooks"), s;
                g_writing.emplace().reserve(files::kSaveSize);
                g_lastMs = sa_clock::nowMsF();
                job.info.car = captureCar(); // before the game is told he is on foot
                if (!job.info.car.empty())
                    logSave("car kept: " + job.info.car);
                countAsOnFoot(true);
                return s.done = false, s.addr = kFnSave, s;
            }
            if (stage == 1)
            {
                if (const std::string why = taken(job, v0); !why.empty())
                    return g_busy = false, saveFailed(why), s;
                if (const uint32_t key = zoneKey())
                    return s.done = false, s.addr = a::kFnTextGet, s.a[0] = kTheText, s.a[1] = key, s;
            }
            else
                job.info.place = sa::textmod::gameToUtf8(sa_guest::readCString(trainer::guestRam(), v0, 40));
            g_busy = false;
            if (job.info.kind != Kind::Mission)
                g_played = 0.0, g_due = false;
            writeOut(std::move(job.save), job.info, job.slot);
            return s;
        }
        void startSave(Kind kind, int slot = 0)
        {
            auto job = std::make_shared<Job>();
            job->info.kind = kind, job->slot = slot;
            job->info.school = kind == Kind::Mission ? g_beforeSchool : 0;
            g_busy = trainer::postGuest([job](uint32_t, uint32_t v0, int stage) { return saveStep(*job, v0, stage); });
        }

        // ---- the autosave: the time played and the missions finished ----
        bool hiddenDefault(const char *setting) { return ps2control::hiddenMode() && !settings::overridden(setting); } // hidden test runs: only when asked for
        std::atomic<double> g_every{0.0}; // seconds, from the control command (checks); 0: the setting
        double autoSeconds() { return g_every > 0.0 ? g_every.load() : hiddenDefault("save.auto") ? 0.0 : settings::value("save.auto") * 60.0; }
        bool afterMission() { return settings::value("save.mission") != 0 && !hiddenDefault("save.mission"); }
        constexpr double kAfterMissionSeconds = 6.0; // the "mission passed" text and its music come first

        constexpr double kBeforeSeconds = 300.0;         // a mission that starts this soon after the save near its letter is the one it is for
        constexpr double kSchoolSeconds = 3600.0;        // a school: one test after the other, and the tapes between them
        bool g_visited = false;                          // saved for this visit to a letter
        void askAgain()
        {
            core::quicksave::offerRetry(g_beforeSchool != 0, [] { // [sa] the card is shared (core/session/quick_save.h)
                g_retryOffer = false;
                for (const Info &i : quickSaves())
                    if (i.kind == Kind::Mission)
                        return load(i.path);
            });
        }
        void watchMissions()
        {
            static bool running = false, hasBefore = false; // hasBefore: there is a save from right before the one that runs
            static double tellUntil = 0.0;                  // a mission failed: say how to try again, once CJ is free
            static uint64_t passed = 0; // the last mission passed, when this one began
            static bool died = false;   // in it
            const uint64_t now = rd32(kLastMission) | uint64_t(rd32(kLastMission + 4)) << 32;
            const bool runs = missionRuns();
            if (runs && !running)
            {
                ui::askcard::hideCard();
                passed = now, tellUntil = 0.0, g_retryOffer = died = false;
                hasBefore = g_beforeAt > 0.0 && sa_clock::nowSeconds() - g_beforeAt < (g_beforeSchool ? kSchoolSeconds : kBeforeSeconds);
            }
            died |= runs && rd32(pedNow() + a::net::kPedHealth) == 0;
            const bool lost = died || !g_beforeSchool; // who walks out of a school has not failed
            if (!runs && running && now != passed && afterMission())
                g_dueAt = sa_clock::nowSeconds() + kAfterMissionSeconds;
            else if (!runs && running && now == passed && hasBefore && lost && core::quicksave::beforeMission())
                tellUntil = sa_clock::nowSeconds() + 90.0, g_retryOffer = true, g_visited = true; // (no new save over it while he is still there)
            running = runs;
            if (tellUntil > 0.0 && !*unsafeNow()) // after the hospital or the police station
            {
                if (sa_clock::nowSeconds() < tellUntil)
                    askAgain();
                tellUntil = 0.0;
            }
        }

        // save.before: a silent save when the player comes near the letter of somebody who gives missions, one of them kept;
        // after a mission that failed a line says how to load it.
        // school: which one it is, when it is the icon of a school
        float missionLetter(const float *pos, int &school) // how far the nearest one on the radar is
        {
            constexpr uint8_t kSchool = 36;
            constexpr uint8_t kLetters[] = {8, 12, 13, 15, 16, 23, 24, 25, 28, 34, 37, 38, 40, 42, 43, 44, 46, 47}; // eRadarSprite: the contacts
            namespace n = a::net;
            float best = 1e9f;
            for (uint32_t i = 0; i < n::kTraceCount; ++i)
            {
                const uint32_t t = a::kRadarTrace + i * n::kTraceSize;
                const uint8_t sprite = rd8(t + n::kTraceSprite);
                if (!(rd8(t + n::kTraceFlags) & n::kTraceInUse) || (sprite != kSchool && !std::count(std::begin(kLetters), std::end(kLetters), sprite)))
                    continue;
                const float x = sa_guest::rdf(t + n::kTracePos), y = sa_guest::rdf(t + n::kTracePos + 4);
                if (const float distance = std::hypot(x - pos[0], y - pos[1]); distance < best) // Las Venturas, Bayside, San Fierro
                {
                    best = distance;
                    using School = trainer::places::School;
                    const School which = trainer::places::schoolOfTrace(sprite, x, y);
                    school = which == School::Driving ? files::Driving : which == School::Bike ? files::Bike
                           : which == School::Boat ? files::Boat : files::NoSchool;
                }
            }
            // the flying school has no icon of its own, only the airstrip's, which changes; its script runs while it is open
            if (const float distance = std::hypot(418.0f - pos[0], 2536.0f - pos[1]); distance < best && distance < 100.0f)
                if (std::string names; missionRuns(&names), (names + " ").find(" psch") != std::string::npos)
                    best = distance, school = files::Flying;
            return best;
        }
        void beforeTick()
        {
            constexpr float kNear = 30.0f, kAway = 60.0f;
            const uint32_t at = rd32(pedNow() + a::net::kEntMatrix) + a::net::kMatrixPos;
            int school = 0;
            const float pos[2] = {sa_guest::rdf(at), sa_guest::rdf(at + 4)}, distance = missionLetter(pos, school);
            if (distance > kAway)
                g_visited = false;
            else if (distance < kNear && !g_visited && !*unsafeNow())
                g_visited = true, g_beforeAt = sa_clock::nowSeconds(), g_beforeSchool = school, startSave(Kind::Mission);
        }
        void autosaveTick()
        {
            static double last = 0.0;
            const double t = sa_clock::nowSeconds();
            const double gap = sa_util::playtime::countedGap(t - std::exchange(last, t));
            if (!pedNow() || trainer::pictureCovered())
                return;
            watchMissions();
            g_played += gap;
            if (const double every = autoSeconds(); (every > 0.0 && g_played >= every) || (g_dueAt > 0.0 && t >= g_dueAt))
                g_due = true, g_dueAt = 0.0;
            static double calm = 0.0; // since when a save is safe: not in the second a door opens or a car lands
            if (*unsafeNow())
                calm = t;
            if (g_due && t - calm > 1.0)
                startSave(Kind::Auto);
            else if (core::quicksave::beforeMission())
                beforeTick();
        }

        // ---- loading ----
        std::mutex g_loadMu;
        std::optional<std::filesystem::path> g_askLoad;

        float g_heading = 0.0f;
        constexpr double kLoadSeconds = 60.0; // a load that did not read the file until then will not
        double g_readUntil = 0.0;
        double g_turnUntil = 0.0; // after a load: the player still has to look the way he did

        void turnPlayer()
        {
            uint32_t handle = 0;
            if (sa_clock::nowSeconds() > g_turnUntil)
                g_turnUntil = 0.0;
            else if (pedNow() && cleo::memshim::handleOf({trainer::guestRam(), PS2_RAM_SIZE}, 'c', pedNow(), handle))
            {
                g_turnUntil = 0.0;
                script::call(0x0173, {script::Arg::integer(static_cast<int32_t>(handle)), script::Arg::real(g_heading)}, [](const script::Result &) {}); // SET_CHAR_HEADING
                script::call(0x0373, {}, [](const script::Result &) {});                                                                           // SET_CAMERA_BEHIND_PLAYER
            }
        }

        // ---- the car: after the load, once the world around CJ is there, the game's own vehicle spawn (the trainer's) puts it back ----
        void carFailed(const std::string &why)
        {
            g_carLast = "failed: " + why;
            logSave("car not restored: " + why);
            g_car.reset();
        }
        struct CarJob
        {
            car::Record rec;
            uint32_t veh = 0;
            std::vector<std::array<uint32_t, 3>> calls; // the parts, four calls each: request, load, has-loaded, add
            size_t k = 0;
            bool loaded = true;
            int phase = 0;
        };
        constexpr int kSettleFrames = 3; // a bike that never ran a frame of its own before CJ sits on it keeps a wrong centre of mass (public issue 56)
        trainer::GuestStep carStep(CarJob &j, uint32_t scratch, uint32_t v0)
        {
            trainer::GuestStep s;
            auto fail = [&](const std::string &why) {
                carFailed(why);
                return trainer::GuestStep{};
            };
            auto call = [&](uint32_t addr, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0) {
                s.done = false, s.addr = addr, s.a[0] = a0, s.a[1] = a1, s.a[2] = a2;
                return s;
            };
            uint8_t *ram = trainer::guestRam();
            const uint32_t ped = pedNow();
            const car::Record &r = j.rec;
            if (!ped || !g_car)
                return fail("the player is gone");
            if (j.phase >= 2 && (!sa_guest::inRam(j.veh, kCarSize) || sa_guest::rd16(j.veh + kCarModel) != static_cast<uint32_t>(r.model)))
                return fail("the new car is gone");
            for (;;)
                switch (j.phase)
                {
                case 0: // the game's own vehicle cheat (the trainer's spawn): requests and loads the model, creates the car beside the player
                    if ((r.model < 400 || r.model > 611) && newids::vehicleDonor(r.model) < 0)
                        return fail(fmt<64>("model %d is not a vehicle", r.model));
                    j.phase = 1;
                    return call(a::kFnVehicleCheat, static_cast<uint32_t>(r.model));
                case 1:
                    if (!v0 || !sa_guest::inRam(v0, kCarSize) || sa_guest::rd16(v0 + kCarModel) != static_cast<uint32_t>(r.model))
                        return fail("the game did not create the car");
                    j.veh = v0, j.phase = 2;
                    // the player's own: without this bit CJ in it is car theft and the police come (public issue 55)
                    sa_guest::writeIn(ram, v0 + a::kVehFlags432, static_cast<uint8_t>(rd8(v0 + a::kVehFlags432) | a::kVehFlag432Taken));
                    return call(a::kFnWorldRemove, v0);
                case 2: // where and how it stood: out of the world, matrix written, back in (as the trainer's teleport moves a car)
                {
                    const uint32_t m = rd32(j.veh + a::net::kEntMatrix);
                    if (!sa_guest::inRam(m, 0x40))
                        return fail("the new car has no matrix");
                    for (uint32_t row = 0; row < 3; ++row)
                        for (uint32_t c = 0; c < 3; ++c)
                            sa_guest::writeIn(ram, m + 0x10u * row + 4u * c, r.m[3 * row + c]);
                    for (uint32_t c = 0; c < 3; ++c)
                        sa_guest::writeIn(ram, m + a::net::kMatrixPos + 4u * c, r.m[9 + c]);
                    for (uint32_t off : {0x44u, 0x48u, 0x4Cu, 0x50u, 0x54u, 0x58u}) // move and turn speed: it stands
                        sa_guest::writeIn(ram, j.veh + off, 0.0f);
                    for (uint32_t c = 0; c < 4; ++c)
                        sa_guest::writeIn(ram, j.veh + a::kVehColours + c, static_cast<uint8_t>(r.colours[c]));
                    sa_guest::writeIn(ram, j.veh + a::net::kVehHealth, r.health);
                    if (r.dirt >= 0.0f)
                        sa_guest::writeIn(ram, j.veh + kCarDirt, r.dirt);
                    j.phase = 3;
                    return call(a::kFnWorldAdd, j.veh);
                }
                case 3: // the paintjob
                    j.phase = 4;
                    if (r.paintjob >= 0)
                    {
                        sa::paintjobs::setVirtual(j.veh, r.model, r.hostPaintjob ? r.paintjob + 1 : 0);
                        return call(a::kFnSetRemap, j.veh, r.hostPaintjob ? 0xFFFFFFFFu : static_cast<uint32_t>(r.paintjob));
                    }
                    break;
                case 4: // the mod shop's parts, as the tuning garage fits them: ask for the model, load it, check, add
                    if (j.k == 0 && j.calls.empty())
                        for (int id : r.parts)
                            for (const std::array<uint32_t, 3> &c : {std::array<uint32_t, 3>{a::kFnRequestVehicleUpgrade, static_cast<uint32_t>(id), 8u}, std::array<uint32_t, 3>{a::kFnLoadAllRequestedModels, 0u, 0u},
                                                                      std::array<uint32_t, 3>{a::kFnHasVehicleUpgradeLoaded, static_cast<uint32_t>(id), 0u}, std::array<uint32_t, 3>{a::kFnAddVehicleUpgrade, j.veh, static_cast<uint32_t>(id)}})
                                j.calls.push_back(c);
                    if (j.k > 0 && (j.k - 1) % 4 == 2) // the call before was the check
                        j.loaded = v0 != 0;
                    while (j.k < j.calls.size() && j.k % 4 == 3 && !j.loaded)
                        logSave(fmt<64>("car: part %u did not load", j.calls[j.k][1])), j.k += 1, j.loaded = true;
                    if (j.k < j.calls.size())
                    {
                        const auto c = j.calls[j.k++];
                        return call(c[0], c[1], c[2]);
                    }
                    j.phase = 5;
                    break;
                case 5: // nitro charges left (the nitro part gave the full ones), then a few frames of the car's own before CJ sits in it
                    if (r.nitro > 0 && (rd32(j.veh + kCarFlags394) & kCarNitroFlag))
                        sa_guest::writeIn(ram, j.veh + kCarNitroCount, static_cast<int8_t>(r.nitro));
                    j.phase = 6;
                    s.done = false, s.wait = kSettleFrames;
                    return s;
                case 6: // CJ at the wheel at once (the trainer's seat call, warp flag set: no walk-in)
                    if (rd32(ped + a::net::kPedFlags) & a::net::kPedInVehicle)
                        return fail("the player already sits in another vehicle");
                    for (uint32_t off = 0; off < 0x40; off += 4)
                        sa_guest::writeIn(ram, scratch + 0x100 + off, uint32_t(0));
                    sa_guest::writeIn(ram, scratch + 0x110, j.veh);
                    sa_guest::writeIn(ram, scratch + 0x118, uint8_t(1));
                    j.phase = 7;
                    return call(a::kFnSetPedInAsDriver, scratch + 0x100, ped);
                default:
                {
                    const bool in = (rd32(ped + a::net::kPedFlags) & a::net::kPedInVehicle) && rd32(ped + a::net::kPedVehicle) == j.veh;
                    if (!in)
                        return fail("CJ did not take the seat");
                    g_carLast = fmt<96>("ok model=%d veh=%08x", r.model, j.veh);
                    logSave("car restored: " + g_carLast);
                    g_car.reset();
                    script::call(0x02EB, {}, [](const script::Result &) {}); // RESTORE_CAMERA_JUMPCUT
                    script::call(0x0373, {}, [](const script::Result &) {}); // SET_CAMERA_BEHIND_PLAYER
                    return trainer::GuestStep{};
                }
                }
        }
        // every frame after a load that had a car: when the world around CJ has stood ready for a second, the job
        void carTick()
        {
            if (!g_car)
                return;
            const double t = sa_clock::nowSeconds();
            if (t > g_car->until)
                return carFailed("the world was not ready in time");
            if (g_car->posted)
                return;
            const uint32_t ped = pedNow();
            bool ready = ped && !trainer::pictureCovered() && !rd8(kLeaveGame) && !rd8(a::kFadeValue) && !sa_guest::rd16(a::kPad0DisableControls) && !rd32(a::kCurrArea) &&
                         rd32(ped + a::net::kPedHealth) > 0 && !(rd32(ped + a::net::kPedFlags) & a::net::kPedInVehicle);
            if (ready) // CJ stands where the car stood
            {
                const uint32_t at = rd32(ped + a::net::kEntMatrix) + a::net::kMatrixPos;
                const car::Record &r = g_car->rec;
                ready = std::hypot(sa_guest::rdf(at) - r.m[9], sa_guest::rdf(at + 4) - r.m[10]) < 25.0f && std::fabs(sa_guest::rdf(at + 8) - r.m[11]) < 25.0f;
            }
            if (!ready)
                return void(g_car->since = 0.0);
            if (g_car->since == 0.0)
                g_car->since = t;
            if (t - g_car->since < 1.0)
                return;
            g_car->posted = true;
            auto job = std::make_shared<CarJob>();
            job->rec = g_car->rec;
            const auto post = [job] {
                if (!trainer::postGuest([job](uint32_t scratch, uint32_t v0, int) { return carStep(*job, scratch, v0); }))
                    carFailed("the trainer queue is full");
            };
            uint32_t handle = 0; // what CJ did a moment ago must not go on in the car
            if (cleo::memshim::handleOf({trainer::guestRam(), PS2_RAM_SIZE}, 'c', ped, handle) &&
                script::call(0x0792, {script::Arg::integer(static_cast<int32_t>(handle))}, [post](const script::Result &) { post(); })) // CLEAR_CHAR_TASKS_IMMEDIATELY
                return;
            post();
        }

        void startLoad(const std::filesystem::path &file)
        {
            Reading r;
            if (!sa_util::readFile(file, r.bytes))
                return trainer::showToast(TR_NOOP("The save is damaged."));
            if (const char *why = files::saveProblem(r.bytes); *why)
                return logSave(why), trainer::showToast(TR_NOOP("The save is damaged."));
            if (net::connected())
                return trainer::showToast(TR_NOOP("Leave the multiplayer game first."));
            if (!pedNow() || trainer::pictureCovered() || trainer::missionReplay() || g_busy)
                return trainer::showToast(TR_NOOP("You can't load right now."));
            uint8_t *ram = trainer::guestRam();
            Info info;
            files::readSaveInfo(r.bytes, info);
            g_car.reset(), g_carLast = "none";
            if (car::Record rec; quickCarOn() && car::fromLine(savedCarLine(file, r.bytes, info), rec))
            {
                if (rec.seat != 0)
                    logSave("car not kept: CJ was a passenger"), g_carLast = "passenger";
                else
                    g_car = CarWait{rec, 0.0, 0.0, false}, g_carLast = "waiting";
            }
            g_heading = info.heading;
            g_reading = std::move(r);
            g_readUntil = sa_clock::nowSeconds() + kLoadSeconds;
            sa_guest::writeIn(ram, kLeaveGame, uint8_t(1));
            sa_guest::writeIn(ram, kLoadAsked, uint8_t(1));
            g_last = "loading";
            logSave("loading " + sa_util::u8(file.filename()));
        }

        // The game loads the newest of its own saves at the start; a newer one of ours is not loaded instead, the player is told
        void offerNewer()
        {
            namespace fs = std::filesystem;
            const std::vector<Info> ours = quickSaves();
            if (ours.empty())
                return;
            std::error_code ec;
            const fs::file_time_type mine = fs::last_write_time(ours.front().path, ec);
            for (fs::recursive_directory_iterator it(quickFolder().parent_path(), ec), end; !ec && it != end; it.increment(ec))
                if (it->path().extension() == ".b" && it->last_write_time() >= mine)
                    return;
            const std::string when = sa_clock::localStamp("%Y-%m-%d %H:%M", ours.front().time);
            trainer::showToast(ours.front().kind == Kind::Auto ? ui::gametext::tagged("There is a newer autosave ({0}): menu, Saves.", {when}) : ui::gametext::tagged("There is a newer quick save ({0}): menu, Saves.", {when}), 8.0f);
        }

        void tick() // every frame
        {
            if (g_reading)
            {
                if (sa_clock::nowSeconds() > g_readUntil)
                    return g_reading.reset(), logSave(g_last = "the game did not read the save");
                if (g_reading->closed >= 2)
                    g_reading.reset(), g_played = 0.0, g_due = false, g_dueAt = 0.0, g_turnUntil = g_heading < 0.0f ? 0.0 : sa_clock::nowSeconds() + 10.0, logSave(g_last = "loaded"), g_car ? void(g_car->until = sa_clock::nowSeconds() + 45.0) : void();
                return;
            }
            if (g_busy)
                return;
            if (g_turnUntil > 0.0)
                turnPlayer();
            carTick();
            static bool offered = false;
            if (!offered && pedNow() && !trainer::pictureCovered())
                offered = true, offerNewer();
            if (const int slot = g_askSlot.exchange(0); g_askSave.exchange(false) || slot)
            {
                if (const char *why = unsafeNow(); *why && !g_force)
                    trainer::showToast(why);
                else
                    startSave(Kind::Quick, slot);
                return;
            }
            std::optional<std::filesystem::path> file;
            if (rd32(a::kCutsceneLoadStatus) != 1) // a scene that still loads its people: the game takes down only one that is complete (0x27DD9C), so the load waits for that
            {
                std::lock_guard<std::mutex> l(g_loadMu);
                file.swap(g_askLoad);
            }
            if (file)
                return startLoad(*file);
            autosaveTick();
        }

        std::string quicksaveState()
        {
            std::string names;
            missionRuns(&names);
            const uint32_t ped = pedNow();
            return fmt<512>("ok flags=%08x vehicle=%d busy=%d played=%.0f last=[%s] area=%u gangwar=%u controls=%04x fade=%u mission=%d scene=%u why=[%s] scripts=", rd32(ped + a::net::kPedFlags), rd32(ped + a::net::kPedFlags) & a::net::kPedInVehicle ? rd8(rd32(ped + a::net::kPedVehicle) + kVehType) : -1, g_busy, g_played, g_last.c_str(), rd32(a::kCurrArea),
                            rd32(kGangWarState), sa_guest::rd16(a::kPad0DisableControls), rd8(a::kFadeValue), sa_guest::onMission(), rd32(a::kCutsceneLoadStatus), unsafeNow()) + names + " car=[" + g_carLast + "]";
        }
    }

    void save() { g_askSave = true; }
    void saveTo(int slot) { g_askSlot = slot; }
    void lookAgain() { filesChanged(); }
    std::array<Info, files::kSlots> slots()
    {
        std::lock_guard<std::mutex> l(g_filesMu);
        if (!g_slotsKnown)
        {
            g_slots = files::listSlots(slotFolder()), g_slotsKnown = true;
            for (Info &i : g_slots)
                i.title = sa::textmod::gameToUtf8(i.title.c_str());
        }
        return g_slots;
    }
    void load(const std::filesystem::path &file)
    {
        std::lock_guard<std::mutex> l(g_loadMu);
        g_askLoad = file;
    }
    void loadNewest()
    {
        static std::filesystem::path asked;
        static double until = 0.0;
        for (const Info &i : quickSaves())
        {
            const bool before = i.kind == Kind::Mission;
            if (i.kind != Kind::Quick && !(before && g_retryOffer)) // the newest quick save; after a failed mission also the save before it
                continue;
            if (asked == i.path && sa_clock::nowSeconds() < until)
                return asked.clear(), g_retryOffer = false, load(i.path);
            asked = i.path, until = sa_clock::nowSeconds() + kAskSeconds;
            if (before)
                return trainer::showToast(TR_NOOP("Press again to go back to before the mission. What you did since is lost."), static_cast<float>(kAskSeconds));
            return trainer::showToast(ui::gametext::tagged("Press again to load the quick save of {0}. What you did since is lost.", {sa_clock::localStamp("%H:%M", i.time)}), static_cast<float>(kAskSeconds));
        }
        trainer::showToast(TR_NOOP("There is no quick save yet."));
    }
    std::filesystem::path quickFolder() { return PS2Runtime::getIoPaths().mcRoot / files::kFolder; }
    std::vector<Info> quickSaves()
    {
        std::lock_guard<std::mutex> l(g_filesMu);
        if (!g_filesKnown)
            g_files = files::listSaves(quickFolder()), g_filesKnown = true;
        return g_files;
    }
    std::string whyNotNow() { return unsafeNow(); }
    bool inUse() { return g_on; }

    ui::savespage::Host pageHost()
    {
        ui::savespage::Host h;
        h.whyNotNow = [] { return whyNotNow(); };
        h.saveKeyText = [] { return saveKeyText(); };
        h.save = [] { save(); };
        h.lookAgain = [] { lookAgain(); };
        h.load = [](const std::filesystem::path &p) { load(p); };
        h.quickSaves = [] { return quickSaves(); };
        h.saveTo = [](int slot) { saveTo(slot); };
        h.slots = [] {
            const auto all = slots();
            return std::vector<Info>(all.begin(), all.end());
        };
        h.beforeMission = true;
        return h;
    }

    void registerSettings()
    {
        core::quicksave::registerAutosaveSettings();
        core::quicksave::registerBeforeMission(TR_NOOP("Saves when you come near a mission letter on the map or a school. If the mission fails, you can go back and try again. Only the newest is kept."));
        core::quicksave::registerQuickKeys();
    }

    bool ownsKey(int key) { return g_on && core::quicksave::isQuickKey(key); }
    std::string saveKeyText() { return core::quicksave::quickKeyText(); }
    void frame()
    {
        if (!g_on)
            return;
        const core::quicksave::Key key = core::quicksave::pressedKey();
        if (key == core::quicksave::Key::Save)
            save();
        else if (key == core::quicksave::Key::Load && !ui::askcard::answerYes())
            loadNewest();
    }

    void cardOverlayLoaded(PS2Runtime &runtime, const char *name)
    {
        if (!g_on || g_close || std::strcmp(name, "mc.nm") != 0)
            return;
        const struct
        {
            uint32_t at;
            Fn hook, &orig;
        } hooks[] = {{kFnCardFolder, &folderHook, g_folder}, {kFnCardOpen, &cardOpenHook, g_open}, {kFnCardSize, &sizeHook, g_size},
                     {kFnCardRead, &readHook, g_read}, {kFnCardWrite, &writeHook, g_write}, {kFnCardClose, &closeHook, g_close}};
        for (const auto &h : hooks)
        {
            h.orig = runtime.lookupFunction(h.at);
            if (!h.orig || !ps2_overlay::wrap(h.orig, h.hook))
                g_on = false, logSave(fmt<64>("cannot hook 0x%x of MC.NM: off", h.at));
        }
    }

    void install(PS2Runtime &runtime)
    {
        g_on = sa_env::defaultOn("SA_QUICKSAVE") && trainer::guestAvailable();
        if (!g_on)
            return;
        g_runtime = &runtime;
        trainer::addFrameCallback(&tick);
        ps2control::addCommand("quicksave", [](const std::string &args, ps2control::Reply reply) {
            if (args == "save")
                return save(), reply("ok");
            if (args.rfind("saveto ", 0) == 0)
                return saveTo(std::atoi(args.c_str() + 7)), reply("ok");
            if (args.rfind("loadslot ", 0) == 0)
            {
                const int n = std::atoi(args.c_str() + 9);
                const std::filesystem::path p = n >= 1 && n <= files::kSlots ? slots()[static_cast<size_t>(n - 1)].path : std::filesystem::path();
                return p.empty() ? reply("err no save") : (load(p), reply("ok " + sa_util::u8(p.filename())));
            }
            if (args == "force 1" || args == "force 0")
                return g_force = args.back() == '1', reply("ok");
            if (args.rfind("every ", 0) == 0)
                return g_every = std::atof(args.c_str() + 6), reply("ok");
            if (args == "load") // the newest of both kinds, without the question
            {
                const std::vector<Info> all = quickSaves();
                return all.empty() ? reply("err no save") : (load(all.front().path), reply("ok " + sa_util::u8(all.front().path.filename())));
            }
            reply(quicksaveState());
        });
    }
}
