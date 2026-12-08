// [sa] See device_info.h.
#include "debug/device_info.h"
#include "util/strfmt.h"
#include "util/clock.h"

#include "debug/scrub.h"
#include "platform/platform.h"
#include "rhi/rhi.h"
#include "util/json_out.h"

#if defined(__ANDROID__)
#include "android/gpu_driver.h"
#include <sys/system_properties.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/utsname.h>
#elif !defined(_WIN32)
#include <sys/utsname.h>
#endif

#ifndef SA_BUILD_VERSION
#define SA_BUILD_VERSION ""
#endif
#ifndef SA_BUILD_COMMIT
#define SA_BUILD_COMMIT ""
#endif
#ifndef SA_BUILD_TYPE
#define SA_BUILD_TYPE ""
#endif

namespace sa_debug::device
{
    namespace
    {
        using sa_util::JsonOut;

        std::string readSmall(const std::string &path, size_t limit = 4096)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return {};
            std::string s(limit, '\0');
            in.read(&s[0], static_cast<std::streamsize>(limit));
            s.resize(static_cast<size_t>(in.gcount()));
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
                s.pop_back();
            return s;
        }

        using sa_str::fmt; // printf into a std::string (util/strfmt.h)

        // ---- the phone / OS (an allow-list of properties: never a serial number, an id or an account) -------------------
        struct System
        {
            std::string os, osVersion, kernel, manufacturer, brand, model, device, board, soc, socMaker, socModel, hardware, eglDriver,
                vulkanHal, release, security, buildId, fingerprint, abis, codename, glesVersion, machine;
            int sdk = 0;
        };

        [[maybe_unused]] std::string prop(const char *name)
        {
#if defined(__ANDROID__)
            char v[PROP_VALUE_MAX] = {};
            return __system_property_get(name, v) > 0 ? std::string(v) : std::string();
#else
            (void)name;
            return {};
#endif
        }

#if defined(__APPLE__)
        std::string sysctlString(const char *name)
        {
            size_t n = 0;
            if (sysctlbyname(name, nullptr, &n, nullptr, 0) != 0 || n == 0)
                return {};
            std::string s(n, '\0');
            if (sysctlbyname(name, &s[0], &n, nullptr, 0) != 0)
                return {};
            s.resize(n ? n - 1 : 0);
            return s;
        }
        uint64_t sysctlU64(const char *name)
        {
            uint64_t v = 0;
            size_t n = sizeof(v);
            if (sysctlbyname(name, &v, &n, nullptr, 0) != 0)
                return 0;
            return n == 4 ? static_cast<uint32_t>(v) : v;
        }
#endif

        System system()
        {
            System s;
#if defined(__ANDROID__)
            s.os = "Android";
            s.manufacturer = prop("ro.product.manufacturer");
            s.brand = prop("ro.product.brand");
            s.model = prop("ro.product.model");
            s.device = prop("ro.product.device");
            s.board = prop("ro.board.platform");
            s.hardware = prop("ro.hardware");
            s.socMaker = prop("ro.soc.manufacturer");
            s.socModel = prop("ro.soc.model");
            s.soc = s.socMaker.empty() && s.socModel.empty() ? s.board : (s.socMaker + " " + s.socModel);
            s.eglDriver = prop("ro.hardware.egl");
            s.vulkanHal = prop("ro.hardware.vulkan");
            s.release = prop("ro.build.version.release");
            s.codename = prop("ro.build.version.codename");
            s.security = prop("ro.build.version.security_patch");
            s.buildId = prop("ro.build.id");
            s.fingerprint = prop("ro.build.fingerprint");
            s.abis = prop("ro.product.cpu.abilist");
            s.glesVersion = prop("ro.opengles.version");
            s.sdk = std::atoi(prop("ro.build.version.sdk").c_str());
            s.osVersion = s.release + " (API " + std::to_string(s.sdk) + ")";
#elif defined(__APPLE__)
            s.os = platform::handheld() ? "iOS" : "macOS";
            s.osVersion = sysctlString("kern.osproductversion");
            s.model = sysctlString("hw.model");     // "Mac14,5", "iPhone16,2": a model, not a device
            s.machine = sysctlString("hw.machine");
            s.manufacturer = "Apple";
            s.soc = sysctlString("machdep.cpu.brand_string");
            s.buildId = sysctlString("kern.osversion");
#elif defined(_WIN32)
            s.os = "Windows";
#else
            s.os = "Linux";
            std::string line;
            std::istringstream rel(readSmall("/etc/os-release"));
            while (std::getline(rel, line))
                if (line.rfind("PRETTY_NAME=", 0) == 0)
                {
                    s.osVersion = line.substr(12);
                    s.osVersion.erase(std::remove(s.osVersion.begin(), s.osVersion.end(), '"'), s.osVersion.end());
                }
#endif
#if !defined(_WIN32)
            struct utsname u;
            if (uname(&u) == 0) // sysname, release, machine: never nodename (the computer's name)
                s.kernel = std::string(u.sysname) + " " + u.release + " " + u.machine;
#endif
            return s;
        }

