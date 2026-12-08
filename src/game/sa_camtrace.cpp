// [sa] Camera trace (sa_camtrace.h): after each CCamera::Process (0x21C780, once a game frame) one CSV line with the
// camera matrix the frame is drawn with and what fed it.
//
// Columns: frame (own count), host_ms (since the trace started), step (CTimer::ms_fTimeStep, 1.0 = 20 ms), clock_ms
// (m_snTimeInMilliseconds), mode (the active CCam's mode), mouse (bit 0: the mouse turned the camera in that update, bit 1:
// the hand-over back to the game's view), cam_x/y/z (TheCamera's matrix position, 0x6FEEE0), fwd_x/y/z and up_x/y/z
// (its forward / up rows), alpha / beta (the active CCam's angles, +0xBC / +0xAC), src_x/y/z (its Source, +0x19C),
// tgt_x/y/z (+0x148), ply_x/y/z and ply_vx/vy/vz (the player's vehicle, else the ped: position, speed +0x44), lodmult
// (TheCamera.LODDistMultiplier 0x6FE620), farclip (CRenderer::ms_fFarClipPlane), vis / vislod (the visible entity lists
// of the last render list).
//
// Reading it: a shake shows as cam_z (or fwd_z) changing sign from one frame to the next with the player steady; the
// step column says whether it goes with the frame time.
#include "game/sa_camtrace.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_bugshot.h"
#include "game/sa_controls.h"

#include "runtime/ps2_control.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>

namespace gtasa::camtrace
{
    namespace
    {
        // game addresses: sa_addr.h. CCamera::Process(TheCamera); TheCamera: +0x59 active CCam index, CCams at +0x174 + 0x238 * i;
        // its matrix: right, forward, up, position (0x10 apart)
        using addr::kFnCameraProcess, addr::kTheCamera, addr::kLodDistMult, addr::kFarClipPlane, addr::kNumVisible,
            addr::kNumVisibleLods, addr::kPlayersPed;
        constexpr uint32_t kCamMatrix = addr::kCameraMatrix;
        constexpr uint32_t kTimeStep = addr::kTimerTimeStep, kTimeMs = addr::kTimerMs;
        constexpr uint32_t kPedFlags = 0x4A4u, kPedVehicle = 0x5CCu; // flag 0x100: in a vehicle

        uint8_t *g_ram = nullptr;
        PS2Runtime::RecompiledFunction g_orig = nullptr;
        std::mutex g_mutex; // the file (game thread writes, control thread opens / closes)
        FILE *g_file = nullptr;
        std::string g_path;
        std::atomic<bool> g_on{false};
        uint64_t g_frame = 0, g_lines = 0;
        std::chrono::steady_clock::time_point g_t0{};

        using sa_guest::inRam; // guest RAM bound and readers: sa_guest.h
        uint32_t rd32(uint32_t a) { return sa_guest::rd32Masked(g_ram, a); }
        float rdf(uint32_t a) { return sa_guest::asFloat(rd32(a)); }

