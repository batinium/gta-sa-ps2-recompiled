// The phone launcher's ready-to-play verdict (launcher/model/readiness.cpp): what blocks Play, what only warns, and which
// problem is named first. Run: python3 tools/readiness_check.py
#include "core/i18n.h"
#include "model/readiness.h"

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
    in.packProblem = "Made for another version";
    v = check(in);
    check(v.blocksPlay && v.line.rfind("Made for another version. ", 0) == 0, "a pack that is not ready blocks Play and says why");
    in.needsPack = false;
    check(!check(in).blocksPlay, "a build that carries the game asks for no pack");

    in.needsPack = true;
    in.discOk = false;
    in.discProblem = "The copy did not finish";
    v = check(in);
    check(v.blocksPlay && v.line == "The copy did not finish", "the disc comes before the pack, in the disc check's words");
    in.discProblem.clear();
    check(!check(in).line.empty(), "a disc problem with no words still has a line");

    std::printf("readiness_test: %s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
