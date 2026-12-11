// The Graphics block's model (graphics.h).
#include "graphics.h"

#include "core/i18n.h"
#include "json.h"
#include "settings/profiles.h" // parseIni / setKeys / kDefaultsVersion: the sa.ini text the game keeps
#include "util/env.h"          // SA_GRAPHICS_GPUS (the one parser)
#include "util/file_io.h"      // sa_util::readFile
#include "util/str.h"          // sa_util::lower

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dxgi.h>
#endif

namespace fs = std::filesystem;

namespace launcher::graphics
{
    Choices readChoices(const std::string &iniText)
    {
        Choices c;
        for (const auto &[k, v] : settings::profiles::parseIni(iniText))
        {
            if (k == kRendererKey && !v.empty())
                c.renderer = std::atoi(v.c_str());
            else if (k == kUpscalerKey && !v.empty())
                c.upscaler = std::atoi(v.c_str());
            else if (k == kFrameGenKey && !v.empty()) // [sa] P3
                c.framegen = std::atoi(v.c_str());
            else if (k == kReflexKey && !v.empty()) // [sa] Reflex
                c.reflex = std::atoi(v.c_str());
        }
        return c;
    }

    std::string writeChoices(const std::string &iniText, const Choices &choices)
    {
        std::vector<std::pair<std::string, std::string>> keys;
        if (choices.renderer >= 0)
            keys.push_back({kRendererKey, std::to_string(choices.renderer)});
        keys.push_back({kUpscalerKey, std::to_string(choices.upscaler)});
        if (choices.framegen >= 0) // [sa] P3
            keys.push_back({kFrameGenKey, std::to_string(choices.framegen)});
        if (choices.reflex >= 0) // [sa] Reflex
            keys.push_back({kReflexKey, std::to_string(choices.reflex)});
        if (settings::profiles::parseIni(iniText).empty()) // a new sa.ini: the game's first-install mark (profiles.h)
            keys.push_back({"defaults.version", std::to_string(settings::profiles::kDefaultsVersion)});
        return settings::profiles::setKeys(iniText, keys);
    }

    bool isRtx(const Adapter &a)
    {
        if (a.vendor != 0x10DE)
            return false;
        const std::string n = sa_util::lower(a.name);
        for (size_t at = n.find("rtx"); at != std::string::npos; at = n.find("rtx", at + 1))
        {
            const bool before = at == 0 || !std::isalnum(static_cast<unsigned char>(n[at - 1]));
            const bool after = at + 3 >= n.size() || !std::isalpha(static_cast<unsigned char>(n[at + 3]));
            if (before && after)
                return true;
        }
        return false;
    }

    std::vector<Adapter> adapters()
    {
        std::vector<Adapter> out;
        if (const char *forced = sa_env::nonEmpty("SA_GRAPHICS_GPUS"))
        {
            std::istringstream in(forced);
            for (std::string item; std::getline(in, item, ';');)
            {
                const size_t colon = item.find(':');
                if (item == "none" || colon == std::string::npos)
                    continue;
                out.push_back({static_cast<unsigned>(std::strtoul(item.substr(0, colon).c_str(), nullptr, 16)), item.substr(colon + 1)});
            }
            return out;
        }
#ifdef _WIN32
        // CreateDXGIFactory1 from dxgi.dll by name: no import, nothing of NVIDIA's (the driver's own DLLs load only when a
        // device is made, and none is)
        using Create = HRESULT(WINAPI *)(REFIID, void **);
        HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
        if (!dxgi)
            return out;
        auto create = reinterpret_cast<Create>(reinterpret_cast<void *>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
        IDXGIFactory1 *factory = nullptr;
        if (create && SUCCEEDED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) && factory)
        {
            IDXGIAdapter1 *adapter = nullptr;
            for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i)
            {
                DXGI_ADAPTER_DESC1 desc{};
                if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
                {
                    std::string name;
                    const int n = WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, nullptr, 0, nullptr, nullptr);
                    if (n > 1)
                    {
                        name.resize(static_cast<size_t>(n - 1));
                        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name.data(), n, nullptr, nullptr);
                    }
                    out.push_back({desc.VendorId, name});
                }
                adapter->Release();
            }
            factory->Release();
        }
        FreeLibrary(dxgi);
