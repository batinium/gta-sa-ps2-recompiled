// [shared] A port supplies its own timing implementation and settings key.
#pragma once

#include "util/settings_rows.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace ui::port
{
    inline std::vector<settings::Choice> frameLimitChoices(int rate)
    {
        if (rate == 0 || rate < -1)
            return {};
        // The startup rate is also the reset value. Choices must contain
        // that value for F2 to label it and accept a reset.
        std::vector<settings::Choice> rates{{"60 FPS", 60}, {"90 FPS", 90}, {"120 FPS", 120}, {"144 FPS", 144},
                                            {"165 FPS", 165}, {"240 FPS", 240}, {"1000 FPS", 1000}};
        if (rate > 0)
        {
            auto pos = rates.begin();
            while (pos != rates.end() && pos->value < rate)
                ++pos;
            if (pos == rates.end() || pos->value != rate)
                rates.insert(pos, {std::to_string(rate) + " FPS", rate});
        }
        rates.push_back({"Uncapped", -1});
        return rates;
    }

    inline void registerFrameLimit(const settings::Rows &screen, std::string key, int rate, std::function<void(int)> apply)
    {
        auto rates = frameLimitChoices(rate);
        if (!rates.empty())
            screen.choice(std::move(key), "Frame limit", "Maximum requested update rate. The actual rate depends on the scene.",
                          std::move(rates), rate, {}, std::move(apply));
    }
}