        // ---- CPU -------------------------------------------------------------------------------------------------------
        [[maybe_unused]] const char *coreName(unsigned implementer, unsigned part)
        {
            if (implementer == 0x41) // Arm
                switch (part)
                {
                case 0xd03: return "Cortex-A53";
                case 0xd04: return "Cortex-A35";
                case 0xd05: return "Cortex-A55";
                case 0xd07: return "Cortex-A57";
                case 0xd08: return "Cortex-A72";
                case 0xd09: return "Cortex-A73";
                case 0xd0a: return "Cortex-A75";
                case 0xd0b: return "Cortex-A76";
                case 0xd0d: return "Cortex-A77";
                case 0xd41: return "Cortex-A78";
                case 0xd44: return "Cortex-X1";
                case 0xd46: return "Cortex-A510";
                case 0xd47: return "Cortex-A710";
                case 0xd48: return "Cortex-X2";
                case 0xd4d: return "Cortex-A715";
                case 0xd4e: return "Cortex-X3";
                case 0xd80: return "Cortex-A520";
                case 0xd81: return "Cortex-A720";
                case 0xd82: return "Cortex-X4";
                case 0xd85: return "Cortex-X925";
                case 0xd87: return "Cortex-A725";
                case 0xd8e: return "Cortex-A730";
                }
            if (implementer == 0x51) // Qualcomm
                switch (part)
                {
                case 0x001: return "Oryon";
                case 0x800: return "Kryo 2xx Gold";
                case 0x801: return "Kryo 2xx Silver";
                case 0x802: return "Kryo 3xx Gold";
                case 0x803: return "Kryo 3xx Silver";
                case 0x804: return "Kryo 4xx Gold";
                case 0x805: return "Kryo 4xx Silver";
                }
            if (implementer == 0x61)
                return "Apple";
            if (implementer == 0x53)
                return "Samsung Exynos M";
            return "";
        }

        struct Cpu
        {
            unsigned logical = 0;
            std::vector<std::string> cores; // "Cortex-X925 (0x41:0xd85) x1"
            std::string architecture, features, hardwareLine, model;
            std::vector<int> maxMhz;        // per core, 0: unreadable
        };

