// The launcher's Graphics model (launcher/model/graphics.h), headless: the DLSS status for each case (no RTX card, a build
// without SA_STREAMLINE, no game yet, DLLs missing, D3D11 chosen, ready), the RTX name test, build_info.json, the sa.ini
// round trip of the renderer and upscaler choices, the build's environment once the SDK is there and the fetch command.
// Made-up folders under argv[1] only. Run by tools/launcher_graphics_check.py.
#include "model/graphics.h"

#include "core/i18n.h"
#include "util/file_io.h"

#include "settings/profiles.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace i18n
{
    const EmbeddedLang kEmbedded[] = {{""}};
    const int kEmbeddedCount = 0;
}

namespace fs = std::filesystem;
namespace gfx = launcher::graphics;

static int g_failures = 0, g_checks = 0;

static void check(bool ok, const std::string &what)
{
    ++g_checks;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok)
        ++g_failures;
}

static void putFile(const fs::path &p, const std::string &text)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}

static const char *dlssName(gfx::Dlss d)
{
    switch (d)
    {
    case gfx::Dlss::NotHere: return "NotHere";
    case gfx::Dlss::NoRtx: return "NoRtx";
    case gfx::Dlss::NoBuildSupport: return "NoBuildSupport";
    case gfx::Dlss::NotBuilt: return "NotBuilt";
    case gfx::Dlss::FilesMissing: return "FilesMissing";
    case gfx::Dlss::NeedsVulkan: return "NeedsVulkan";
    case gfx::Dlss::Ready: return "Ready";
    }
    return "?";
}

static void expectState(const gfx::Probe &p, gfx::Dlss want, const std::string &what, bool offerGet)
{
    const gfx::Status s = gfx::dlssStatus(p);
    check(s.state == want && s.offerGet == offerGet,
          what + ": " + dlssName(s.state) + (s.offerGet ? " +get" : "") + " \"" + s.text + "\" (want " + dlssName(want) +
              (offerGet ? " +get" : "") + ")");
}