#endif
        return out;
    }

    BuildInfo readBuildInfo(const fs::path &gameDir, const std::string &exeName)
    {
        BuildInfo b;
        std::error_code ec;
        b.built = fs::is_regular_file(gameDir / exeName, ec);
        bool ok = false;
        const Json info = Json::parse(sa_util::readFile(gameDir / "build_info.json"), &ok);
        if (ok && info.isObject())
        {
            if (info["rhi_vulkan"].type() == Json::Type::Bool)
                b.vulkan = info["rhi_vulkan"].boolean() ? 1 : 0;
            if (info["streamline"].type() == Json::Type::Bool)
                b.dlss = info["streamline"].boolean() ? 1 : 0;
        }
        return b;
    }

    fs::path sdkDir(const fs::path &sourceRoot) { return sourceRoot / "deps-nvidia" / "streamline"; }

    fs::path licenceFile(const fs::path &sourceRoot) { return sdkDir(sourceRoot) / "bin" / "x64" / "nvngx_dlss.license.txt"; }

    bool sdkReady(const fs::path &sourceRoot)
    {
        if (sourceRoot.empty())
            return false;
        const fs::path dir = sdkDir(sourceRoot);
        std::error_code ec;
        if (!fs::is_regular_file(dir / "include" / "sl.h", ec))
            return false;
        for (const char *dll : kDlssDlls)
            if (!fs::is_regular_file(dir / "bin" / "x64" / dll, ec))
                return false;
        return true;
    }

    std::vector<std::pair<std::string, std::string>> buildEnv(const fs::path &sourceRoot, bool windows)
    {
        if (!windows || !sdkReady(sourceRoot))
            return {};
        return {{"SA_RHI_VULKAN", "1"}, {"SA_STREAMLINE", "1"}};
    }

    std::vector<std::string> fetchArgs(const std::string &depsPy, const fs::path &gameDir)
    {
        const std::u8string dir = gameDir.u8string();
        return {depsPy, "streamline", "--game-dir", std::string(dir.begin(), dir.end())};
    }

    Probe readProbe(const fs::path &gameDir, const std::string &exeName, const fs::path &sourceRoot, bool windows,
                const std::vector<Adapter> &gpus, bool gpusKnown)
    {
        Probe p;
        p.windows = windows;
        p.build = readBuildInfo(gameDir, exeName);
        std::error_code ec;
        for (const char *dll : kDlssDlls)
            p.dllsPresent += fs::is_regular_file(gameDir / dll, ec) ? 1 : 0;
        for (const char *dll : kFrameGenDlls) // [sa] P3
            p.fgDllsPresent += fs::is_regular_file(gameDir / dll, ec) ? 1 : 0;
        p.sdkReady = sdkReady(sourceRoot);
        p.gpus = gpus;
        p.gpusKnown = gpusKnown;
        p.choices = readChoices(sa_util::readFile(gameDir / "sa.ini"));
        return p;
    }

    bool dlssBuiltIn(const Probe &p)
    {
        // the build copies the DLLs only when DLSS is built in (CMakeLists.txt sa_streamline_dlls): with build_info.json
        // silent, all four next to sa.exe say it is
        return p.build.dlss == 1 || (p.build.dlss < 0 && p.dllsPresent == kDlssDllCount);
    }

    bool vulkanOffered(const Probe &p) { return p.windows && p.build.vulkan != 0; }

    Status dlssStatus(const Probe &p)
    {
        Status s;
        s.missing = kDlssDllCount - p.dllsPresent;
        s.chosen = p.choices.upscaler == kUpscaleDlss;
        if (!p.windows)
            return s;
        const Adapter *rtx = nullptr;
        for (const Adapter &a : p.gpus)
            if (isRtx(a) && !rtx)
                rtx = &a;
        s.gpu = rtx ? rtx->name : p.gpus.empty() ? std::string() : p.gpus.front().name;
        if (p.gpusKnown && !rtx)
        {
            s.state = Dlss::NoRtx;
            s.text = tr("Needs an NVIDIA RTX GPU");
            s.detail = p.gpus.empty() ? tr("No graphics card was found.") : trf("This PC has: {0}. FSR 1 works on every card.", {s.gpu});
            return s;
        }
        const std::string found = p.gpusKnown ? tr("NVIDIA RTX found") : tr("GPU not checked");
        if (p.build.built && p.build.dlss == 0)
        {
            s.state = Dlss::NoBuildSupport;
            s.text = tr("This build doesn't include DLSS");
            s.offerGet = !p.sdkReady;
            s.rebuild = p.sdkReady;
            s.detail = tr("Build the game again to add DLSS.");
            return s;
        }
        if (!p.build.built)
        {
            s.state = Dlss::NotBuilt;
            s.good = p.sdkReady;
            s.offerGet = !p.sdkReady;
            s.text = p.sdkReady ? tr("DLSS files downloaded: the build adds DLSS") : tr("Optional: get the DLSS files before the build");
            return s;
        }
        if (p.dllsPresent < kDlssDllCount)
        {
            s.state = Dlss::FilesMissing;
            s.guessed = p.build.dlss < 0;
            s.offerGet = true;
            s.text = tr("DLSS files missing");
            s.detail = s.missing == kDlssDllCount ? tr("The 4 NVIDIA DLLs are not next to the game.")
                                                  : trf("{0} of 4 NVIDIA DLLs are missing.", {std::to_string(s.missing)});
            return s;
        }
        s.guessed = p.build.dlss < 0;
        if (p.choices.renderer != kVulkan)
        {
            s.state = Dlss::NeedsVulkan;
            s.text = tr("Needs the Vulkan renderer");
            s.detail = tr("Choose Vulkan as the renderer: DLSS runs on Vulkan only.");
            return s;
        }
        s.state = Dlss::Ready;
        s.good = true;
        s.text = trf("Ready ({0}, DLSS files present)", {found});
        s.detail = s.chosen ? tr("The game starts with DLSS.") : tr("Choose DLSS as the upscaler to use it.");
        return s;
    }
}