        Cpu cpu()
        {
            Cpu c;
            c.logical = std::thread::hardware_concurrency();
#if defined(__APPLE__)
            c.model = sysctlString("machdep.cpu.brand_string");
            c.logical = static_cast<unsigned>(sysctlU64("hw.logicalcpu"));
            if (const uint64_t p = sysctlU64("hw.perflevel0.logicalcpu"))
                c.cores.push_back(fmt<512>("performance cores x%u", static_cast<unsigned>(p)));
            if (const uint64_t e = sysctlU64("hw.perflevel1.logicalcpu"))
                c.cores.push_back(fmt<512>("efficiency cores x%u", static_cast<unsigned>(e)));
#elif defined(__linux__) || defined(__ANDROID__)
            // an allow-list of /proc/cpuinfo's keys: the file also holds a "Serial" line on some phones
            std::istringstream in(readSmall("/proc/cpuinfo", 1 << 20));
            std::string line;
            unsigned impl = 0, part = 0;
            bool havePart = false;
            std::map<std::string, int> counts;
            auto flush = [&] {
                if (!havePart)
                    return;
                const char *n = coreName(impl, part);
                counts[fmt<512>("%s (0x%02x:0x%03x)", *n ? n : "core", impl, part)]++;
                havePart = false;
            };
            while (std::getline(in, line))
            {
                const size_t colon = line.find(':');
                if (colon == std::string::npos)
                {
                    flush();
                    continue;
                }
                std::string key = line.substr(0, colon), val = line.substr(colon + 1);
                while (!key.empty() && (key.back() == '\t' || key.back() == ' '))
                    key.pop_back();
                while (!val.empty() && val.front() == ' ')
                    val.erase(val.begin());
                if (key == "CPU implementer")
                    impl = static_cast<unsigned>(std::strtoul(val.c_str(), nullptr, 0));
                else if (key == "CPU part")
                {
                    part = static_cast<unsigned>(std::strtoul(val.c_str(), nullptr, 0));
                    havePart = true;
                }
                else if (key == "CPU architecture" && c.architecture.empty())
                    c.architecture = val;
                else if (key == "Features" && c.features.empty())
                    c.features = val;
                else if (key == "Hardware" && c.hardwareLine.empty())
                    c.hardwareLine = val;
                else if (key == "model name" && c.model.empty())
                    c.model = val;
            }
            flush();
            for (const auto &kv : counts)
                c.cores.push_back(kv.first + " x" + std::to_string(kv.second));
            const unsigned n = std::min(c.logical ? c.logical : 1u, 32u);
            for (unsigned i = 0; i < n; ++i)
            {
                const std::string v = readSmall("/sys/devices/system/cpu/cpu" + std::to_string(i) + "/cpufreq/cpuinfo_max_freq", 32);
                c.maxMhz.push_back(v.empty() ? 0 : std::atoi(v.c_str()) / 1000);
            }
#endif
            return c;
        }

        // ---- battery and thermal zones: names and temperatures, nothing that names a device -----------------------------
        struct Power
        {
            std::string battery; // "78 %, discharging, 31.0 C, good"
            std::vector<std::pair<std::string, double>> zones;
        };

        Power power()
        {
            Power p;
#if defined(__linux__) || defined(__ANDROID__)
            const std::string b = "/sys/class/power_supply/battery/";
            const std::string cap = readSmall(b + "capacity", 16);
            if (!cap.empty())
            {
                const std::string t = readSmall(b + "temp", 16);
                p.battery = cap + " %, " + readSmall(b + "status", 32) + (t.empty() ? "" : fmt<512>(", %.1f C", std::atoi(t.c_str()) / 10.0)) +
                            ", " + readSmall(b + "health", 32);
            }
            for (int i = 0; i < 48; ++i)
            {
                const std::string z = "/sys/class/thermal/thermal_zone" + std::to_string(i) + "/";
                const std::string type = readSmall(z + "type", 48), temp = readSmall(z + "temp", 16);
                if (type.empty() || temp.empty())
                    continue;
                p.zones.emplace_back(type, std::atoi(temp.c_str()) / 1000.0);
            }
#endif
            return p;
        }

        uint64_t meminfoKb(const std::string &text, const char *key)
        {
            const size_t p = text.find(key);
            return p == std::string::npos ? 0 : std::strtoull(text.c_str() + p + std::strlen(key), nullptr, 10);
        }

        struct Display
        {
            int w = 0, h = 0;
            double hz = 0.0;
            platform::UiScreen ui;
            bool handheld = false, have = false;
        };
        std::mutex g_displayMutex;
        Display g_display;

        Display display()
        {
            std::lock_guard<std::mutex> lock(g_displayMutex);
            return g_display;
        }

        std::string scrubbed(const std::string &text)
        {
            static const sa_debug::ScrubRules rules = sa_debug::rulesFromEnvironment();
            return sa_debug::scrub(text, rules);
        }

        std::string platformName()
        {
#if defined(__ANDROID__)
            return "Android";
#elif defined(__APPLE__)
            return platform::handheld() ? "iOS" : "macOS";
#elif defined(_WIN32)
            return "Windows";
#else
            return "Linux";
#endif
        }

