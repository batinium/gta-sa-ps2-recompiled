// The performance profiles' pick (src/core/display/gpu_pick.cpp) for made-up devices, on a computer: no game, no SDL.
// tools/profile_check.py builds and runs it; exits non-zero on a failure.
#include "game/sa_profile_pick.h"

#include <cstdio>
#include <set>
#include <string>

using namespace gtasa::profile;

namespace
{
    int g_failed = 0;

    void expect(const char *gpu, uint64_t ramMb, Level want)
    {
        const Pick p = recommend(gpu, ramMb);
        const bool ok = p.level == want;
        std::printf("%s %-32s %6llu MB -> %-8s (%s)%s\n", ok ? "ok  " : "FAIL", gpu, static_cast<unsigned long long>(ramMb),
                    name(p.level), p.reason.c_str(), ok ? "" : (std::string(", wanted ") + name(want)).c_str());
        g_failed += ok ? 0 : 1;
    }
}

int main()
{
    // Qualcomm
    expect("Adreno (TM) 840", 15565, kHigh);   // Snapdragon 8 Elite Gen 5, 16 GB
    expect("Adreno (TM) 750", 11500, kHigh);   // 8 Gen 3, 12 GB
    expect("Adreno (TM) 740", 7600, kHigh);    // 8 Gen 2, 8 GB (reported ~7.4 GB)
    expect("Adreno (TM) 740", 5600, kBalanced); // 6 GB
    expect("Adreno (TM) 730", 11500, kHigh);
    expect("Adreno (TM) 725", 7600, kBalanced); // 7+ Gen 2
    expect("Adreno (TM) 660", 7600, kBalanced); // 888
    expect("Adreno (TM) 619", 5600, kBattery);
    expect("Turnip Adreno (TM) 650", 7600, kBalanced); // Mesa's name
    expect("Adreno (TM) 840", 3700, kBattery); // 4 GB caps everything
    // Arm, Samsung, Imagination, Apple, software
    expect("Mali-G715-Immortalis MC11", 11500, kHigh);
    expect("Mali-G715 MC7", 7600, kBalanced);
    expect("Mali-G78 MP24", 7600, kBalanced);
    expect("Mali-G57 MC2", 3700, kBattery);
    expect("Mali-G52", 5600, kBattery);
    expect("Samsung Xclipse 940", 7600, kBalanced);
    expect("PowerVR B-Series BXM-8-256", 7600, kBattery);
    expect("Apple M2 GPU", 7900, kHigh);
    expect("Apple A15 GPU", 3700, kBattery);
    expect("Apple A17 Pro GPU", 7600, kBalanced);
    expect("SwiftShader Device (Subzero)", 7600, kBattery);
    expect("", 0, kBalanced); // unknown: the middle
    expect("Some New GPU", 0, kBalanced);

    // the "probably very slow" note: only GPU classes known to be low end, never the memory, software or unknown names
    auto lowEnd = [](const char *gpu, bool want) {
        const bool ok = isKnownLowEndGpu(gpu) == want;
        std::printf("%s low-end %-32s -> %s%s\n", ok ? "ok  " : "FAIL", gpu[0] ? gpu : "(empty)", isKnownLowEndGpu(gpu) ? "yes" : "no",
                    ok ? "" : ", wrong");
        g_failed += ok ? 0 : 1;
    };
    lowEnd("Mali-G52 MC2", true);       // the reported phone
    lowEnd("Mali-G52", true);
    lowEnd("Mali-G31", true);
    lowEnd("Mali-G57 MC2", true);
    lowEnd("Adreno (TM) 610", true);
    lowEnd("Adreno (TM) 619", true);
    lowEnd("Turnip Adreno (TM) 619", true);
    lowEnd("Mali-G715", false);
    lowEnd("Mali-G715-Immortalis MC11", false);
    lowEnd("Mali-G78 MP24", false);
    lowEnd("Mali-G77", false);
    lowEnd("Mali-G68 MC4", false);
    lowEnd("Mali-T880", false);         // an old Mali: another number, not the G5x
    lowEnd("Mali-400 MP", false);
    lowEnd("Mali", false);
    lowEnd("Adreno (TM) 650", false);
    lowEnd("Adreno (TM) 640", false);
    lowEnd("Adreno (TM) 840", false);
    lowEnd("Adreno", false);
    lowEnd("PowerVR B-Series BXM-8-256", false); // Battery in recommend, but not a class we call slow
    lowEnd("SwiftShader Device (Subzero)", false);
    lowEnd("Apple A15 GPU", false);
    lowEnd("", false);
    lowEnd("Some New GPU", false);
    // the "not tested" note: every phone GPU family but Adreno, and never an unknown name
    auto untested = [](const char *gpu, bool want) {
        const bool ok = isUntestedPhoneGpu(gpu) == want;
        std::printf("%s untested %-32s\n", ok ? "ok  " : "FAIL", gpu[0] ? gpu : "(empty)");
        g_failed += ok ? 0 : 1;
    };
    untested("Mali-G720-Immortalis MC12", true);
    untested("Mali-G57 MC2", true);
    untested("Xclipse 940", true); // "Samsung Xclipse 940" too
    untested("Samsung Xclipse 940", true);
    untested("PowerVR DXT-48-1536", true);
    untested("Adreno (TM) 840", false);
    untested("Turnip Adreno (TM) 650", false);
    untested("Apple A17 Pro GPU", false);
    untested("SwiftShader Device (Subzero)", false);
    untested("", false);
    untested("Some New GPU", false);
    // a strong GPU with little memory lands on Battery, and is still not "low end"
    expect("Adreno (TM) 840", 3700, kBattery);
    lowEnd("Adreno (TM) 840", false);

    // every profile sets the same keys (switching leaves nothing of the last one behind), none twice
    std::set<std::string> keys;
    for (const Value &v : values(kBalanced))
        keys.insert(v.key);
    for (Level l : {kBattery, kBalanced, kHigh})
    {
        std::set<std::string> these;
        for (const Value &v : values(l))
            these.insert(v.key);
        if (these != keys || these.size() != values(l).size())
        {
            std::printf("FAIL profile %s: not the same keys as Balanced\n", name(l));
            ++g_failed;
        }
    }
    // MSAA stays off and the frame rate at 30 except on High
    for (Level l : {kBattery, kBalanced})
        for (const Value &v : values(l))
            if ((std::string(v.key) == "display.msaa" && v.value != 1) || (std::string(v.key) == "display.frame_cap" && v.value != 30))
            {
                std::printf("FAIL profile %s: %s = %d\n", name(l), v.key, v.value);
                ++g_failed;
            }
    // Grass: Simple (2) on Battery and Balanced (a tablet's GPU pays most for wheat, issue 68), On (1) on High
    for (Level l : {kBattery, kBalanced, kHigh})
        for (const Value &v : values(l))
            if (std::string(v.key) == "graphics.grass" && v.value != (l == kHigh ? 1 : 2))
            {
                std::printf("FAIL profile %s: graphics.grass = %d\n", name(l), v.value);
                ++g_failed;
            }
    // external frame generation: a fixed 30 / 60, v-sync on, nothing of the game's own in-between frames or upscaler
    for (int cap : {30, 60, 144, 0})
        for (bool hide : {false, true})
        {
            int capGot = -1, touch = -1, vsync = -1, interp = -1, up = -1, scale = -1;
            for (const Value &v : extFramegenValues(cap, hide))
            {
                const std::string k = v.key;
                capGot = k == "display.frame_cap" ? v.value : capGot;
                touch = k == "touch.mode" ? v.value : touch;
                vsync = k == "display.vsync" ? v.value : vsync;
                interp = k == "display.frame_interp" ? v.value : interp;
                up = k == "display.upscaler" ? v.value : up;
                scale = k == "display.scale" ? v.value : scale;
            }
            const bool ok = (capGot == 30 || capGot == 60) && (cap != 60 || capGot == 60) && vsync == 1 && interp == 0 && up == 0 &&
                            scale == 1 && touch == (hide ? 2 : 0);
            std::printf("%s extfg cap %d hide %d -> cap %d touch %d\n", ok ? "ok  " : "FAIL", cap, hide, capGot, touch);
            g_failed += ok ? 0 : 1;
        }
    // the render scale a new install on a computer starts with (0: Match window)
    const struct
    {
        const char *gpu;
        uint64_t cardMb;
        int w, h, want;
    } starts[] = {
        {"Apple M5 Pro", 0, 3600, 2260, 4},         {"Apple M5 Pro", 0, 2560, 1600, 0},
        {"Apple M2", 0, 1920, 1080, 0},             {"Apple M2", 0, 3024, 1964, 3},
        {"NVIDIA GeForce RTX 4070", 12282, 3840, 2160, 0}, {"NVIDIA GeForce GTX 1060 6GB", 6072, 2560, 1440, 0},
        {"NVIDIA GeForce RTX 4090", 24564, 7680, 4320, 4}, {"NVIDIA GeForce GTX 1050 Ti", 4018, 3840, 2160, 3},
        {"NVIDIA GeForce GTX 1050 Ti", 4018, 1920, 1080, 0}, {"Intel(R) UHD Graphics 620", 0, 1920, 1080, 2},
        {"Intel(R) UHD Graphics 620", 128, 1920, 1080, 2}, {"AMD Custom GPU 0405 (RADV VANGOGH)", 0, 1280, 800, 2},
        {"AMD Radeon(TM) Graphics", 512, 3840, 2160, 2}, {"", 0, 1920, 1080, 2},
        {"Apple M5 Pro", 0, 0, 0, 2},
    };
    for (const auto &t : starts)
    {
        const int got = startScale(t.gpu, t.cardMb, t.w, t.h);
        std::printf("%s start scale %-36s %5llu MB %dx%d -> %d\n", got == t.want ? "ok  " : "FAIL", t.gpu, static_cast<unsigned long long>(t.cardMb), t.w, t.h, got);
        g_failed += got == t.want ? 0 : 1;
    }
    // a game that costs the chip about twice as much: one row down
    if (startScale("Apple M5 Pro", 0, 3600, 2260, true) != 3 || startScale("Apple M2", 0, 2880, 1800, true) != 2 || startScale("", 0, 1920, 1080, true) != 2)
        std::printf("FAIL start scale, a heavy game\n"), ++g_failed;
    // a small Apple chip with 8 GB or less starts gently (render scale 2x at most, Grass Simple); bigger ones and unknown memory do not
    if (!isGentleStart("Apple M1", 8192) || !isGentleStart("Apple M2 GPU", 8192) || isGentleStart("Apple M1", 16384) || isGentleStart("Apple M1 Pro", 8192) ||
        isGentleStart("Apple M3 Max", 0) || isGentleStart("Apple M1", 0) || isGentleStart("NVIDIA GeForce RTX 4070", 8192))
        std::printf("FAIL gentle start\n"), ++g_failed;
    std::printf(g_failed ? "%d failure(s)\n" : "profile check: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
