// No game or player files. The runner supplies a temporary data home.
#include "core/session/play_time.h"
#include "model/auto_start.h"
#include "util/playtime.h"

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

int main(int argc, char **argv)
{
    using launcher::autostart::Action;
    if (argc < 4)
        return 2;
    const std::filesystem::path data = argv[2];
    const std::string id = argv[3], mode = argv[1];
    if (mode == "decisions")
    {
        launcher::autostart::Once off, wait, unready, blocked;
        if (!sa_util::playtime::gameId("future_title-2") || sa_util::playtime::gameId("") ||
            sa_util::playtime::gameId("../sa") || sa_util::playtime::gameId("sa/other") ||
            sa_util::playtime::gameId("sa\\other") || sa_util::playtime::gameId("C:sa") ||
            sa_util::playtime::gameId("SA") || sa_util::playtime::gameId("con") ||
            sa_util::playtime::gameId("com1") || sa_util::playtime::gameId(std::string(65, 'a')))
            return 1;
        if (off.consider(true, false, false, true) != Action::Skip ||
            off.consider(true, true, false, true) != Action::Skip ||
            wait.consider(true, true, true, false) != Action::Wait ||
            wait.consider(true, true, false, true) != Action::Play ||
            wait.consider(true, true, false, true) != Action::Skip ||
            unready.consider(true, true, false, false) != Action::Skip ||
            unready.consider(true, true, false, true) != Action::Skip ||
            blocked.consider(false, true, false, true) != Action::Skip)
            return 1;
        return 0;
    }
    if (mode == "session" || mode == "hidden")
    {
        core::playtime::countIn(data, id.c_str(), mode == "hidden");
        std::this_thread::sleep_for(std::chrono::milliseconds(1200));
        core::playtime::shutdown();
        return 0;
    }
    if (mode == "total")
    {
        std::cout << sa_util::playtime::totalSeconds(data, id) << '\n';
        return 0;
    }
    if (mode == "adopt" && argc == 5)
        return sa_util::playtime::adoptSeconds(data, id, std::stoull(argv[4])) ? 0 : 1;
    return 2;
}
