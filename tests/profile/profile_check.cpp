// The performance profiles' pick (src/game/sa_profile_pick.cpp) for made-up devices, on a computer: no game, no SDL.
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
    std::printf(g_failed ? "%d failure(s)\n" : "profile check: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