int main(int argc, char **argv)
{
    const fs::path base = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "graphics_check";
    std::error_code ec;
    fs::remove_all(base, ec);
    const fs::path game = base / "game", source = base / "source", empty = base / "empty";
    fs::create_directories(empty);

    // ---- the RTX name test -------------------------------------------------------------------------------------------
    check(gfx::isRtx({0x10DE, "NVIDIA GeForce RTX 5090 Laptop GPU"}), "RTX 5090 Laptop is RTX");
    check(gfx::isRtx({0x10DE, "NVIDIA RTX A4000"}), "RTX A4000 is RTX");
    check(gfx::isRtx({0x10DE, "NVIDIA TITAN RTX"}), "TITAN RTX is RTX");
    check(!gfx::isRtx({0x10DE, "NVIDIA GeForce GTX 1080 Ti"}), "GTX 1080 Ti is not RTX");
    check(!gfx::isRtx({0x8086, "Intel(R) Arc(TM) RTX-like Graphics"}), "an Intel card is never RTX");
    check(!gfx::isRtx({0x10DE, "NVIDIA GeForce RTXTURBO"}), "RTX must be a word");

    // ---- sa.ini round trip ------------------------------------------------------------------------------------------
    {
        const std::string before = "iso=C:\\disc.iso\ndefaults.version=4\n# a comment\ndisplay.upscaler=1\nwindow.display=Generic\n";
        gfx::Choices c = gfx::readChoices(before);
        check(c.renderer == -1 && c.upscaler == 1, "read: no renderer key (-1), upscaler 1");
        c.renderer = gfx::kVulkan;
        c.upscaler = gfx::kUpscaleDlss;
        const std::string after = gfx::writeChoices(before, c);
        const gfx::Choices back = gfx::readChoices(after);
        check(back.renderer == 1 && back.upscaler == 10, "write then read: Vulkan (1) and DLSS (10)");
        check(after.find("iso=C:\\disc.iso\n") != std::string::npos && after.find("# a comment\n") != std::string::npos &&
                  after.find("window.display=Generic\n") != std::string::npos,
              "every other line stays");
        check(after.find("display.upscaler=10") != std::string::npos && after.find("display.upscaler=1\n") == std::string::npos,
              "the upscaler line is replaced, not doubled");
        const std::string fresh = gfx::writeChoices("", {gfx::kD3D11, gfx::kUpscaleFsr1});
        check(fresh.find("defaults.version=") != std::string::npos && gfx::readChoices(fresh).renderer == 0,
              "a new sa.ini gets defaults.version and D3D11 (0)");
        const std::string unset = gfx::writeChoices(before, {-1, gfx::kUpscaleOff});
        check(unset.find("display.renderer") == std::string::npos, "renderer -1 writes no renderer key (the game's default)");
        // through a file, as the launcher does
        putFile(game / "sa.ini", after);
        check(gfx::readChoices(sa_util::readFile(game / "sa.ini")).upscaler == 10, "the file round trip");
    }

    // ---- build_info.json -------------------------------------------------------------------------------------------
    putFile(game / "sa.exe", "MZ");
    putFile(game / "build_info.json", "{\"source\": {\"version\": \"0.1.0\"}, \"opt\": \"quick\"}");
    gfx::BuildInfo b = gfx::readBuildInfo(game, "sa.exe");
    check(b.built && b.vulkan == -1 && b.dlss == -1, "an older build_info.json: built, Vulkan and DLSS not known");
    putFile(game / "build_info.json", "{\"rhi_vulkan\": true, \"streamline\": false}");
    b = gfx::readBuildInfo(game, "sa.exe");
    check(b.vulkan == 1 && b.dlss == 0, "rhi_vulkan true, streamline false");
    check(!gfx::readBuildInfo(empty, "sa.exe").built, "no sa.exe: not built");

    // ---- the DLSS status -------------------------------------------------------------------------------------------
    const std::vector<gfx::Adapter> rtx = {{0x8086, "Intel(R) Graphics"}, {0x10DE, "NVIDIA GeForce RTX 5090 Laptop GPU"}};
    const std::vector<gfx::Adapter> intel = {{0x8086, "Intel(R) UHD Graphics 770"}};
    const std::vector<gfx::Adapter> gtx = {{0x10DE, "NVIDIA GeForce GTX 1660"}};
    auto look = [&](const std::vector<gfx::Adapter> &gpus, bool known = true, bool windows = true) {
        return gfx::readProbe(game, "sa.exe", source, windows, gpus, known);
    };

    check(gfx::dlssStatus(look(rtx, true, false)).state == gfx::Dlss::NotHere, "not Windows: nothing shown");
    expectState(look(intel), gfx::Dlss::NoRtx, "an Intel card only", false);
    expectState(look(gtx), gfx::Dlss::NoRtx, "a GTX card", false);
    check(gfx::dlssStatus(look(intel)).detail.find("Intel(R) UHD Graphics 770") != std::string::npos, "NoRtx names the card");
    expectState(look({}), gfx::Dlss::NoRtx, "no card at all", false);

    putFile(game / "build_info.json", "{\"rhi_vulkan\": true, \"streamline\": false}");
    expectState(look(rtx), gfx::Dlss::NoBuildSupport, "built without SA_STREAMLINE, no SDK", true);
    check(gfx::dlssStatus(look(rtx)).detail.find("Build the game again") != std::string::npos, "the detail says what to do");
    check(!gfx::dlssBuiltIn(look(rtx)), "no DLSS in the upscaler choice");
    check(gfx::buildEnv(source, true).empty(), "no SDK: the build gets nothing");

    // the SDK unpacked as tools/deps.py streamline leaves it
    putFile(gfx::sdkDir(source) / "include" / "sl.h", "// sl.h");
    for (const char *dll : gfx::kDlssDlls)
        putFile(gfx::sdkDir(source) / "bin" / "x64" / dll, "MZ");
    check(gfx::sdkReady(source), "the SDK is ready");
    {
        const gfx::Status s = gfx::dlssStatus(look(rtx));
        check(s.state == gfx::Dlss::NoBuildSupport && !s.offerGet && s.rebuild, "built without, SDK here: build again (no Get)");
    }
    const auto env = gfx::buildEnv(source, true);
    check(env.size() == 2 && env[0].first == "SA_RHI_VULKAN" && env[0].second == "1" && env[1].first == "SA_STREAMLINE" &&
              env[1].second == "1",
          "SDK here: the build gets SA_RHI_VULKAN=1 SA_STREAMLINE=1");
    check(gfx::buildEnv(source, false).empty(), "not Windows: the build gets nothing");

    fs::remove(game / "sa.exe");
    expectState(look(rtx), gfx::Dlss::NotBuilt, "no game yet, SDK here", false);
    check(gfx::dlssStatus(look(rtx)).good, "no game yet, SDK here: green");
    fs::remove_all(gfx::sdkDir(source));
    expectState(look(rtx), gfx::Dlss::NotBuilt, "no game yet, no SDK", true);
    putFile(game / "sa.exe", "MZ");

    putFile(game / "build_info.json", "{\"rhi_vulkan\": true, \"streamline\": true}");
    expectState(look(rtx), gfx::Dlss::FilesMissing, "DLSS built in, no DLL", true);
    check(gfx::dlssStatus(look(rtx)).missing == 4, "4 missing");
    putFile(game / "sl.interposer.dll", "MZ");
    putFile(game / "sl.common.dll", "MZ");
    check(gfx::dlssStatus(look(rtx)).missing == 2, "2 missing");
    putFile(game / "sl.dlss.dll", "MZ");
    putFile(game / "nvngx_dlss.dll", "MZ");

    // all four there; sa.ini says DLSS with no renderer (D3D11, the default)
    putFile(game / "sa.ini", "defaults.version=4\ndisplay.upscaler=10\n");
    expectState(look(rtx), gfx::Dlss::NeedsVulkan, "files there, D3D11 (the default)", false);
    putFile(game / "sa.ini", "defaults.version=4\ndisplay.renderer=0\ndisplay.upscaler=10\n");
    expectState(look(rtx), gfx::Dlss::NeedsVulkan, "files there, D3D11 chosen", false);
    putFile(game / "sa.ini", "defaults.version=4\ndisplay.renderer=1\ndisplay.upscaler=1\n");
    {
        const gfx::Status s = gfx::dlssStatus(look(rtx));
        check(s.state == gfx::Dlss::Ready && s.good && !s.chosen && s.text.find("NVIDIA RTX found") != std::string::npos,
              "Vulkan, FSR 1: ready, not chosen: \"" + s.text + "\"");
        check(s.gpu == "NVIDIA GeForce RTX 5090 Laptop GPU", "the RTX card is named, not the Intel one");
    }
    putFile(game / "sa.ini", "defaults.version=4\ndisplay.renderer=1\ndisplay.upscaler=10\n");
    check(gfx::dlssStatus(look(rtx)).chosen, "Vulkan, DLSS: ready and chosen");
    check(gfx::dlssStatus(look(rtx, false)).text.find("GPU not checked") != std::string::npos, "cards unknown: ready, not checked");
    check(gfx::dlssBuiltIn(look(rtx)) && gfx::vulkanState(look(rtx)) == gfx::Vulkan::InBuild, "DLSS built in, Vulkan in the build");

    // an older build_info.json: the four DLLs say DLSS is built in (the build copies them only then)
    putFile(game / "build_info.json", "{}");
    check(gfx::dlssBuiltIn(look(rtx)) && gfx::dlssStatus(look(rtx)).guessed, "build_info silent, 4 DLLs: built in (guessed)");
    fs::remove(game / "nvngx_dlss.dll");
    check(!gfx::dlssBuiltIn(look(rtx)), "build_info silent, 3 DLLs: not offered");
    expectState(look(rtx), gfx::Dlss::FilesMissing, "build_info silent, 3 DLLs", true);
    putFile(game / "build_info.json", "{\"rhi_vulkan\": false, \"streamline\": false}");
    check(gfx::vulkanState(look(rtx)) == gfx::Vulkan::NeedsBuild, "a D3D11-only build: the Vulkan choice needs a new build");

    // ---- the Renderer choice (Setup's build step, Settings > Graphics) ---------------------------------------------
    {
        namespace profiles = settings::profiles;
        const fs::path home = base / "renderer";
        const fs::path src = home / "source"; // no Streamline SDK here
        auto gameSeesOldInstall = [](const std::string &text) {
            return !profiles::classifyDefaults(profiles::parseIni(text)).firstInstall();
        };
        // the launcher's own first sa.ini: only iso= (the disc chosen in Setup), then the Renderer row writes Vulkan
        const std::string isoOnly = "iso=C:\\Games\\sa.iso\n";
        check(profiles::needsDefaultsMark("") && profiles::needsDefaultsMark(isoOnly) && !profiles::needsDefaultsMark("defaults.version=5\n") &&
                  !profiles::needsDefaultsMark("display.upscaler=0\n") && !profiles::needsDefaultsMark("iso=x\ndisplay.renderer=1\n"),
              "needsDefaultsMark: empty or iso= only, yes; a version line or any setting, no");
        const std::string chosen = gfx::writeChoices(isoOnly, {gfx::kVulkan, gfx::kUpscaleOff});
        check(gfx::readChoices(chosen).renderer == gfx::kVulkan && chosen.find("iso=C:\\Games\\sa.iso\n") != std::string::npos,
              "Setup, first choice (sa.ini has only iso=): Vulkan written, the disc line kept");
        check(!gameSeesOldInstall(chosen), "... and the game still counts it as a NEW install (defaults.version written with it)");
        check(gameSeesOldInstall("iso=x\ndisplay.renderer=1\ndisplay.upscaler=0\n"), "(the old behaviour, without the mark, would have been an old install)");
        const std::string settings6 = "iso=x\ndisplay.renderer=1\ndisplay.upscaler=10\ndefaults.version=6\n";
        check(!gameSeesOldInstall(settings6) && gfx::readChoices(settings6).renderer == gfx::kVulkan &&
                  gfx::readChoices(settings6).upscaler == gfx::kUpscaleDlss,
              "older marked launcher-only graphics choices still use first-run defaults and retain the explicit choices");
        const std::string d3d = gfx::writeChoices("", {gfx::kD3D11, gfx::kUpscaleOff});
        check(!gameSeesOldInstall(d3d) && gfx::readChoices(d3d).renderer == 0, "no sa.ini yet, Direct3D 11 chosen: a new install, 0 written");
        // a second choice neither doubles the mark nor lowers it
        const std::string again = gfx::writeChoices(chosen, {gfx::kD3D11, gfx::kUpscaleOff});
        size_t marks = 0;
        for (size_t at = again.find("defaults.version="); at != std::string::npos; at = again.find("defaults.version=", at + 1))
            ++marks;
        check(marks == 1 && gfx::readChoices(again).renderer == 0 && !gameSeesOldInstall(again), "choosing again: one mark, D3D11 back, still a new install");
        // an old player's file (settings, no mark) stays old: the choice must not hand it the new defaults
        check(gameSeesOldInstall(gfx::writeChoices("window.width=800\n", {gfx::kVulkan, gfx::kUpscaleOff})), "an old player's sa.ini stays an old install after the choice");

        // -- what the Vulkan choice needs (Settings says it, the build list follows)
        putFile(home / "game" / "sa.exe", "MZ");
        auto probe = [&](const std::string &info, const std::string &ini, bool windows = true, int driver = -1) {
            putFile(home / "game" / "build_info.json", info);
            putFile(home / "game" / "sa.ini", ini);
            return gfx::readProbe(home / "game", "sa.exe", src, windows, {}, false, driver);
        };
        gfx::Probe p = probe("{\"rhi_vulkan\": false, \"streamline\": false}", "defaults.version=5\ndisplay.renderer=1\n");
        check(gfx::vulkanState(p) == gfx::Vulkan::NeedsBuild && gfx::wantsVulkanBuild(p), "built without Vulkan, Vulkan chosen: needs a new build");
        p = probe("{\"rhi_vulkan\": false}", "defaults.version=5\n");
        check(gfx::vulkanState(p) == gfx::Vulkan::NeedsBuild && !gfx::wantsVulkanBuild(p), "built without Vulkan, D3D11: nothing to add");
        fs::remove(home / "game" / "sa.exe");
        p = probe("{}", "iso=x\ndisplay.renderer=1\n");
        check(gfx::vulkanState(p) == gfx::Vulkan::BuildAdds && gfx::wantsVulkanBuild(p), "no game yet, Vulkan chosen: the first build adds it");
        putFile(home / "game" / "sa.exe", "MZ");
        p = probe("{\"rhi_vulkan\": true}", "defaults.version=5\ndisplay.renderer=1\n");
        check(gfx::vulkanState(p) == gfx::Vulkan::InBuild, "Vulkan in the build: nothing to build");
        p = probe("{}", "defaults.version=5\ndisplay.renderer=1\n");
        check(gfx::vulkanState(p) == gfx::Vulkan::InBuild, "build_info silent: offered as before (the game falls back when it lacks it)");
        check(gfx::vulkanState(probe("{}", "", false)) == gfx::Vulkan::NotHere, "not Windows: no Renderer row");
        check(probe("{}", "", true, 0).vulkanDriver == 0 && probe("{}", "", true, 1).vulkanDriver == 1 && probe("{}", "").vulkanDriver == -1,
              "the Vulkan driver check is carried in the probe");

        // -- the build's environment: Direct3D 11 alone, Vulkan alone, Vulkan with DLSS, switching back
        auto has = [](const std::vector<std::pair<std::string, std::string>> &env, const char *key) {
            for (const auto &kv : env)
                if (kv.first == key && kv.second == "1")
                    return true;
            return false;
        };
        const auto d3dOnly = gfx::buildEnv(src, true, gfx::wantsVulkanBuild(probe("{\"rhi_vulkan\": false}", "defaults.version=5\n")));
        check(d3dOnly.empty(), "build env, Direct3D 11 alone: nothing (no Vulkan libraries, no shader compilers)");
        const auto vkOnly = gfx::buildEnv(src, true, gfx::wantsVulkanBuild(probe("{\"rhi_vulkan\": false}", "display.renderer=1\n")));
        check(vkOnly.size() == 1 && has(vkOnly, "SA_RHI_VULKAN") && !has(vkOnly, "SA_STREAMLINE"), "build env, Vulkan alone: SA_RHI_VULKAN=1 and no Streamline");
        check(gfx::buildEnv(src, false, true).empty(), "build env, not Windows: nothing even when asked");
        // switching back to Direct3D 11 after a build with Vulkan: the next build keeps it (the way back stays, nothing is dropped)
        const auto backAgain = gfx::buildEnv(src, true, gfx::wantsVulkanBuild(probe("{\"rhi_vulkan\": true}", "defaults.version=5\ndisplay.renderer=0\n")));
        check(has(backAgain, "SA_RHI_VULKAN") && !has(backAgain, "SA_STREAMLINE"), "build env, back to D3D11 on a build that has Vulkan: Vulkan stays built in");
        // with the DLSS SDK: both, as before, with or without the Vulkan choice
        putFile(gfx::sdkDir(src) / "include" / "sl.h", "// sl.h");
        for (const char *dll : gfx::kDlssDlls)
            putFile(gfx::sdkDir(src) / "bin" / "x64" / dll, "MZ");
        const auto both = gfx::buildEnv(src, true, true);
        check(both.size() == 2 && has(both, "SA_RHI_VULKAN") && has(both, "SA_STREAMLINE"), "build env, Vulkan with DLSS: SA_RHI_VULKAN=1 SA_STREAMLINE=1");
        const auto sdkOnly = gfx::buildEnv(src, true, false);
        check(sdkOnly.size() == 2 && has(sdkOnly, "SA_STREAMLINE"), "build env, the SDK fetched, D3D11: DLSS and Vulkan as before");
    }

    // ---- the fetch command -------------------------------------------------------------------------------------------
    const auto args = gfx::fetchArgs("tools/deps.py", game);
    check(args.size() == 4 && args[0] == "tools/deps.py" && args[1] == "streamline" && args[2] == "--game-dir" &&
              fs::path(args[3]) == game,
          "Get DLSS files runs deps.py streamline --game-dir <game>");

    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    fs::remove_all(base, ec);
    return g_failures ? 1 : 0;
}
