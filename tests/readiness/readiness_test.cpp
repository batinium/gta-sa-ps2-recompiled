// The phone launcher's ready-to-play verdict (launcher/model/readiness.cpp): what blocks Play, what only warns, and which
// problem is named first. Run: python3 tools/readiness_check.py
#include "core/i18n.h"
#include "model/phone_hooks.h"
#include "model/readiness.h"

#include <chrono>
#include <cstdio>
#include <string>

namespace i18n
{
    const EmbeddedLang kEmbedded[] = {{""}}; // no languages: the English texts
    const int kEmbeddedCount = 0;
}

using namespace launcher::readiness;

static int failures = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failures += ok ? 0 : 1;
}

int main()
{
    Inputs good;
    good.freeKnown = true;
    good.freeBytes = 8ull * 1000 * 1000 * 1000;
    good.deviceLevel = 1;
    Verdict v = check(good);
    check(v.level == Level::Ready && !v.blocksPlay && v.line.empty(), "everything fine: ready, nothing to say");
    check(check(Inputs{}).level == Level::Ready, "nothing known (no storage answer, no device check): ready");

    Inputs in = good;
    in.deviceLevel = 2;
    check(check(in).level == Level::Ready, "a device that works with a workaround: ready");

    in.deviceLevel = 3;
    v = check(in);
    check(v.level == Level::Failed && !v.blocksPlay && v.line.find("Settings > Device") != std::string::npos,
          "a device that can't run it: said, with where to look; the platform refuses the start with its details");

    in = good;
    in.freeBytes = 120ull * 1000 * 1000;
    v = check(in);
    check(v.level == Level::Warn && !v.blocksPlay && v.line.find("120 MB") != std::string::npos, "low storage: a warning only");
    in.freeKnown = false;
    check(check(in).level == Level::Ready, "storage unknown: no warning");

    in = good;
    in.packReady = false;
    in.packProblem = "Made for another version: make it again";
    v = check(in);
    check(v.blocksPlay && v.line.rfind("Made for another version: make it again. ", 0) == 0, "a pack that is not ready blocks Play and says why");
    in.needsPack = false;
    check(!check(in).blocksPlay, "a build that carries the game asks for no pack");

    in.needsPack = true;
    in.discOk = false;
    in.discProblem = "The copy did not finish";
    v = check(in);
    check(v.blocksPlay && v.line == "The copy did not finish", "the disc comes before the pack, in the disc check's words");
    in.discProblem.clear();
    check(!check(in).line.empty(), "a disc problem with no words still has a line");

    // the device state Home and Setup share (model/phone_hooks.h): the check's own words at level 3, asked every 4 seconds,
    // and a later pass lifts the warning with no restart
    using namespace launcher::phone;
    using Clock = std::chrono::steady_clock;
    Clock::time_point t = Clock::now() + std::chrono::hours(1);
    check(deviceState(t).level == 0, "no device hooks (a computer): level 0, no note");
    int level = 0;
    std::string words = "Your GPU driver offers Vulkan 1.1.0; the game needs 1.3.\nTry Turnip.";
    DeviceHooks hooks;
    hooks.summary = [] { return std::string("x"); };
    hooks.check = [] {};
    hooks.level = [&level] { return level; };
    hooks.blocker = [&words] { return words; };
    setDeviceHooks(hooks);
    t += std::chrono::seconds(10);
    check(deviceState(t).level == 0 && deviceState(t).reason.empty(), "level 0 (still checking): no warning");
    level = 3;
    check(deviceState(t + std::chrono::seconds(1)).level == 0, "asked once per 4 seconds, not every frame");
    t += std::chrono::seconds(10);
    check(deviceState(t).level == 3 && deviceState(t).reason == "Your GPU driver offers Vulkan 1.1.0; the game needs 1.3." &&
              deviceState(t).fix == "Try Turnip.",
          "level 3: the check's reason and fix, split at the line break");
    level = 2;
    words.clear();
    t += std::chrono::seconds(10);
    check(deviceState(t).level == 2 && deviceState(t).reason.empty(), "level 2: no warning text");
    level = 3;
    t += std::chrono::seconds(10);
    check(deviceState(t).level == 3 && deviceState(t).reason.empty() && deviceState(t).fix.empty(), "level 3 without words: level only");
    level = 1;
    t += std::chrono::seconds(10);
    check(deviceState(t).level == 1 && deviceState(t).reason.empty() && deviceState(t).fix.empty(), "a driver installed, check passes: the note goes");
    installDemoDevice(3);
    t += std::chrono::seconds(10);
    check(deviceState(t).level == 3 && !deviceState(t).fix.empty(), "the demo device (SA_LAUNCHER_DEVICE_DEMO=3) says level 3 with words");

    // the slow-phone note: a passing check on a known low-end GPU only; level 3 and unknown devices have none
    std::string gpu = "Mali-G52 MC2";
    hooks.gpuName = [&gpu] { return gpu; };
    hooks.blocker = [] { return std::string("why\nfix"); };
    setDeviceHooks(hooks);
    level = 2;
    t += std::chrono::seconds(10);
    check(deviceState(t).slow && deviceState(t).level == 2, "level 2 on a Mali-G52 MC2: the slow note");
    check(deviceState(t).untested, "a Mali: the not-tested note");
    level = 1;
    t += std::chrono::seconds(10);
    check(deviceState(t).slow, "level 1 on a Mali-G52 MC2: the slow note");
    level = 3;
    t += std::chrono::seconds(10);
    check(!deviceState(t).untested && !deviceState(t).slow && deviceState(t).reason == "why", "level 3: the red words, no slow note (level 3 wins)");
    level = 0;
    t += std::chrono::seconds(10);
    check(!deviceState(t).slow, "not checked yet: nothing");
    level = 2;
    for (const char *name : {"Mali-G715", "Adreno (TM) 650", "Adreno (TM) 840", "", "Some New GPU"})
    {
        gpu = name;
        t += std::chrono::seconds(10);
        check(!deviceState(t).slow, (std::string("no slow note for '") + name + "'").c_str());
        check(deviceState(t).untested == (std::string(name) == "Mali-G715"), (std::string("the not-tested note for '") + name + "'").c_str());
    }
    gpu = "Some New GPU";
    t += std::chrono::seconds(10);
    check(deviceState(t).unknown, "unidentified GPU does not receive a pass");
    gpu = "Adreno (TM) 740";
    hooks.unsupportedChip = [] { return true; };
    setDeviceHooks(hooks);
    t += std::chrono::seconds(10);
    check(deviceState(t).untested && !deviceState(t).unknown, "SoC verdict overrides the reported driver name");
    level = 3;
    t += std::chrono::seconds(10);
    check(deviceState(t).level == 3 && !deviceState(t).untested, "failed requirements take priority over family");
    level = 2;
    hooks.unsupportedChip = nullptr;
    hooks.gpuName = nullptr;
    setDeviceHooks(hooks);
    gpu = "Mali-G52 MC2";
    t += std::chrono::seconds(10);
    check(!deviceState(t).slow, "a device without a GPU name: nothing");
    installDemoDevice(4);
    t += std::chrono::seconds(10);
    check(deviceState(t).level == 2 && deviceState(t).slow, "demo 4 (SA_LAUNCHER_DEVICE_DEMO=4): level 2 on a Mali-G52 MC2, the slow note");
    installDemoDevice(2);
    t += std::chrono::seconds(10);
    check(deviceState(t).level == 2 && !deviceState(t).slow, "demo 2: level 2 on a capable GPU, no note");

    std::printf("readiness_test: %s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
