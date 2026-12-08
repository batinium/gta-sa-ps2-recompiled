#include "model/readiness.h"

#include "core/i18n.h"

namespace launcher::readiness
{
    Verdict check(const Inputs &in)
    {
        // the first thing that is wrong, the certain ones first
        if (!in.discOk)
            return {Level::Failed, true, in.discProblem.empty() ? std::string(tr("The disc image can't be opened. Choose it again.")) : in.discProblem};
        if (in.needsPack && !in.packReady)
            return {Level::Failed, true, in.packProblem + ". " + tr("Choose the game pack first.")};
        if (in.deviceLevel == 3)
            return {Level::Failed, false, tr("This phone can't run the game. See Settings > Device.")};
        if (in.freeKnown && in.freeBytes < kLowStorage)
            return {Level::Warn, false, trf("Only {0} MB free: saving may fail.", {std::to_string(in.freeBytes / 1000000)})};
        return {};
    }
}
