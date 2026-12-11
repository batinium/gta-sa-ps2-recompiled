// The Settings sheet's Graphics block and Setup's DLSS row (docs/LAUNCHER.md "Graphics", docs/UPSCALING.md "DLSS"): the
// renderer and the upscaler the game starts with (the game's own sa.ini keys, the same as its F2 rows), and whether NVIDIA
// DLSS can run here. Reads files and asks DXGI for the graphics cards' names only: no NVIDIA DLL is loaded, nothing is
// downloaded here (Get DLSS files runs tools/deps.py streamline as a task: fetchArgs). Testable headless (tests/graphics).
#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace launcher::graphics
{
    // sa.ini keys of the game (src/main.cpp "Render backend", src/game/sa_upscale.cpp "Upscaler")
    inline constexpr const char *kRendererKey = "display.renderer"; // an rhi::Backend: 0 D3D11, 1 Vulkan
    inline constexpr const char *kUpscalerKey = "display.upscaler"; // an rhi::UpscalerKind: 0 off, 1 FSR 1, 10 DLSS
    inline constexpr int kD3D11 = 0, kVulkan = 1;
    inline constexpr int kUpscaleOff = 0, kUpscaleFsr1 = 1, kUpscaleMetalFx = 2, kUpscaleMetalFxTemporal = 3, kUpscaleDlss = 10;
    // The DLLs the game loads from next to sa.exe: SA_STREAMLINE_DLLS of src/rhi/CMakeLists.txt, STREAMLINE_GAME_DLLS of
    // tools/deps.py
    inline constexpr const char *kDlssDlls[] = {"sl.interposer.dll", "sl.common.dll", "sl.dlss.dll", "nvngx_dlss.dll"};
    inline constexpr int kDlssDllCount = 4;
    // [sa] P3: DLSS Frame Generation's (DLSS-G, Reflex, PCL): the rest of the same two lists; only frame generation needs them
    inline constexpr const char *kFrameGenDlls[] = {"sl.dlss_g.dll", "nvngx_dlssg.dll", "sl.reflex.dll", "sl.pcl.dll", "NvLowLatencyVk.dll"};
    inline constexpr int kFrameGenDllCount = 5;
    inline constexpr const char *kFrameGenKey = "display.framegen"; // [sa] P3: 0 off, 2 / 3 / 4 (src/game/sa_upscale.cpp); M1: 2 = MetalFX 2x
    inline constexpr const char *kReflexKey = "display.reflex"; // [sa] NVIDIA Reflex: 0 off, 1 on, 2 on + boost (src/game/sa_upscale.cpp); default 1
    // What Get DLSS files downloads (tools/deps.py STREAMLINE, the offline manifest's streamline-windows entry)
    inline constexpr const char *kSdkVersion = "2.14.16";
    inline constexpr long long kSdkBytes = 276016170LL;
    inline constexpr const char *kSdkSource = "https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.14.16";
    // NVIDIA's licence texts, readable before the download (the same texts the archive carries)
    inline constexpr const char *kDlssLicenceUrl = "https://github.com/NVIDIA/DLSS/blob/main/LICENSE.txt";
    inline constexpr const char *kStreamlineLicenceUrl = "https://github.com/NVIDIA-RTX/Streamline/blob/main/license.txt";
    inline constexpr const char *kManualEntry = "streamline-windows"; // Manual setup (offline_manifest.json)

    // The choices the game starts with. renderer -1: not in sa.ini (the game's default: D3D11 on Windows).
    struct Choices
    {
        int renderer = -1;
        int upscaler = kUpscaleOff;
        int framegen = -1; // [sa] P3: display.framegen; -1 not in sa.ini (off), written only once chosen
        int reflex = -1;   // [sa] display.reflex; -1 not in sa.ini (the game's default: On), written only once chosen
    };
    Choices readChoices(const std::string &iniText);
    // iniText with both keys set (renderer only when >= 0); every other line kept. A file without any setting also gets
    // `defaults.version` (as the launcher's game-language choice does: settings::profiles::kDefaultsVersion)
    std::string writeChoices(const std::string &iniText, const Choices &choices);

    struct Adapter
    {
        unsigned vendor = 0; // PCI vendor id: 0x10DE NVIDIA, 0x8086 Intel, 0x1002 AMD
        std::string name;    // "NVIDIA GeForce RTX 5090 Laptop GPU"
    };
    bool isRtx(const Adapter &a); // an NVIDIA card whose name says RTX (GeForce RTX, RTX A..., Quadro RTX, TITAN RTX)
    // the hardware graphics cards (DXGI on Windows; empty elsewhere and when DXGI fails). SA_GRAPHICS_GPUS replaces the
    // answer for screenshots and tests: "vendor:name;vendor:name" (hex vendor), "none" for no card
    std::vector<Adapter> adapters();

    // what the game folder says about the build. -1: not known (a build_info.json from before these keys)
    struct BuildInfo
    {
        bool built = false; // sa.exe is there
        int vulkan = -1;    // build_info.json "rhi_vulkan"
        int dlss = -1;      // build_info.json "streamline" (SA_STREAMLINE with the Vulkan renderer)
    };
    BuildInfo readBuildInfo(const std::filesystem::path &gameDir, const std::string &exeName);

    struct Probe
    {
        bool windows = false;
        bool mac = false; // [sa] M1: the Mac block (MetalFX upscalers, MetalFX frame generation); set by the launcher, not by readProbe
        BuildInfo build;
        int dllsPresent = 0;  // of kDlssDlls next to sa.exe
        int fgDllsPresent = 0; // [sa] P3: of kFrameGenDlls next to sa.exe
        bool sdkReady = false; // deps-nvidia/streamline holds the headers and the 4 DLLs (Get DLSS files ran)
        bool gpusKnown = false;
        std::vector<Adapter> gpus;
        Choices choices;
    };
    // gameDir: the folder of sa.exe and sa.ini; sourceRoot: the tools' root (deps-nvidia/ is there)
    Probe readProbe(const std::filesystem::path &gameDir, const std::string &exeName, const std::filesystem::path &sourceRoot,
                bool windows, const std::vector<Adapter> &gpus, bool gpusKnown);

    std::filesystem::path sdkDir(const std::filesystem::path &sourceRoot);        // <root>/deps-nvidia/streamline
    std::filesystem::path licenceFile(const std::filesystem::path &sourceRoot);   // its bin/x64/nvngx_dlss.license.txt
    bool sdkReady(const std::filesystem::path &sourceRoot);
    // the launcher's build adds DLSS (SA_RHI_VULKAN=1 SA_STREAMLINE=1) when the player fetched the SDK: Windows, sdkReady
    std::vector<std::pair<std::string, std::string>> buildEnv(const std::filesystem::path &sourceRoot, bool windows);
    // the task Get DLSS files runs (after python -I): <depsPy> streamline --game-dir <gameDir>
    std::vector<std::string> fetchArgs(const std::string &depsPy, const std::filesystem::path &gameDir);

    enum class Dlss
    {
        NotHere,      // not Windows: the block is not shown
        NoRtx,        // the PC's cards are known and none is an NVIDIA RTX
        NoBuildSupport, // the game was built without SA_STREAMLINE
        NotBuilt,     // no game yet: the files can come first, the build then adds DLSS
        FilesMissing, // DLSS is built in, DLLs are missing next to sa.exe
        NeedsVulkan,  // everything there, the renderer is D3D11
        Ready,        // everything there; `chosen` says whether the game starts with DLSS
    };
    struct Status
    {
        Dlss state = Dlss::NotHere;
        bool good = false;       // the green dot
        bool offerGet = false;   // the Get DLSS files button
        bool rebuild = false;    // the files are here, the build has no DLSS: build again
        bool chosen = false;     // display.upscaler is DLSS
        bool guessed = false;    // build_info.json did not say: judged from the DLLs next to sa.exe
        int missing = 0;         // DLLs missing next to sa.exe
        std::string gpu;         // the RTX card's name, or the first card's
        std::string text;        // the status line (translated)
        std::string detail;      // one line more: what to do (translated; may be empty)
    };
    Status dlssStatus(const Probe &p);
    // the build offers DLSS in the upscaler choice (built in, or not known and the DLLs are there)
    bool dlssBuiltIn(const Probe &p);
    // the build has the Vulkan renderer (known, or not known: offered, the game falls back to D3D11 when it lacks it)
    bool vulkanOffered(const Probe &p);
}