        std::string arch()
        {
#if defined(__aarch64__) || defined(_M_ARM64)
            return "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
            return "x86_64";
#else
            return "other";
#endif
        }
    }

    void captureDisplay()
    {
        Display d;
        platform::windowSize(d.w, d.h);
        d.ui = platform::uiScreen();
        d.hz = platform::displayRefreshHz();
        d.handheld = platform::handheld();
        d.have = true;
        std::lock_guard<std::mutex> lock(g_displayMutex);
        g_display = d;
    }

    std::string json()
    {
        const System sys = system();
        const Cpu c = cpu();
        const Power pw = power();
        const rhi::DeviceReport gfx = rhi::deviceReport();
        JsonOut j;
        j.object();
        j.i("schema", 1);
        j.str("what", "GTA San Andreas Recompiled device report. No serial numbers, accounts, paths or personal data (docs/DEBUGGING.md).");
        j.str("generated_utc", sa_clock::utcStamp("%Y-%m-%dT%H:%M:%SZ"));
        j.object("build")
            .str("version", *SA_BUILD_VERSION ? SA_BUILD_VERSION : "?")
            .str("commit", *SA_BUILD_COMMIT ? SA_BUILD_COMMIT : "unknown")
            .str("type", *SA_BUILD_TYPE ? SA_BUILD_TYPE : "-")
            .str("compiled", std::string(__DATE__) + " " + __TIME__)
            .str("platform", platformName())
            .str("arch", arch())
            .u("pointer_bits", sizeof(void *) * 8)
            .end();
        j.object("system")
            .str("os", sys.os)
            .str("os_version", sys.osVersion)
            .str("kernel", sys.kernel)
            .str("manufacturer", sys.manufacturer)
            .str("brand", sys.brand)
            .str("model", sys.model)
            .str("device", sys.device)
            .str("machine", sys.machine)
            .str("board", sys.board)
            .str("hardware", sys.hardware)
            .str("soc", sys.soc)
            .str("soc_manufacturer", sys.socMaker)
            .str("soc_model", sys.socModel)
            .i("android_api", sys.sdk)
            .str("android_release", sys.release)
            .str("android_codename", sys.codename)
            .str("security_patch", sys.security)
            .str("build_id", sys.buildId)
            .str("build_fingerprint", sys.fingerprint)
            .str("cpu_abis", sys.abis)
            .str("gles_version_property", sys.glesVersion)
            .str("egl_driver_property", sys.eglDriver)
            .str("vulkan_hal_property", sys.vulkanHal)
            .str("gl_renderer", "not logged: the game draws with Vulkan (or Metal / D3D11) and opens no GL context; egl_driver_property names the GL driver")
            .end();
        j.object("cpu");
        j.str("model", c.model);
        j.u("logical_cores", c.logical);
        j.str("architecture", c.architecture);
        j.array("core_types");
        for (const std::string &s : c.cores)
            j.str(s);
        j.end();
        j.array("max_mhz_per_core");
        for (int m : c.maxMhz)
            j.i(nullptr, m);
        j.end();
        j.str("features", c.features);
        j.end();
        {
            const std::string mi = readSmall("/proc/meminfo", 4096);
            j.object("memory");
            j.u("total_mb", platform::systemRamMb());
            if (!mi.empty())
            {
                j.u("available_mb", meminfoKb(mi, "MemAvailable:") / 1024);
                j.u("swap_total_mb", meminfoKb(mi, "SwapTotal:") / 1024);
            }
            j.end();
        }
        {
            const Display d = display();
            const platform::UiScreen &ui = d.ui;
            j.object("display");
            j.b("known", d.have).i("window_width", d.w).i("window_height", d.h).num("refresh_hz", d.hz).num("ui_dpi", ui.dpi);
            j.b("touch_device", ui.touchDevice).b("handheld", d.handheld);
            j.str("safe_insets_ltrb", fmt<512>("%.0f,%.0f,%.0f,%.0f", ui.insetL, ui.insetT, ui.insetR, ui.insetB));
            j.end();
        }
        j.object("power");
        j.str("battery", pw.battery);
        j.array("thermal_zones");
        for (const auto &z : pw.zones)
            j.object().str("type", z.first).num("celsius", z.second).end();
        j.end();
        j.end();
        j.object("graphics");
        j.str("backend", gfx.backend.empty() ? "not started yet" : gfx.backend);
        j.str("adapter", gfx.adapter);
#if defined(__ANDROID__)
        j.str("gpu_driver_in_use", sa_android::driverDescription());
#endif
        if (!gfx.json.empty())
            j.raw("vulkan", gfx.json);
        j.end();
        j.raw("gpu_events", rhi::gpuEventsJson());
        j.end();
        return scrubbed(j.text()) + "\n";
    }

    std::string oneLine()
    {
        const System s = system();
        std::string o = (s.manufacturer.empty() ? s.os : s.manufacturer + " " + s.model) + ", " + s.os + " " + s.osVersion;
        if (!s.soc.empty())
            o += ", " + s.soc;
        return o;
    }

    std::string text()
    {
        const System sys = system();
        const Cpu c = cpu();
        const Power pw = power();
        const rhi::DeviceReport gfx = rhi::deviceReport();
        std::string t = "device report (the same, complete, in device.json; no serial numbers, accounts or paths):\n";
        t += "device: " + (sys.manufacturer.empty() ? std::string("-") : sys.manufacturer + " " + sys.model + " (" + sys.device + ")") +
             ", " + sys.os + " " + sys.osVersion + (sys.security.empty() ? "" : ", security patch " + sys.security) +
             (sys.buildId.empty() ? "" : ", build " + sys.buildId) + "\n";
        if (!sys.soc.empty() || !sys.board.empty())
            t += "  soc: " + sys.soc + (sys.board.empty() ? "" : " (platform " + sys.board + ")") +
                 (sys.eglDriver.empty() ? "" : ", GL driver " + sys.eglDriver) + (sys.vulkanHal.empty() ? "" : ", Vulkan HAL " + sys.vulkanHal) + "\n";
        if (!sys.kernel.empty())
            t += "  kernel: " + sys.kernel + (sys.abis.empty() ? "" : ", ABIs " + sys.abis) + "\n";
        std::string cores;
        for (const std::string &s : c.cores)
            cores += (cores.empty() ? "" : ", ") + s;
        std::string mhz;
        for (size_t i = 0; i < c.maxMhz.size(); ++i)
            mhz += (i ? " " : "") + std::to_string(c.maxMhz[i]);
        t += fmt<512>("cpu: %u logical cores", c.logical) + (c.model.empty() ? "" : ", " + c.model) + (cores.empty() ? "" : ": " + cores) +
             (mhz.empty() ? "" : "; max MHz per core " + mhz) + "\n";
        const std::string mi = readSmall("/proc/meminfo", 4096);
        t += fmt<512>("memory: %.1f GB", static_cast<double>(platform::systemRamMb()) / 1024.0) +
             (mi.empty() ? "" : fmt<512>(", %.1f GB available", static_cast<double>(meminfoKb(mi, "MemAvailable:")) / 1048576.0)) + "\n";
        {
            const Display d = display();
            t += fmt<512>("display: window %dx%d, %.0f Hz, %s\n", d.w, d.h, d.hz, d.handheld ? "handheld" : "desktop");
        }
        std::string zones;
        for (size_t i = 0; i < pw.zones.size() && i < 8; ++i)
            zones += (i ? ", " : "") + pw.zones[i].first + " " + fmt<512>("%.1f", pw.zones[i].second);
        if (!pw.battery.empty() || !zones.empty())
            t += "power: battery " + (pw.battery.empty() ? std::string("-") : pw.battery) + (zones.empty() ? "" : "; thermal " + zones + " (C)") + "\n";
        if (gfx.summary.empty())
            t += "gpu: " + (gfx.backend.empty() ? std::string("not started yet") : gfx.backend + " on " + gfx.adapter) + "\n";
        else
            t += gfx.summary;
#if defined(__ANDROID__)
        t += "  gpu driver in use: " + sa_android::driverDescription() + "\n";
#endif
        const std::string events = rhi::gpuEventsText();
        t += events.empty() ? std::string("graphics events: none\n") : "graphics events:\n" + events;
        return scrubbed(t);
    }

    bool writeJson(const std::string &path)
    {
        const std::string s = json();
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out << s;
        return static_cast<bool>(out);
    }
}

// For the platform library's failure path (src/android/device_status.cpp), which cannot call into the game's code directly.
extern "C" bool sa_debug_write_device_json(const char *path)
{
    return sa_debug::device::writeJson(path);
}
