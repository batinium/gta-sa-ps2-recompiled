// [sa] See streamline_vk.h. The only file that includes Streamline's headers (the SDK from tools/deps.py streamline, never in
// git); sl.interposer.dll is loaded at run time (no import library: a run without DLSS never opens it), its functions taken
// with GetProcAddress (so the SDK's inline helpers, which call slGetFeatureFunction by name, are not used).
#include "rhi/vulkan/streamline_vk.h"

#include "rhi/framegen_pace.h" // reflexModeFor
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/u8path.h" // sa_util::u8 (a path as UTF-8)

#include <windows.h>
#include <vulkan/vulkan_win32.h> // [sa] P3: VkWin32SurfaceCreateInfoKHR (createSurface)

#include <sl.h>
#include <sl_dlss.h>
#include <sl_dlss_g.h> // [sa] P3: frame generation, Reflex, PCL markers
#include <sl_pcl.h>
#include <sl_reflex.h>
#include <sl_helpers_vk.h>
#include <sl_security.h>
#include <softpub.h>
#include <wintrust.h>
#include <cwchar>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace rhi::slvk
{
    namespace
    {
        // the interposer's exports this file calls
        struct Api
        {
            HMODULE module = nullptr;
            PFun_slInit *init = nullptr;
            PFun_slShutdown *shutdown = nullptr;
            PFun_slGetFeatureRequirements *requirements = nullptr;
            PFun_slGetFeatureVersion *version = nullptr;
            PFun_slIsFeatureSupported *supported = nullptr;
            PFun_slSetVulkanInfo *setVulkanInfo = nullptr;
            PFun_slGetNewFrameToken *frameToken = nullptr;
            PFun_slSetConstants *setConstants = nullptr;
            PFun_slSetTagForFrame *setTags = nullptr;
            PFun_slEvaluateFeature *evaluate = nullptr;
            PFun_slFreeResources *freeResources = nullptr;
            PFun_slGetFeatureFunction *featureFunction = nullptr;
            PFun_slDLSSGetOptimalSettings *optimal = nullptr;
            PFun_slDLSSSetOptions *setOptions = nullptr;
            PFN_vkGetInstanceProcAddr gipa = nullptr;
            // [sa] P3: DLSS-G / Reflex / PCL (slGetFeatureFunction after slSetVulkanInfo)
            PFun_slDLSSGGetState *fgState = nullptr;
            PFun_slDLSSGSetOptions *fgOptions = nullptr;
            PFun_slReflexSetOptions *reflexOptions = nullptr;
            PFun_slReflexSleep *reflexSleep = nullptr;
            PFun_slPCLSetMarker *pclMarker = nullptr;
        };

        struct State
        {
            std::mutex mutex;
            bool tried = false;
            bool live = false;       // slInit succeeded and slShutdown not called yet
            bool deviceOk = false;   // deviceMade: DLSS runs on this GPU and driver
            std::string why;         // why DLSS cannot run (load, requirements, device)
            Api api;
            sl::FeatureRequirements reqs{};
            bool haveReqs = false;
            // [sa] P3: DLSS Frame Generation
            int fgWanted = 0;          // requestFrameGen: 2..4 asked for at the start
            bool fgOffscreen = false;  // no swapchain: never runs
            bool fgLoaded = false;     // slInit loaded DLSS-G, Reflex, PCL
            bool fgReady = false;      // deviceMade: DLSS-G supported on this GPU, its functions found
            std::string fgWhy;
            sl::FeatureRequirements reqsG{}, reqsR{};
            bool haveReqsG = false, haveReqsR = false;
            uint32_t computeFamily = 0, computeStart = 1, graphicsStart = 1;
            sl::FrameToken *token = nullptr; // the frame being rendered / presented (the device's thread): claimLocked
            uint32_t frameIndex = 0;
            // [sa] Reflex as its own feature (requestReflex): loaded with DLSS Super Resolution alone too. The game thread starts a frame
            // (latencyMark FrameStart: token, sleep, simulation start) and the device's thread claims the oldest one for its markers
            int reflexWanted = 0;      // requestReflex: 1 / 2 asked for at the start
            int reflexRequested = 0;   // the user's mode now (0 Off, 1 On, 2 On + Boost)
            bool reflexLoaded = false; // slInit loaded Reflex and PCL
            bool reflexReady = false;  // deviceMade: Reflex supported on this GPU, its functions found
            std::string reflexWhy;
            int reflexApplied = -1;    // the effective mode last given to slReflexSetOptions
            bool threadMarkers = true; // SA_REFLEX_THREADS=0: the device's thread sends every marker (the old placement)
            struct Slot
            {
                sl::FrameToken *token = nullptr;
                uint32_t index = 0;
                bool simEnded = false;
            };
            std::deque<Slot> pending;  // frames the game thread started, not yet claimed by the device
            Slot cur;                  // the claimed frame
            bool haveCur = false;
            uint32_t openIndex = 0, sampledIndex = 0; // the game thread's frame in progress, the one whose input was marked
            uint64_t markerFrames = 0; // frames claimed from the game thread (not made by the device itself)
            int multiplier = 0, applied = -1; // asked for / last given to slDLSSGSetOptions (-1 none yet)
            bool held = false;         // [sa] the base frame rate guard holds frame generation off (multiplier stays)
            uint32_t limitUs = 0, limitApplied = ~0u;
            int maxGenerated = 0;      // numFramesToGenerateMax
            uint32_t status = 0, statusLogged = ~0u;
            uint64_t frames = 0, presented = 0;
            uint64_t winFrames = 0, winPresented = 0;
            int64_t winStartNs = 0;
            double realFps = 0.0, shownFps = 0.0;
            bool running = false, tagged = false;
            int failures = 0;
        };
        State g;

        const char *resultName(sl::Result r)
        {
            switch (r)
            {
            case sl::Result::eOk: return "ok";
            case sl::Result::eErrorIO: return "eErrorIO";
            case sl::Result::eErrorDriverOutOfDate: return "eErrorDriverOutOfDate (the NVIDIA driver is too old)";
            case sl::Result::eErrorOSOutOfDate: return "eErrorOSOutOfDate";
            case sl::Result::eErrorOSDisabledHWS: return "eErrorOSDisabledHWS (hardware-accelerated GPU scheduling off)";
            case sl::Result::eErrorDeviceNotCreated: return "eErrorDeviceNotCreated";
            case sl::Result::eErrorNoSupportedAdapterFound: return "eErrorNoSupportedAdapterFound (no NVIDIA RTX GPU)";
            case sl::Result::eErrorAdapterNotSupported: return "eErrorAdapterNotSupported (this GPU has no DLSS)";
            case sl::Result::eErrorNoPlugins: return "eErrorNoPlugins (sl.dlss.dll not found or not signed)";
            case sl::Result::eErrorVulkanAPI: return "eErrorVulkanAPI";
            case sl::Result::eErrorNGXFailed: return "eErrorNGXFailed (nvngx_dlss.dll / the driver's NGX)";
            case sl::Result::eErrorMissingInputParameter: return "eErrorMissingInputParameter";
            case sl::Result::eErrorNotInitialized: return "eErrorNotInitialized";
            case sl::Result::eErrorInitNotCalled: return "eErrorInitNotCalled";
            case sl::Result::eErrorInvalidParameter: return "eErrorInvalidParameter";
            case sl::Result::eErrorMissingConstants: return "eErrorMissingConstants";
            case sl::Result::eErrorMissingOrInvalidAPI: return "eErrorMissingOrInvalidAPI";
            case sl::Result::eErrorFeatureMissing: return "eErrorFeatureMissing (DLSS not loaded)";
            case sl::Result::eErrorFeatureNotSupported: return "eErrorFeatureNotSupported (GPU / driver)";
            case sl::Result::eErrorFeatureFailedToLoad: return "eErrorFeatureFailedToLoad";
            case sl::Result::eErrorInvalidState: return "eErrorInvalidState";
            case sl::Result::eWarnOutOfVRAM: return "eWarnOutOfVRAM";
            default: break;
            }
            static thread_local char buf[32];
            std::snprintf(buf, sizeof(buf), "sl::Result %d", static_cast<int>(r));
            return buf;
        }

        // Streamline's own log lines, in the game's log
        void logMessage(sl::LogType type, const char *msg)
        {
            static std::atomic<int> lines{0};
            static const bool verbose = sa_env::is1("SA_STREAMLINE_VERBOSE"); // [sa] P3: every line then (else the first 400 info lines)
            if (!msg || (type == sl::LogType::eInfo && !verbose && lines.load() > 400))
                return;
            ++lines;
            const size_t n = std::strlen(msg);
            std::fprintf(stderr, "[streamline] %s%.*s\n", type == sl::LogType::eError ? "error: " : type == sl::LogType::eWarn ? "warning: " : "",
                         static_cast<int>(n && msg[n - 1] == '\n' ? n - 1 : n), msg);
        }

        std::wstring exeFolder()
        {
            wchar_t path[MAX_PATH * 2] = {};
            const DWORD n = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
            std::wstring p(path, n);
            const size_t slash = p.find_last_of(L"\\/");
            return slash == std::wstring::npos ? std::wstring(L".") : p.substr(0, slash);
        }

        // A file whose Authenticode signature is valid (WinVerifyTrust, no UI, no network revocation check) and whose signer
        // is "NVIDIA Corporation": nvngx_dlss.dll carries NVIDIA's ordinary code signature, not Streamline's own second one
        // that sl::security::verifyEmbeddedSignature checks on the sl.*.dll modules
        bool signedByNvidia(const std::wstring &path)
        {
            WINTRUST_FILE_INFO file{};
            file.cbStruct = sizeof(file);
            file.pcwszFilePath = path.c_str();
            WINTRUST_DATA data{};
            data.cbStruct = sizeof(data);
            data.dwUIChoice = WTD_UI_NONE;
            data.fdwRevocationChecks = WTD_REVOKE_NONE;
            data.dwUnionChoice = WTD_CHOICE_FILE;
            data.pFile = &file;
            data.dwStateAction = WTD_STATEACTION_VERIFY;
            data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
            GUID policy = WINTRUST_ACTION_GENERIC_VERIFY_V2;
            bool ok = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &policy, &data) == ERROR_SUCCESS;
            if (ok)
            {
                ok = false;
                if (CRYPT_PROVIDER_DATA *prov = WTHelperProvDataFromStateData(data.hWVTStateData))
                    if (CRYPT_PROVIDER_SGNR *signer = WTHelperGetProvSignerFromChain(prov, 0, FALSE, 0))
                        if (signer->csCertChain && signer->pasCertChain && signer->pasCertChain[0].pCert)
                        {
                            wchar_t name[256] = {};
                            CertGetNameStringW(signer->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
                            ok = std::wcscmp(name, L"NVIDIA Corporation") == 0;
                        }
            }
            data.dwStateAction = WTD_STATEACTION_CLOSE;
            WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &policy, &data);
            return ok;
        }

        template <typename F>
        bool take(HMODULE m, const char *name, F *&out)
        {
            out = reinterpret_cast<F *>(reinterpret_cast<void *>(GetProcAddress(m, name)));
            return out != nullptr;
        }

        PFN_vkGetInstanceProcAddr loadLocked()
        {
            const std::wstring dir = exeFolder();
            // the DLLs DLSS needs, next to sa.exe (the build copies them there from the SDK's bin/x64): each one present and
            // signed by NVIDIA (sl_security.h: WinVerifyTrust plus NVIDIA's own certificate) before the first is loaded
            std::vector<const wchar_t *> files = {L"sl.interposer.dll", L"sl.common.dll", L"sl.dlss.dll", L"nvngx_dlss.dll"};
            // [sa] P3: frame generation's own DLLs, only when it was asked for; one missing: DLSS without frame generation
            // [sa] Reflex and PCL are their own group (Reflex alone: the user's setting; frame generation needs them), DLSS-G's two on top
            const wchar_t *reflexFiles[] = {L"sl.reflex.dll", L"sl.pcl.dll", L"NvLowLatencyVk.dll"};
            const wchar_t *fgFiles[] = {L"sl.dlss_g.dll", L"nvngx_dlssg.dll"};
            bool fg = g.fgWanted >= 2;
            bool reflex = fg || g.reflexWanted > 0;
            if ((fg || reflex) && g.fgOffscreen)
            {
                g.fgWhy = "no swapchain: the window is hidden (off-screen rendering); frame generation needs a shown window";
                g.reflexWhy = "no swapchain: the window is hidden (off-screen rendering)";
                fg = reflex = false;
            }
            auto addGroup = [&](const wchar_t *const *list, size_t n, bool &flag, std::string &whyOut) {
                if (!flag)
                    return;
                std::vector<const wchar_t *> add;
                for (size_t i = 0; i < n; ++i)
                {
                    const std::wstring path = dir + L"\\" + list[i];
                    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
                    {
                        whyOut = sa_util::u8(list[i]) + " not found next to sa.exe (python tools/deps.py streamline --game-dir <folder of sa.exe>)";
                        flag = false;
                        return;
                    }
                    add.push_back(list[i]);
                }
                files.insert(files.end(), add.begin(), add.end());
            };
            addGroup(reflexFiles, std::size(reflexFiles), reflex, g.reflexWhy);
            if (!reflex && fg)
            {
                g.fgWhy = "Reflex is needed for frame generation: " + g.reflexWhy;
                fg = false;
            }
            addGroup(fgFiles, std::size(fgFiles), fg, g.fgWhy);
            for (const wchar_t *f : files)
            {
                const std::wstring path = dir + L"\\" + f;
                if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
                {
                    g.why = sa_util::u8(f) + " not found next to sa.exe (python tools/deps.py streamline, then build with SA_STREAMLINE=1)";
                    return nullptr;
                }
                const bool slModule = std::wcsncmp(f, L"sl.", 3) == 0;
                if (slModule ? !sl::security::verifyEmbeddedSignature(path.c_str()) : !signedByNvidia(path))
                {
                    g.why = "signature check failed: " + sa_util::u8(f) + " is not signed by NVIDIA";
                    return nullptr;
                }
            }
            const std::wstring interposer = dir + L"\\sl.interposer.dll";
            HMODULE m = LoadLibraryW(interposer.c_str());
            if (!m)
            {
                g.why = "sl.interposer.dll could not be loaded (error " + std::to_string(GetLastError()) + ")";
                return nullptr;
            }
            Api &a = g.api;
            a.module = m;
            const bool all = take(m, "slInit", a.init) && take(m, "slShutdown", a.shutdown) &&
                             take(m, "slGetFeatureRequirements", a.requirements) && take(m, "slGetFeatureVersion", a.version) &&
                             take(m, "slIsFeatureSupported", a.supported) && take(m, "slSetVulkanInfo", a.setVulkanInfo) &&
                             take(m, "slGetNewFrameToken", a.frameToken) && take(m, "slSetConstants", a.setConstants) &&
                             take(m, "slSetTagForFrame", a.setTags) && take(m, "slEvaluateFeature", a.evaluate) &&
                             take(m, "slFreeResources", a.freeResources) && take(m, "slGetFeatureFunction", a.featureFunction) &&
                             take(m, "vkGetInstanceProcAddr", a.gipa);
            if (!all)
            {
                g.why = "sl.interposer.dll lacks the functions this build calls (another Streamline version?)";
                FreeLibrary(m);
                a = Api{};
                return nullptr;
            }
            const wchar_t *paths[] = {dir.c_str()};
            std::vector<sl::Feature> features = {sl::kFeatureDLSS};
            if (reflex) // [sa] Reflex, PCL (and with frame generation DLSS-G)
            {
                features.push_back(sl::kFeatureReflex);
                features.push_back(sl::kFeaturePCL);
            }
            if (fg)
                features.push_back(sl::kFeatureDLSS_G);
            sl::Preferences pref{};
            pref.renderAPI = sl::RenderAPI::eVulkan;
            // manual hooking (the SDK's recommended way for Vulkan), the host restores its own command-buffer state; no
            // over-the-air updates and no downloaded plugins: only the signed DLLs next to sa.exe run. Tags per frame
            // (slSetTagForFrame needs eUseFrameBasedResourceTagging)
            pref.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking |
                         sl::PreferenceFlags::eUseFrameBasedResourceTagging;
            pref.featuresToLoad = features.data();
            pref.numFeaturesToLoad = static_cast<uint32_t>(features.size()); // [sa] P3: Reflex / PCL for Reflex or frame generation, DLSS-G for frame generation
            pref.pathsToPlugins = paths;
            pref.numPathsToPlugins = 1;
            pref.pathToLogsAndData = nullptr; // no log file: the lines come to logMessage
            pref.logLevel = sa_env::is1("SA_STREAMLINE_VERBOSE") ? sl::LogLevel::eVerbose : sl::LogLevel::eDefault;
            pref.logMessageCallback = logMessage;
            // no NVIDIA application id: a custom engine with a version and a project id (a GUID of this project's own, made
            // 2026-11-30); without the project id NGX refused to start ("Please provide correct application id", RTX 5090)
            pref.engine = sl::EngineType::eCustom;
            pref.engineVersion = "1.0.0";
            pref.projectId = "693709d9-c9e3-4f79-8c58-e99b03d9ced6";
            const sl::Result r = a.init(pref, sl::kSDKVersion);
            if (r != sl::Result::eOk)
            {
                g.why = std::string("slInit failed (") + resultName(r) + ")";
                FreeLibrary(m);
                a = Api{};
                return nullptr;
            }
            g.live = true;
            g.threadMarkers = sa_env::defaultOn("SA_REFLEX_THREADS"); // [sa] SA_REFLEX_THREADS=0: every marker from the device's thread (old)
            if (a.requirements(sl::kFeatureDLSS, g.reqs) == sl::Result::eOk)
                g.haveReqs = true;
            if (reflex) // [sa] Reflex and PCL (its own feature; frame generation needs them)
            {
                g.reflexLoaded = true;
                g.haveReqsR = a.requirements(sl::kFeatureReflex, g.reqsR) == sl::Result::eOk;
                if (!g.haveReqsR || !(g.reqsR.flags & sl::FeatureRequirementFlags::eVulkanSupported))
                {
                    g.reflexWhy = g.haveReqsR ? "Reflex does not support Vulkan in this Streamline" : "Reflex's requirements could not be read";
                    g.reflexLoaded = false;
                    if (fg)
                    {
                        g.fgWhy = "Reflex is needed for frame generation: " + g.reflexWhy;
                        fg = false;
                    }
                }
                else
                    std::fprintf(stderr, "[streamline] Reflex requirements: %u device extensions\n", g.reqsR.vkNumDeviceExtensions);
            }
            if (fg) // [sa] P3
            {
                g.fgLoaded = true;
                g.haveReqsG = a.requirements(sl::kFeatureDLSS_G, g.reqsG) == sl::Result::eOk;
                if (!g.haveReqsG || !(g.reqsG.flags & sl::FeatureRequirementFlags::eVulkanSupported))
                {
                    g.fgWhy = g.haveReqsG ? "DLSS Frame Generation does not support Vulkan in this Streamline" : "DLSS-G's requirements could not be read";
                    g.fgLoaded = false;
                }
                else
                    std::fprintf(stderr, "[streamline] DLSS-G requirements: %u device / %u instance extensions, %u+%u features, queues %u compute "
                                         "%u graphics %u optical flow; Reflex: %u device extensions\n",
                                 g.reqsG.vkNumDeviceExtensions, g.reqsG.vkNumInstanceExtensions, g.reqsG.vkNumFeatures12, g.reqsG.vkNumFeatures13,
                                 g.reqsG.vkNumComputeQueuesRequired, g.reqsG.vkNumGraphicsQueuesRequired, g.reqsG.vkNumOpticalFlowQueuesRequired,
                                 g.haveReqsR ? g.reqsR.vkNumDeviceExtensions : 0u);
            }
            else if (g.fgWanted >= 2)
                std::fprintf(stderr, "[streamline] frame generation not loaded: %s\n", g.fgWhy.c_str());
            if (!g.haveReqs || !(g.reqs.flags & sl::FeatureRequirementFlags::eVulkanSupported))
                g.why = g.haveReqs ? "DLSS does not support Vulkan in this Streamline" : "DLSS's requirements could not be read (not loaded?)";
            const sl::Version &dv = g.reqs.driverVersionDetected, &dr = g.reqs.driverVersionRequired;
            std::fprintf(stderr, "[streamline] %d.%d.%d loaded from %s: DLSS requirements: driver %u.%u (needs %u.%u), %u device / %u "
                                 "instance extensions, %u+%u features, queues %u compute %u graphics%s%s\n",
                         SL_VERSION_MAJOR, SL_VERSION_MINOR, SL_VERSION_PATCH, sa_util::u8(dir).c_str(), dv.major, dv.minor, dr.major, dr.minor,
                         g.reqs.vkNumDeviceExtensions, g.reqs.vkNumInstanceExtensions, g.reqs.vkNumFeatures12, g.reqs.vkNumFeatures13,
                         g.reqs.vkNumComputeQueuesRequired, g.reqs.vkNumGraphicsQueuesRequired, g.why.empty() ? "" : "; ", g.why.c_str());
            return a.gipa;
        }

        // [sa] the requirements of every loaded feature: DLSS, and with frame generation DLSS-G and Reflex (g.mutex held)
        std::vector<const sl::FeatureRequirements *> allReqs()
        {
            std::vector<const sl::FeatureRequirements *> r = {&g.reqs};
            if (g.fgLoaded && g.haveReqsG)
                r.push_back(&g.reqsG);
            if ((g.fgLoaded || g.reflexLoaded) && g.haveReqsR)
                r.push_back(&g.reqsR);
            return r;
        }

        // `name` is in the list of extension names
        bool listed(const std::vector<const char *> &names, const char *name)
        {
            for (const char *e : names)
                if (std::strcmp(e, name) == 0)
                    return true;
            return false;
        }

        // [sa] The Reflex mode in use: the user's, at least On while frame generation is asked for (g.mutex held)
        int effectiveReflexLocked()
        {
            return rhi::fgpace::reflexModeFor(g.reflexRequested, g.fgLoaded && g.multiplier >= 2 && !g.held, g.reflexReady);
        }

        // [sa] The Reflex options as the user's mode and the frame limit want them, given to Reflex when they changed (g.mutex held)
        void applyReflexLocked()
        {
            if (!g.live || !g.reflexReady || !g.api.reflexOptions)
                return;
            const int mode = effectiveReflexLocked();
            if (g.reflexApplied == mode && g.limitApplied == g.limitUs)
                return;
            sl::ReflexOptions ro{};
            ro.mode = mode == 2 ? sl::ReflexMode::eLowLatencyWithBoost : mode == 1 ? sl::ReflexMode::eLowLatency : sl::ReflexMode::eOff;
            ro.frameLimitUs = g.limitUs;
            ro.useMarkersToOptimize = g.threadMarkers; // the markers are sent from the threads they belong to
            const sl::Result r = g.api.reflexOptions(ro);
            if (r != sl::Result::eOk)
            {
                std::fprintf(stderr, "[reflex] slReflexSetOptions failed (%s)\n", resultName(r));
                return;
            }
            if (g.reflexApplied != mode || g.limitApplied != g.limitUs)
                std::fprintf(stderr, "[reflex] mode %s%s, frame limit %u us\n", mode == 2 ? "on + boost" : mode == 1 ? "on" : "off",
                             g.fgLoaded && g.multiplier >= 2 && g.reflexRequested < 1 ? " (forced by frame generation)" : "", g.limitUs);
            g.reflexApplied = mode;
            g.limitApplied = g.limitUs;
        }

        // [sa] The device's thread's frame: the token of the oldest frame the game thread started (the game runs at most a frame or two
        // ahead of what is presented), or a frame of its own when the game thread started none (menus, SA_REFLEX_THREADS=0). g.mutex held.
        // False without Reflex or while it is off and no frame generation runs (no markers then).
        bool claimLocked()
        {
            if (g.haveCur)
                return true;
            if (!g.live || !g.reflexReady || (effectiveReflexLocked() == 0 && !g.fgReady))
                return false;
            while (g.pending.size() > 2)
                g.pending.pop_front();
            if (!g.pending.empty())
            {
                g.cur = g.pending.front();
                g.pending.pop_front();
                ++g.markerFrames;
            }
            else
            {
                const uint32_t index = ++g.frameIndex;
                sl::FrameToken *token = nullptr;
                if (g.api.frameToken(token, &index) != sl::Result::eOk || !token)
                    return false;
                g.cur = {token, index, false};
                g.api.pclMarker(sl::PCLMarker::eSimulationStart, *token);
            }
            g.haveCur = true;
            g.token = g.cur.token;
            return true;
        }
    }

    PFN_vkGetInstanceProcAddr load(std::string &why)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        if (!g.tried)
        {
            g.tried = true;
            loadLocked();
            if (!g.live)
                std::fprintf(stderr, "[streamline] not loaded: %s (DLSS falls back to FSR 1)\n", g.why.c_str());
        }
        why = g.why;
        return g.live ? g.api.gipa : nullptr;
    }

    bool loaded()
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        return g.live;
    }

    std::string why()
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        if (!g.tried)
            return "Streamline is loaded only when DLSS is chosen at the start: choose DLSS, then restart the game";
        if (g.why.empty() && !g.deviceOk)
            return "the Vulkan device was not made with Streamline";
        return g.why;
    }

    void instanceExtensions(std::vector<const char *> &exts)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        if (!g.live || !g.haveReqs)
            return;
        for (const sl::FeatureRequirements *r : allReqs())
            for (uint32_t i = 0; i < r->vkNumInstanceExtensions; ++i)
                if (!listed(exts, r->vkInstanceExtensions[i]))
                    exts.push_back(r->vkInstanceExtensions[i]);
    }

    bool deviceRequirements(VkPhysicalDevice physical, std::vector<const char *> &exts, VkPhysicalDeviceVulkan12Features &f12,
                            VkPhysicalDeviceVulkan13Features &f13)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        if (!g.live || !g.haveReqs)
            return false;
        uint32_t count = 0;
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
        std::vector<VkExtensionProperties> have(count);
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, have.data());
        std::string lacking;
        std::vector<const char *> add;
        auto need = [&](const sl::FeatureRequirements &r, std::string &missing) {
            for (uint32_t i = 0; i < r.vkNumDeviceExtensions; ++i)
            {
                const char *e = r.vkDeviceExtensions[i];
                const bool there = std::any_of(have.begin(), have.end(), [&](const VkExtensionProperties &p) { return std::strcmp(p.extensionName, e) == 0; });
                if (!there)
                    missing += (missing.empty() ? "" : ", ") + std::string(e);
                else if (!listed(exts, e) && !listed(add, e))
                    add.push_back(e);
            }
        };
        need(g.reqs, lacking);
        if (!lacking.empty())
        {
            g.why = "this GPU lacks the Vulkan extension(s) DLSS needs: " + lacking;
            return false;
        }
        if (g.fgLoaded || g.reflexLoaded) // [sa] P3: Reflex's and DLSS-G's; Reflex missing: DLSS alone, DLSS-G missing: DLSS with Reflex
        {
            std::string rLacking, gLacking;
            const size_t before = add.size();
            if (g.haveReqsR)
                need(g.reqsR, rLacking);
            const size_t mid = add.size();
            if (g.fgLoaded)
                need(g.reqsG, gLacking);
            if (!rLacking.empty())
            {
                add.resize(before);
                g.reflexWhy = "this GPU lacks the Vulkan extension(s) Reflex needs: " + rLacking;
                g.reflexLoaded = false;
                if (g.fgLoaded)
                    g.fgWhy = "this GPU lacks the Vulkan extension(s) DLSS Frame Generation needs (Reflex): " + rLacking;
                g.fgLoaded = false;
            }
            else if (!gLacking.empty())
            {
                add.resize(mid);
                g.fgWhy = "this GPU lacks the Vulkan extension(s) DLSS Frame Generation needs: " + gLacking;
                g.fgLoaded = false;
            }
        }
        exts.insert(exts.end(), add.begin(), add.end());
        // the 1.2 / 1.3 features DLSS asks for, each only where the GPU has it (sl_helpers_vk.h's merge)
        for (const sl::FeatureRequirements *req : allReqs())
        {
        VkPhysicalDeviceVulkan12Features want12 = sl::getVkPhysicalDeviceVulkan12Features(req->vkNumFeatures12, req->vkFeatures12);
        VkPhysicalDeviceVulkan13Features want13 = sl::getVkPhysicalDeviceVulkan13Features(req->vkNumFeatures13, req->vkFeatures13);
        VkPhysicalDeviceVulkan12Features sup12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceVulkan13Features sup13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        sup12.pNext = &sup13;
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f2.pNext = &sup12;
        vkGetPhysicalDeviceFeatures2(physical, &f2);
        void *const next12 = f12.pNext, *const next13 = f13.pNext; // the merge keeps sType / pNext, but to be sure
        sl::getMergedSupportedVkPhysicalDeviceVulkanFeatures(reinterpret_cast<VkBaseOutStructure *>(&f12),
                                                            reinterpret_cast<const VkBaseOutStructure *>(&want12),
                                                            reinterpret_cast<const VkBaseOutStructure *>(&sup12));
        sl::getMergedSupportedVkPhysicalDeviceVulkanFeatures(reinterpret_cast<VkBaseOutStructure *>(&f13),
                                                            reinterpret_cast<const VkBaseOutStructure *>(&want13),
                                                            reinterpret_cast<const VkBaseOutStructure *>(&sup13));
        f12.pNext = next12, f13.pNext = next13;
        }
        if (g.reqs.vkNumComputeQueuesRequired || g.reqs.vkNumGraphicsQueuesRequired || g.reqs.vkNumOpticalFlowQueuesRequired)
            std::fprintf(stderr, "[streamline] DLSS asks for %u compute / %u graphics / %u optical-flow queues more: not made "
                                 "(the game has one graphics queue)\n",
                         g.reqs.vkNumComputeQueuesRequired, g.reqs.vkNumGraphicsQueuesRequired, g.reqs.vkNumOpticalFlowQueuesRequired);
        return true;
    }

    void deviceMade(VkInstance instance, VkPhysicalDevice physical, VkDevice device, uint32_t queueFamily)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        if (!g.live)
            return;
        sl::VulkanInfo info{};
        info.device = device;
        info.instance = instance;
        info.physicalDevice = physical;
        // where Streamline's own queues would start: after the game's one (index 0); DLSS Super Resolution asks for none
        info.computeQueueFamily = info.graphicsQueueFamily = queueFamily;
        info.computeQueueIndex = info.graphicsQueueIndex = 1;
        if (g.fgLoaded || g.reflexLoaded) // [sa] P3: the queues the backend made for DLSS-G (setQueues); optical flow in interop mode (the default)
        {
            info.computeQueueFamily = g.computeFamily;
            info.computeQueueIndex = g.computeStart;
            info.graphicsQueueIndex = g.graphicsStart;
        }
        sl::Result r = g.api.setVulkanInfo(info);
        if (r != sl::Result::eOk)
        {
            g.why = std::string("slSetVulkanInfo failed (") + resultName(r) + ")";
            return;
        }
        sl::AdapterInfo adapter{};
        adapter.vkPhysicalDevice = physical;
        r = g.api.supported(sl::kFeatureDLSS, adapter);
        if (r != sl::Result::eOk)
        {
            if (g.why.empty())
                g.why = std::string("DLSS is not supported on this GPU / driver (") + resultName(r) + ")";
            std::fprintf(stderr, "[streamline] DLSS not available: %s\n", g.why.c_str());
            return;
        }
        // DLSS's own functions exist once the device is known
        if (g.api.featureFunction(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", reinterpret_cast<void *&>(g.api.optimal)) != sl::Result::eOk ||
            g.api.featureFunction(sl::kFeatureDLSS, "slDLSSSetOptions", reinterpret_cast<void *&>(g.api.setOptions)) != sl::Result::eOk)
        {
            g.api.optimal = nullptr, g.api.setOptions = nullptr;
            if (g.why.empty())
                g.why = "sl.dlss.dll did not start (slGetFeatureFunction)";
        }
        sl::FeatureVersion v{};
        g.api.version(sl::kFeatureDLSS, v);
        g.deviceOk = g.why.empty();
        auto fn = [](sl::Feature f, const char *name, auto *&out) {
            return g.api.featureFunction(f, name, reinterpret_cast<void *&>(out)) == sl::Result::eOk && out;
        };
        if (g.fgLoaded || g.reflexLoaded) // [sa] Reflex (its own feature; DLSS-G needs it), then DLSS-G on this GPU
        {
            const sl::Result rr = g.api.supported(sl::kFeatureReflex, adapter);
            if (rr != sl::Result::eOk)
                g.reflexWhy = std::string("Reflex is not supported on this GPU / driver (") + resultName(rr) + ")";
            else if (!fn(sl::kFeatureReflex, "slReflexSetOptions", g.api.reflexOptions) || !fn(sl::kFeatureReflex, "slReflexSleep", g.api.reflexSleep) ||
                     !fn(sl::kFeaturePCL, "slPCLSetMarker", g.api.pclMarker))
                g.reflexWhy = "sl.reflex.dll / sl.pcl.dll did not start (slGetFeatureFunction)";
            else
            {
                g.reflexReady = true;
                g.reflexApplied = -1;
                applyReflexLocked(); // the user's mode (and the frame limit) now
                g.reflexReady = g.reflexApplied >= 0;
                if (!g.reflexReady)
                    g.reflexWhy = "slReflexSetOptions failed";
            }
            std::fprintf(stderr, "[streamline] Reflex %s%s%s (mode %d, markers from the %s)\n", g.reflexReady ? "available" : "not available",
                         g.reflexWhy.empty() ? "" : ": ", g.reflexWhy.c_str(), g.reflexApplied,
                         g.threadMarkers ? "game / render / present threads" : "present thread only");
        }
        if (g.fgLoaded) // [sa] P3: DLSS-G on this GPU and its functions
        {
            const sl::Result fr = g.api.supported(sl::kFeatureDLSS_G, adapter);
            if (!g.reflexReady)
                g.fgWhy = "Reflex is not available: " + g.reflexWhy;
            else if (fr != sl::Result::eOk)
                g.fgWhy = std::string("DLSS Frame Generation is not supported on this GPU / driver (") + resultName(fr) + ")";
            else if (!fn(sl::kFeatureDLSS_G, "slDLSSGGetState", g.api.fgState) || !fn(sl::kFeatureDLSS_G, "slDLSSGSetOptions", g.api.fgOptions))
                g.fgWhy = "sl.dlss_g.dll did not start (slGetFeatureFunction)";
            else
            {
                sl::DLSSGState st{};
                g.api.fgState(sl::ViewportHandle(0), st, nullptr);
                g.maxGenerated = static_cast<int>(st.numFramesToGenerateMax);
                g.fgReady = true;
                std::fprintf(stderr, "[streamline] DLSS Frame Generation available: up to %dx on this GPU, Reflex on\n", g.maxGenerated + 1);
            }
            if (!g.fgReady)
                std::fprintf(stderr, "[streamline] frame generation off: %s\n", g.fgWhy.c_str());
        }
        std::fprintf(stderr, "[streamline] DLSS %s on this GPU (Streamline %u.%u.%u, NGX %u.%u.%u)%s%s\n", g.deviceOk ? "available" : "not available",
                     v.versionSL.major, v.versionSL.minor, v.versionSL.build, v.versionNGX.major, v.versionNGX.minor, v.versionNGX.build,
                     g.why.empty() ? "" : ": ", g.why.c_str());
    }

    PFN_vkQueuePresentKHR presentProxy()
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        if (!g.live || !g.api.module)
            return nullptr;
        return reinterpret_cast<PFN_vkQueuePresentKHR>(reinterpret_cast<void *>(GetProcAddress(g.api.module, "vkQueuePresentKHR")));
    }

    void deviceGone()
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        if (!g.live)
            return;
        const sl::Result r = g.api.shutdown();
        g.live = false;
        g.deviceOk = false;
        g.why = "Streamline was shut down with the renderer";
        std::fprintf(stderr, "[streamline] shut down (%s)\n", resultName(r));
        // the module stays loaded: volk's function pointers point into it until the process ends
    }

    namespace
    {
        // the DLSS mode for a render size: the one whose input range (slDLSSGetOptimalSettings) holds it, its optimal size
        // nearest; 67 % ~ Quality, 58 % ~ Balanced, 50 % ~ Performance, 33 % ~ Ultra Performance
        bool chooseMode(uint32_t inW, uint32_t inH, uint32_t outW, uint32_t outH, sl::DLSSMode &mode, std::string &said)
        {
            const std::pair<sl::DLSSMode, const char *> modes[] = {
                {sl::DLSSMode::eUltraQuality, "Ultra Quality"}, {sl::DLSSMode::eMaxQuality, "Quality"},
                {sl::DLSSMode::eBalanced, "Balanced"},          {sl::DLSSMode::eMaxPerformance, "Performance"},
                {sl::DLSSMode::eUltraPerformance, "Ultra Performance"}, {sl::DLSSMode::eDLAA, "DLAA"}};
            int64_t best = -1;
            for (const auto &[m, name] : modes)
            {
                sl::DLSSOptions o{};
                o.mode = m;
                o.outputWidth = outW, o.outputHeight = outH;
                sl::DLSSOptimalSettings s{};
                if (g.api.optimal(o, s) != sl::Result::eOk || !s.optimalRenderHeight)
                    continue;
                if (inW < s.renderWidthMin || inW > s.renderWidthMax || inH < s.renderHeightMin || inH > s.renderHeightMax)
                    continue;
                const int64_t d = std::abs(static_cast<int64_t>(s.optimalRenderHeight) - static_cast<int64_t>(inH));
                if (best < 0 || d < best)
                {
                    best = d;
                    mode = m;
                    said = std::string(name) + " (optimal " + std::to_string(s.optimalRenderWidth) + "x" +
                           std::to_string(s.optimalRenderHeight) + ", range " + std::to_string(s.renderWidthMin) + "x" +
                           std::to_string(s.renderHeightMin) + " .. " + std::to_string(s.renderWidthMax) + "x" +
                           std::to_string(s.renderHeightMax) + ")";
                }
            }
            return best >= 0;
        }

        sl::Resource resource(const Image &i)
        {
            sl::Resource r(sl::ResourceType::eTex2d, reinterpret_cast<void *>(i.image), reinterpret_cast<void *>(i.memory),
                           reinterpret_cast<void *>(i.view), static_cast<uint32_t>(i.layout));
            r.width = i.width;
            r.height = i.height;
            r.nativeFormat = static_cast<uint32_t>(i.format);
            r.mipLevels = 1;
            r.arrayLayers = 1;
            r.flags = i.flags;
            r.usage = i.usage;
            return r;
        }

        void setRow(sl::float4x4 &m, int r, float a, float b, float c, float d) { m.setRow(r, sl::float4(a, b, c, d)); }

        // DLSS's (and [sa] P3 DLSS-G's) constants for a w x h picture: the camera from its projection, the jitter, the motion scale
        void fillConstants(sl::Constants &c, uint32_t w, uint32_t h, bool haveCamera, float nearPlane, float farPlane, float fovY,
                           float jitterX, float jitterY, float motionScaleX, float motionScaleY, bool depthReversed, bool reset)
        {
            float sx = 1.0f, sy = 1.0f;
            dlssJitterSign(sx, sy); // TEST switch (upscale.h); +1 = the GS renderer's offset as it is
            const float nearZ = haveCamera ? nearPlane : 0.1f, farZ = haveCamera ? farPlane : 1000.0f;
            const float fov = (haveCamera ? fovY : 60.0f) * 3.14159265f / 180.0f;
            const float aspect = static_cast<float>(w) / static_cast<float>(h);
            // view -> clip without jitter, reversed depth (near -> 1), row vectors (v * M); the previous clip is not
            // known here (the motion vectors carry the camera's motion): identity
            const float ys = 1.0f / std::tan(0.5f * fov), xs = ys / aspect, k = nearZ / (farZ - nearZ);
            setRow(c.cameraViewToClip, 0, xs, 0, 0, 0);
            setRow(c.cameraViewToClip, 1, 0, ys, 0, 0);
            setRow(c.cameraViewToClip, 2, 0, 0, k, 1);
            setRow(c.cameraViewToClip, 3, 0, 0, farZ * k, 0);
            // its inverse
            setRow(c.clipToCameraView, 0, 1.0f / xs, 0, 0, 0);
            setRow(c.clipToCameraView, 1, 0, 1.0f / ys, 0, 0);
            setRow(c.clipToCameraView, 2, 0, 0, 0, 1.0f / (farZ * k));
            setRow(c.clipToCameraView, 3, 0, 0, 1, -1.0f / farZ);
            for (sl::float4x4 *m : {&c.clipToLensClip, &c.clipToPrevClip, &c.prevClipToClip})
                for (int i = 0; i < 4; ++i)
                    setRow(*m, i, i == 0, i == 1, i == 2, i == 3);
            c.jitterOffset = sl::float2(jitterX * sx, jitterY * sy);
            c.mvecScale = sl::float2(motionScaleX / static_cast<float>(w), motionScaleY / static_cast<float>(h)); // pixels
            c.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
            c.cameraPos = sl::float3(0.0f, 0.0f, 0.0f);
            c.cameraUp = sl::float3(0.0f, 1.0f, 0.0f);
            c.cameraRight = sl::float3(1.0f, 0.0f, 0.0f);
            c.cameraFwd = sl::float3(0.0f, 0.0f, 1.0f);
            c.cameraNear = nearZ, c.cameraFar = farZ, c.cameraFOV = fov, c.cameraAspectRatio = aspect;
            c.depthInverted = depthReversed ? sl::Boolean::eTrue : sl::Boolean::eFalse;
            c.cameraMotionIncluded = sl::Boolean::eTrue; // the motion target has the camera's motion in every pixel
            c.motionVectors3D = sl::Boolean::eFalse;
            c.reset = reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
            c.orthographicProjection = sl::Boolean::eFalse;
            c.motionVectorsDilated = sl::Boolean::eFalse;
            // gs_draw.hlsl motionOut: both positions from the unjittered window matrices (the jitter only moves SV_Position)
            c.motionVectorsJittered = sl::Boolean::eFalse;
        }

        class SlDlss final : public Upscaler
        {
        public:
            SlDlss(Host &host, const UpscalerDesc &d, uint32_t id) : m_host(host), m_viewport(id)
            {
                inputWidth = d.inputWidth, inputHeight = d.inputHeight, outputWidth = d.outputWidth, outputHeight = d.outputHeight;
            }
            ~SlDlss() override
            {
                std::lock_guard<std::mutex> lock(g.mutex);
                if (g.live && m_used)
                {
                    m_host.slWaitIdle(); // no evaluate of this viewport may still be on the GPU
                    g.api.freeResources(sl::kFeatureDLSS, m_viewport);
                }
            }
            bool init(std::string &why)
            {
                m_out = m_host.slStorageTexture(outputWidth, outputHeight, "dlss output");
                if (!m_out)
                    why = "the DLSS output texture could not be made";
                return m_out != nullptr;
            }
            UpscalerKind kind() const override { return UpscalerKind::Dlss; }

            Texture *encode(const UpscaleInputs &in) override
            {
                if (!in.color || !in.depth || !in.motion || !in.colorWidth || !in.colorHeight)
                    return nullptr;
                std::lock_guard<std::mutex> lock(g.mutex);
                if (!g.live || !g.deviceOk)
                    return nullptr;
                const uint32_t w = in.colorWidth, h = in.colorHeight;
                if (w != m_modeW || h != m_modeH) // a new render size: the mode whose range holds it
                {
                    m_modeW = w, m_modeH = h;
                    std::string said;
                    m_modeOk = chooseMode(w, h, outputWidth, outputHeight, m_mode, said);
                    if (m_modeOk)
                    {
                        sl::DLSSOptions o{};
                        o.mode = m_mode;
                        o.outputWidth = outputWidth, o.outputHeight = outputHeight;
                        o.colorBuffersHDR = sl::Boolean::eFalse; // the game's picture is LDR (RGBA8)
                        o.useAutoExposure = sl::Boolean::eFalse;
                        const sl::Result r = g.api.setOptions(m_viewport, o);
                        m_modeOk = r == sl::Result::eOk;
                        std::fprintf(stderr, "[dlss] %ux%u -> %ux%u: %s%s%s\n", w, h, outputWidth, outputHeight, said.c_str(),
                                     m_modeOk ? "" : "; slDLSSSetOptions failed: ", m_modeOk ? "" : resultName(r));
                    }
                    else
                        std::fprintf(stderr, "[dlss] %ux%u -> %ux%u: no DLSS mode takes this render size (FSR 1 instead)\n", w, h,
                                     outputWidth, outputHeight);
                }
                if (!m_modeOk)
                    return nullptr;
                VkCommandBuffer cmd = m_host.slCommands();
                Image color, depth, motion, out;
                if (!m_host.slImage(*in.color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, color) ||
                    !m_host.slImage(*in.depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depth) ||
                    !m_host.slImage(*in.motion, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, motion) ||
                    !m_host.slImage(*m_out, VK_IMAGE_LAYOUT_GENERAL, out))
                {
                    m_host.slRestore(*m_out);
                    return nullptr;
                }
                sl::FrameToken *token = nullptr;
                const uint32_t index = m_frame++;
                // [sa] P3: with Reflex / frame generation the frame's own token (claimLocked: the index DLSS-G and Reflex see)
                sl::Result r = sl::Result::eOk;
                if (claimLocked())
                    token = g.token;
                else
                    r = g.api.frameToken(token, &index);
                if (r == sl::Result::eOk && token)
                {
                    sl::Constants c{};
                    fillConstants(c, w, h, in.haveCamera, in.nearPlane, in.farPlane, in.fovY, in.jitterX, in.jitterY, in.motionScaleX,
                                  in.motionScaleY, in.depthReversed, in.reset);
                    r = g.api.setConstants(c, *token, m_viewport);
                }
                if (r == sl::Result::eOk)
                {
                    sl::Resource rc = resource(color), rd = resource(depth), rm = resource(motion), ro = resource(out);
                    const sl::Extent inExt{0, 0, w, h}, outExt{0, 0, outputWidth, outputHeight};
                    const sl::ResourceTag tags[] = {
                        sl::ResourceTag(&rc, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &inExt),
                        sl::ResourceTag(&rd, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilEvaluate, &inExt),
                        sl::ResourceTag(&rm, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilEvaluate, &inExt),
                        sl::ResourceTag(&ro, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &outExt)};
                    r = g.api.setTags(*token, m_viewport, tags, static_cast<uint32_t>(std::size(tags)), cmd);
                    if (r == sl::Result::eOk)
                    {
                        const sl::BaseStructure *inputs[] = {&m_viewport};
                        r = g.api.evaluate(sl::kFeatureDLSS, *token, inputs, 1, cmd);
                        m_used = true;
                    }
                }
                m_host.slStateLost();
                for (Texture *t : {in.color, in.depth, in.motion, m_out.get()})
                    m_host.slRestore(*t);
                if (r != sl::Result::eOk)
                {
                    if (m_failures++ < 3)
                        std::fprintf(stderr, "[dlss] evaluate failed (%s): FSR 1 for this picture\n", resultName(r));
                    return nullptr;
                }
                return m_out.get();
            }

        private:
            Host &m_host;
            sl::ViewportHandle m_viewport;
            std::unique_ptr<Texture> m_out;
            sl::DLSSMode m_mode = sl::DLSSMode::eOff;
            uint32_t m_modeW = 0, m_modeH = 0, m_frame = 0, m_failures = 0;
            bool m_modeOk = false, m_used = false;
        };
    }

    std::unique_ptr<Upscaler> createDlss(Host &host, const UpscalerDesc &desc, std::string &why)
    {
        {
            std::lock_guard<std::mutex> lock(g.mutex);
            if (!g.live || !g.deviceOk)
            {
                why = g.why.empty() ? "Streamline is not running" : g.why;
                return nullptr;
            }
        }
        static uint32_t ids = 0;
        auto u = std::make_unique<SlDlss>(host, desc, ++ids);
        if (!u->init(why))
            return nullptr;
        return u;
    }
    // ---- [sa] P3: DLSS Frame Generation --------------------------------------------------------------------------------
    void requestFrameGen(int multiplier, bool offscreen, bool preload)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        const int m = multiplier >= 2 ? std::min(multiplier, 4) : 0;
        g.fgWanted = m ? m : (preload ? 2 : 0); // >= 2 loads DLSS-G; `multiplier` below is what is switched on
        g.multiplier = m;
        g.fgOffscreen = offscreen;
    }

    void requestReflex(int mode, bool offscreen)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        g.reflexRequested = std::clamp(mode, 0, 2);
        g.reflexWanted = g.reflexRequested;
        g.fgOffscreen = g.fgOffscreen || offscreen;
    }

    bool latencyReady()
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        return g.live && g.reflexReady;
    }

    void reflexSetMode(int mode)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        g.reflexRequested = std::clamp(mode, 0, 2);
        applyReflexLocked();
    }

    void fgSetHold(bool hold)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        g.held = hold;
        applyReflexLocked();
    }

    bool frameGenActive()
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        return g.live && g.fgReady && g.multiplier >= 2;
    }

    bool frameGenReady()
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        return g.live && g.fgReady;
    }

    void extraQueues(uint32_t &graphics, uint32_t &compute)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        graphics = compute = 0;
        if (!g.live || !(g.fgLoaded || g.reflexLoaded))
            return;
        for (const sl::FeatureRequirements *r : allReqs())
        {
            graphics = std::max(graphics, r->vkNumGraphicsQueuesRequired);
            compute = std::max(compute, r->vkNumComputeQueuesRequired);
        }
    }

    void setQueues(uint32_t computeFamily, uint32_t computeStart, uint32_t graphicsStart)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        g.computeFamily = computeFamily, g.computeStart = computeStart, g.graphicsStart = graphicsStart;
    }

    bool swapchainHooks(VkDevice device, SwapchainHooks &out)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        out = SwapchainHooks{};
        if (!g.live || !(g.fgReady || g.reflexReady) || !g.api.module) // [sa] Reflex alone also needs the swapchain through Streamline
            return false;
        // the interposer's vkGetDeviceProcAddr hands out its proxies for the calls it hooks (the manual-hooking guide)
        auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(reinterpret_cast<void *>(GetProcAddress(g.api.module, "vkGetDeviceProcAddr")));
        if (!gdpa)
            return false;
        out.create = reinterpret_cast<PFN_vkCreateSwapchainKHR>(gdpa(device, "vkCreateSwapchainKHR"));
        out.destroy = reinterpret_cast<PFN_vkDestroySwapchainKHR>(gdpa(device, "vkDestroySwapchainKHR"));
        out.images = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(gdpa(device, "vkGetSwapchainImagesKHR"));
        out.acquire = reinterpret_cast<PFN_vkAcquireNextImageKHR>(gdpa(device, "vkAcquireNextImageKHR"));
        out.present = reinterpret_cast<PFN_vkQueuePresentKHR>(gdpa(device, "vkQueuePresentKHR"));
        out.waitIdle = reinterpret_cast<PFN_vkDeviceWaitIdle>(gdpa(device, "vkDeviceWaitIdle"));
        const bool all = out.create && out.destroy && out.images && out.acquire && out.present && out.waitIdle;
        if (!all)
        {
            g.fgReady = false;
            g.reflexReady = false; // [sa]
            g.fgWhy = g.reflexWhy = "the interposer has no swapchain proxies (vkGetDeviceProcAddr)";
            out = SwapchainHooks{};
        }
        return all;
    }

    bool makeWindowSurface(VkInstance instance, void *hwnd, VkSurfaceKHR &out)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        out = VK_NULL_HANDLE;
        if (!g.live || !(g.fgReady || g.reflexReady) || !g.api.gipa || !g.api.module || !hwnd)
            return false;
        auto create = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(reinterpret_cast<void *>(GetProcAddress(g.api.module, "vkCreateWin32SurfaceKHR")));
        if (!create)
            create = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(g.api.gipa(instance, "vkCreateWin32SurfaceKHR"));
        if (!create)
            return false;
        VkWin32SurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        ci.hinstance = GetModuleHandleW(nullptr);
        ci.hwnd = static_cast<HWND>(hwnd);
        const VkResult r = create(instance, &ci, nullptr, &out);
        std::fprintf(stderr, "[streamline] window surface through the interposer: %s\n", r == VK_SUCCESS ? "ok" : "failed (the platform's instead)");
        return r == VK_SUCCESS && out;
    }

    // The game thread's markers (rhi::LatencyMark). The sleep runs without the lock: it waits for the pipeline, and the device's thread
    // (present markers, which Reflex's pacing reads) takes the lock too.
    void gameThreadMark(LatencyMark m)
    {
        sl::FrameToken *token = nullptr;
        sl::PCLMarker marker = sl::PCLMarker::eSimulationStart;
        bool sleep = false;
        {
            std::lock_guard<std::mutex> lock(g.mutex);
            if (!g.live || !g.reflexReady || !g.threadMarkers)
                return;
            if (m == LatencyMark::FrameStart)
            {
                applyReflexLocked(); // a changed mode / limit, before the sleep that uses it
                const int mode = effectiveReflexLocked();
                if (mode == 0 && !g.fgReady)
                    return;
                if (g.pending.size() >= 3) // never claimed (the device presented nothing): the oldest goes, tokens are recycled
                    g.pending.pop_front();
                const uint32_t index = ++g.frameIndex;
                if (g.api.frameToken(token, &index) != sl::Result::eOk || !token)
                    return;
                g.pending.push_back({token, index, false});
                g.openIndex = index;
                sleep = mode > 0;
                marker = sl::PCLMarker::eSimulationStart;
            }
            else
            {
                if (!g.openIndex)
                    return;
                State::Slot *slot = nullptr;
                for (State::Slot &s : g.pending)
                    if (s.index == g.openIndex)
                        slot = &s;
                if (!slot && g.haveCur && g.cur.index == g.openIndex)
                    slot = &g.cur;
                if (!slot)
                    return; // the frame was dropped or is presented already
                token = slot->token;
                if (m == LatencyMark::FrameEnd)
                {
                    if (slot->simEnded)
                        return;
                    slot->simEnded = true;
                    marker = sl::PCLMarker::eSimulationEnd;
                }
                else
                {
                    if (g.sampledIndex == g.openIndex) // one sample a frame: the first read of the pad
                        return;
                    g.sampledIndex = g.openIndex;
                    // eInputSample is deprecated: a pad is eControllerInputSample, the keyboard and mouse ePCLatencyPing
                    marker = m == LatencyMark::InputSampleController ? sl::PCLMarker::eControllerInputSample : sl::PCLMarker::ePCLatencyPing;
                }
            }
        }
        if (m == LatencyMark::FrameStart)
        {
            if (sleep)
                g.api.reflexSleep(*token); // Reflex's pacing (and its frame limit) before the frame's input is read
            g.api.pclMarker(marker, *token);
        }
        else
            g.api.pclMarker(marker, *token);
    }

    void frameBegin()
    {
        if (!g.threadMarkers) // the old placement: the present thread starts the frame it renders next (token, sleep, simulation start)
        {
            sl::FrameToken *token = nullptr;
            bool sleep = false;
            {
                std::lock_guard<std::mutex> lock(g.mutex);
                if (!g.live || !g.reflexReady)
                    return;
                g.haveCur = false;
                applyReflexLocked();
                sleep = effectiveReflexLocked() > 0;
                if (effectiveReflexLocked() == 0 && !g.fgReady)
                    return;
                const uint32_t index = ++g.frameIndex;
                if (g.api.frameToken(token, &index) != sl::Result::eOk || !token)
                    return;
                g.cur = {token, index, false};
                g.haveCur = true;
                g.token = token;
            }
            if (sleep)
                g.api.reflexSleep(*token);
            g.api.pclMarker(sl::PCLMarker::eSimulationStart, *token);
        }
    }

    void frameGenTags(Host &host, const FrameGenInputs *in)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        if (!g.live || !g.reflexReady || !claimLocked())
            return;
        sl::FrameToken &token = *g.token;
        if (!g.cur.simEnded) // the game thread's frame end normally came first; else here (SA_REFLEX_THREADS=0, a frame it did not start)
        {
            g.cur.simEnded = true;
            g.api.pclMarker(sl::PCLMarker::eSimulationEnd, token);
        }
        g.api.pclMarker(sl::PCLMarker::eRenderSubmitStart, token);
        if (!g.fgReady) // Reflex without frame generation: the markers only
            return;
        const sl::ViewportHandle viewport(0);
        // the multiplier asked for, within what the GPU can; no inputs this frame (a menu without 3D, a loading screen): off
        const int most = g.maxGenerated + 1;
        const int want = g.multiplier >= 2 && !g.held ? std::min(g.multiplier, std::max(most, 2)) : 0;
        const bool inputs = in && in->color && in->hud && in->depth && in->motion;
        const int mode = inputs ? want : 0;
        if (mode != g.applied)
        {
            sl::DLSSGOptions o{};
            o.mode = mode ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
            o.numFramesToGenerate = mode ? static_cast<uint32_t>(mode - 1) : 1u;
            o.flags = sl::DLSSGFlags::eRetainResourcesWhenOff; // paused for a menu: kept, no new allocation when it comes back
            const sl::Result r = g.api.fgOptions(viewport, o);
            if (g.applied < 0 || (mode != 0) != (g.applied > 0) || r != sl::Result::eOk)
            {
                const std::string what = mode ? "on, " + std::to_string(mode) + "x" : std::string("off");
                std::fprintf(stderr, "[dlss-g] %s%s%s%s\n", what.c_str(), inputs ? "" : " (no 3D picture this frame)",
                             r == sl::Result::eOk ? "" : ": slDLSSGSetOptions ", r == sl::Result::eOk ? "" : resultName(r));
            }
            g.applied = mode;
        }
        g.running = mode != 0;
        if (!inputs)
        {
            // an invalid state: every tag null (the guide)
            const sl::ResourceTag none[] = {sl::ResourceTag(nullptr, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent),
                                            sl::ResourceTag(nullptr, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent),
                                            sl::ResourceTag(nullptr, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent),
                                            sl::ResourceTag(nullptr, sl::kBufferTypeUIColorAndAlpha, sl::ResourceLifecycle::eValidUntilPresent)};
            g.api.setTags(token, viewport, none, static_cast<uint32_t>(std::size(none)), host.slCommands());
            return;
        }
        VkCommandBuffer cmd = host.slCommands();
        Image depth, motion, hudless, ui;
        if (!host.slImage(*in->depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depth) ||
            !host.slImage(*in->motion, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, motion) ||
            !host.slImage(*in->color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, hudless) ||
            !host.slImage(*in->hud, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, ui))
            return;
        sl::Constants c{};
        fillConstants(c, motion.width, motion.height, in->haveCamera, in->nearPlane, in->farPlane, in->fovY, in->jitterX, in->jitterY,
                      in->motionScaleX, in->motionScaleY, in->depthReversed, in->reset);
        sl::Result r = g.api.setConstants(c, token, viewport);
        if (r == sl::Result::eOk)
        {
            // the images stay in these layouts until the present (the next frame's first use moves them on): eValidUntilPresent
            sl::Resource rd = resource(depth), rm = resource(motion), rh = resource(hudless), ru = resource(ui);
            const sl::Extent inExt{0, 0, motion.width, motion.height}, outExt{0, 0, hudless.width, hudless.height};
            const sl::ResourceTag tags[] = {sl::ResourceTag(&rd, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &inExt),
                                            sl::ResourceTag(&rm, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent, &inExt),
                                            sl::ResourceTag(&rh, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent, &outExt),
                                            sl::ResourceTag(&ru, sl::kBufferTypeUIColorAndAlpha, sl::ResourceLifecycle::eValidUntilPresent, &outExt)};
            r = g.api.setTags(token, viewport, tags, static_cast<uint32_t>(std::size(tags)), cmd);
        }
        host.slStateLost();
        g.tagged = r == sl::Result::eOk;
        if (r != sl::Result::eOk && g.failures++ < 3)
            std::fprintf(stderr, "[dlss-g] tagging failed (%s)\n", resultName(r));
    }

    void mark(Mark m)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        if (!g.live || !g.reflexReady || !g.haveCur || !g.token)
            return;
        if (m == Mark::SubmitEnd)
        {
            g.api.pclMarker(sl::PCLMarker::eRenderSubmitEnd, *g.token);
            return;
        }
        if (m == Mark::PresentStart)
        {
            g.api.pclMarker(sl::PCLMarker::ePresentStart, *g.token);
            return;
        }
        g.api.pclMarker(sl::PCLMarker::ePresentEnd, *g.token);
        g.haveCur = false; // this frame is done: the next present claims the next frame's token
        g.token = nullptr;
        if (!g.fgReady)
            return;
        // the frames the display got since the last call (the guide's section 13), on the present thread
        sl::DLSSGState st{};
        if (g.api.fgState(sl::ViewportHandle(0), st, nullptr) == sl::Result::eOk)
        {
            g.maxGenerated = static_cast<int>(st.numFramesToGenerateMax);
            g.status = static_cast<uint32_t>(st.status);
            ++g.frames, ++g.winFrames;
            g.presented += st.numFramesActuallyPresented;
            g.winPresented += st.numFramesActuallyPresented;
            if (g.status != g.statusLogged)
            {
                g.statusLogged = g.status;
                std::fprintf(stderr, "[dlss-g] status 0x%x%s%s%s%s (min size %u)\n", g.status, g.status ? ":" : " ok",
                             (g.status & 1u) ? " output resolution too low" : "", (g.status & 2u) ? " Reflex not detected" : "",
                             (g.status & 8u) ? " constants invalid" : "", st.minWidthOrHeight);
            }
        }
        const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (!g.winStartNs)
            g.winStartNs = now;
        else if (now - g.winStartNs >= 1000000000LL)
        {
            const double sec = static_cast<double>(now - g.winStartNs) / 1e9;
            g.realFps = static_cast<double>(g.winFrames) / sec;
            g.shownFps = static_cast<double>(g.winPresented) / sec;
            g.winFrames = g.winPresented = 0;
            g.winStartNs = now;
        }
    }

    void setFrameGenMultiplier(int multiplier)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        g.multiplier = multiplier >= 2 ? std::min(multiplier, 4) : 0;
        applyReflexLocked(); // frame generation forces Reflex at least On
    }

    void fgSetFrameLimitUs(uint32_t us)
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        g.limitUs = us;
        applyReflexLocked();
    }

    FrameGenStatus fgStatus()
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        FrameGenStatus st;
        st.loaded = g.live && g.fgReady;
        st.running = st.loaded && g.running;
        st.multiplier = g.multiplier;
        st.maxMultiplier = g.fgReady ? g.maxGenerated + 1 : 0;
        st.realFps = g.realFps, st.shownFps = g.shownFps;
        st.frames = g.frames, st.presented = g.presented;
        st.status = g.status;
        st.limitUs = g.limitUs;
        st.reflexLoaded = g.live && g.reflexReady;
        st.reflexMode = g.reflexApplied > 0 ? g.reflexApplied : 0;
        st.vsyncForcedOff = g.live && g.fgReady && g.multiplier >= 2;
        st.markerFrames = g.markerFrames;
        if (g.multiplier >= 2 && !st.loaded)
            st.why = !g.fgWhy.empty() ? g.fgWhy : g.fgWanted < 2 ? std::string("restart needed: DLSS frame generation loads when the game starts")
                     : g.tried && !g.why.empty() ? std::string("DLSS is not running: ") + g.why : std::string("loaded only at the start: restart the game");
        else if (st.loaded && g.status)
        {
            char b[48];
            std::snprintf(b, sizeof(b), "DLSS-G status 0x%x", g.status);
            st.why = b;
        }
        return st;
    }
}