        bool openFile(const std::string &path)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_file)
                std::fclose(g_file);
            g_file = std::fopen(path.c_str(), "w");
            if (!g_file)
                return false;
            g_path = path;
            g_frame = g_lines = 0;
            g_t0 = std::chrono::steady_clock::now();
            std::fprintf(g_file, "frame,host_ms,step,clock_ms,mode,mouse,cam_x,cam_y,cam_z,fwd_x,fwd_y,fwd_z,up_x,up_y,up_z,alpha,beta,"
                                 "src_x,src_y,src_z,tgt_x,tgt_y,tgt_z,ply_x,ply_y,ply_z,ply_vx,ply_vy,ply_vz,lodmult,farclip,vis,vislod\n");
            g_on.store(true);
            return true;
        }

        void closeFile()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_on.store(false);
            if (g_file)
                std::fclose(g_file);
            g_file = nullptr;
        }

        void record()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (!g_file)
                return;
            const uint8_t active = g_ram[kTheCamera + 0x59u];
            const uint32_t cam = kTheCamera + 0x174u + 0x238u * (active <= 2 ? active : 0u);
            int16_t mode = 0;
            std::memcpy(&mode, g_ram + cam + 0x0Cu, 2);
            float m[16];
            for (int i = 0; i < 16; ++i)
                m[i] = rdf(kCamMatrix + 4u * i);
            const uint32_t ped = rd32(kPlayersPed) & 0x1FFFFFFFu;
            uint32_t ent = ped;
            if (ped && inRam(ped, 0x600) && (rd32(ped + kPedFlags) & 0x100u))
            {
                const uint32_t veh = rd32(ped + kPedVehicle) & 0x1FFFFFFFu;
                if (veh && inRam(veh, 0x100))
                    ent = veh;
            }
            float p[3] = {0, 0, 0}, v[3] = {0, 0, 0};
            if (ent && inRam(ent, 0x60))
            {
                const uint32_t mat = rd32(ent + 0x14u) & 0x1FFFFFFFu;
                for (int i = 0; i < 3; ++i)
                {
                    p[i] = mat && inRam(mat, 0x40) ? rdf(mat + 0x30u + 4u * i) : rdf(ent + 4u + 4u * i);
                    v[i] = rdf(ent + 0x44u + 4u * i);
                }
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_t0).count();
            std::fprintf(g_file,
                         "%llu,%.3f,%.5f,%u,%d,%d,%.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,"
                         "%.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%.3f,%.1f,%u,%u\n",
                         static_cast<unsigned long long>(g_frame++), ms, rdf(kTimeStep), rd32(kTimeMs), mode, controls::mouseLookState(), m[12],
                         m[13], m[14], m[4], m[5], m[6], m[8], m[9], m[10], rdf(cam + 0xBCu), rdf(cam + 0xACu), rdf(cam + 0x19Cu),
                         rdf(cam + 0x1A0u), rdf(cam + 0x1A4u), rdf(cam + 0x148u), rdf(cam + 0x14Cu), rdf(cam + 0x150u), p[0], p[1], p[2], v[0],
                         v[1], v[2], rdf(kLodDistMult), rdf(kFarClipPlane), rd32(kNumVisible), rd32(kNumVisibleLods));
            if ((++g_lines & 127u) == 0u)
                std::fflush(g_file);
        }

        PS2_GUEST_CC void cameraProcessHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_orig(rdram, ctx, runtime);
            if (g_on.load(std::memory_order_relaxed) && !g_checkpointUnwind)
                record();
        }

        std::string defaultPath()
        {
            if (const char *e = sa_env::nonEmpty("SA_CAMTRACE_FILE"))
                return e;
            char stamp[32];
            const std::time_t t = std::time(nullptr);
            std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", std::localtime(&t));
            std::string dir = bugshot::capturesFolder();
            if (!dir.empty() && dir.back() != '/' && dir.back() != '\\')
                dir += '/';
            return dir + "camtrace-" + stamp + ".csv";
        }
    }

    void install(PS2Runtime &runtime)
    {
        if (!sa_env::nonZero("SA_CAMTRACE"))
            return;
        g_ram = runtime.memory().getRDRAM();
        g_orig = runtime.lookupFunction(kFnCameraProcess);
        if (!g_orig || !runtime.replaceFunction(kFnCameraProcess, &cameraProcessHook))
        {
            std::fprintf(stderr, "[camtrace] cannot hook CCamera::Process\n");
            return;
        }
        if (!sa_env::equalsAny("SA_CAMTRACE", {"hook"}).value_or(false))
        {
            const std::string path = defaultPath();
            std::fprintf(stderr, openFile(path) ? "[camtrace] writing %s\n" : "[camtrace] cannot write %s\n", path.c_str());
        }
        // camtrace [start <file>|stop] -> ok on=<0|1> frames=<n> file=<path>
        ps2control::addCommand("camtrace", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("start", 0) == 0)
            {
                std::string path = args.size() > 6 ? args.substr(6) : defaultPath();
                if (!openFile(path))
                    return reply("error cannot write " + path);
            }
            else if (args == "stop")
                closeFile();
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_file)
                std::fflush(g_file);
            char buf[512];
            std::snprintf(buf, sizeof(buf), "ok on=%d frames=%llu file=%s", g_on.load() ? 1 : 0, static_cast<unsigned long long>(g_frame),
                          g_path.empty() ? "-" : g_path.c_str());
            reply(buf);
        });
    }
}
