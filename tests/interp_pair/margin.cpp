// How well does the camera's motion tell the copies of a mesh apart in a real scene? On an SA_INTERP_DUMP file: for every draw whose
// strict key has several candidates in the previous frame, the matrix error (relative, interp_pair.h) of the best and of the
// second best candidate. A second best below the fit (2e-3) is a copy that would pass for the same draw.
//   clang++ -O2 -std=c++20 -I third_party/PS2Recomp/ps2xRuntime/src/lib/gs tests/interp_pair/margin.cpp -o /tmp/margin && /tmp/margin dump.bin
#include "interp_pair.h"

#include <cstdio>
#include <map>

using namespace interppair;

int main(int argc, char **argv)
{
    if (argc < 2)
        return 1;
    FILE *f = std::fopen(argv[1], "rb");
    if (!f)
        return 2;
    std::vector<std::vector<Entry>> frames;
    uint32_t n;
    while (std::fread(&n, 4, 1, f) == 1)
    {
        std::vector<Entry> v(n);
        if (std::fread(v.data(), sizeof(Entry), n, f) != n)
            break;
        frames.push_back(std::move(v));
    }
    std::fclose(f);
    Scratch s;
    uint64_t draws[2] = {}, withTwin[2] = {}, bestOk[2] = {}, bestBad[2] = {}, secondUnder[2] = {}, secondUnder10[2] = {}, noD = 0, frameN = 0;
    double bestMax[2] = {};
    uint64_t hist[2][8] = {}; // best error: <1e-7 <1e-6 <1e-5 <1e-4 <1e-3 <2e-3 more
    for (size_t fi = 1; fi < frames.size(); ++fi)
    {
        const auto &held = frames[fi - 1], &cur = frames[fi];
        double D[16];
        uint64_t in, uq;
        if (!estimateCameraDelta(held, cur, s, 2e-3, D, in, uq))
        {
            ++noD;
            continue;
        }
        ++frameN;
        std::map<uint64_t, std::vector<uint32_t>> groups;
        for (uint32_t j = 0; j < held.size(); ++j)
            if (held[j].valid)
                groups[held[j].strict].push_back(j);
        for (const Entry &e : cur)
        {
            if (!e.valid)
                continue;
            auto g = groups.find(e.strict);
            if (g == groups.end())
                continue;
            const int cl = e.cls & 1;
            ++draws[cl];
            double b1 = 1e30, b2 = 1e30;
            for (uint32_t j : g->second)
            {
                const double er = deltaErr(D, held[j].c, e.c);
                if (er < b1)
                    b2 = b1, b1 = er;
                else if (er < b2)
                    b2 = er;
            }
            if (g->second.size() > 1)
            {
                ++withTwin[cl];
                secondUnder[cl] += b2 < 2e-3;
                secondUnder10[cl] += b2 < 2e-4;
            }
            if (b1 < 2e-3)
                ++bestOk[cl], bestMax[cl] = std::max(bestMax[cl], b1);
            else
                ++bestBad[cl];
            ++hist[cl][b1 < 1e-7 ? 0 : b1 < 1e-6 ? 1 : b1 < 1e-5 ? 2 : b1 < 1e-4 ? 3 : b1 < 1e-3 ? 4 : b1 < 2e-3 ? 5 : 6];
        }
    }
    std::printf("frames with a camera delta %llu, without %llu\n", (unsigned long long)frameN, (unsigned long long)noD);
    for (int cl = 0; cl < 2; ++cl)
    {
        std::printf("class %d (%s): draws with a same-key draw before %llu; fit by D %llu, not %llu; worst fit error %.2e\n", cl,
                    cl ? "vertices sent with the draw" : "mesh on the GPU", (unsigned long long)draws[cl], (unsigned long long)bestOk[cl],
                    (unsigned long long)bestBad[cl], bestMax[cl]);
        std::printf("   best error histogram <1e-7 %llu <1e-6 %llu <1e-5 %llu <1e-4 %llu <1e-3 %llu <2e-3 %llu more %llu\n", (unsigned long long)hist[cl][0],
                    (unsigned long long)hist[cl][1], (unsigned long long)hist[cl][2], (unsigned long long)hist[cl][3], (unsigned long long)hist[cl][4],
                    (unsigned long long)hist[cl][5], (unsigned long long)hist[cl][6]);
        std::printf("   of them with several copies %llu: the second best copy also under 2e-3: %llu, under 2e-4: %llu\n", (unsigned long long)withTwin[cl],
                    (unsigned long long)secondUnder[cl], (unsigned long long)secondUnder10[cl]);
    }
    return 0;
}
