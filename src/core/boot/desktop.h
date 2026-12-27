// One desktop boot path for isolated disc profiles. Call once from main.
// Only the host knows which guest functions are safe to replace on this disc.
#pragma once

#include "core/boot/start.h"
#include "core/game_info.h"
#include "debug/watchdog.h"
#include "platform/env_file.h"
#include "platform/platform.h"
#include "ps2_runtime.h"
#include "runtime/ps2_control.h"
#include "util/env.h"
#include "util/file_io.h"
#include "util/sha1.h"

#include <exception>
#include <filesystem>
#include <iostream>

bool ps2GameEndedUnexpectedly(uint32_t *pc, uint32_t *ra);

namespace core::boot
{
    struct Desktop
    {
        Disc disc;
        const char *isoEnv;
        void (*configure)();
        void (*attach)(PS2Runtime &);
        int (*install)(PS2Runtime &, const std::filesystem::path &);
    };

    inline int runDesktop(int argc, char **argv, const GameInfo &game, const Desktop &host)
    {
        namespace fs = std::filesystem;
        const auto &disc = host.disc;
        const auto log = [&]() -> std::ostream & { return std::cerr << '[' << game.id << "] "; };
        try
        {
            if (!sa_env::isNonEmpty(game.dataEnv))
            {
                log() << "Set " << game.dataEnv << " to an isolated data folder.\n";
                return kError;
            }
            const fs::path image = locateIso(argc, argv, {host.isoEnv});
            if (image.empty())
            {
                log() << "Pass the disc image as the first argument.\n";
                return kNoDisc;
            }
            gtasa::IsoImage iso;
            if (!iso.open(image))
            {
                log() << iso.error() << '\n';
                return kDiscUnreadable;
            }
            const fs::path data = fs::absolute(sa_util::pathOf(sa_env::strOr(game.dataEnv)));
            const fs::path elf = data / "cache" / disc.elfName;
            std::string error;
            if (const int code = stageElf(iso, disc, elf, error))
            {
                log() << error << '\n';
                return code;
            }
            // stageElf validates the disc but can reuse a cache file by size alone.
            {
                const auto bytes = sa_util::readBytes(elf);
                if (gtasa::sha1Hex(bytes.data(), bytes.size()) != disc.elfSha1)
                {
                    log() << "Cached ELF does not match the disc.\n";
                    return kWrongDisc;
                }
            }
            // Match the hidden profile and the other desktop games for manual launches.
            if (!sa_env::isNonEmpty("PS2X_GS"))
                platform::setEnvVar("PS2X_GS", "hw");
            if (ps2control::hiddenMode())
                platform::setEnvVar("PS2X_AUDIO_SIM", "1");
            if (!sa_env::isNonEmpty("PS2X_CONTROL_PORT"))
                platform::setEnvVar("PS2X_CONTROL_PORT", std::to_string(game.controlPort).c_str());
            if (host.configure)
                host.configure();
            MappedDisc mounted(iso);
            ps2_disc::setImage(&mounted);
            struct Unmount
            {
                ~Unmount() { ps2_disc::setImage(nullptr); }
            } unmount;
            PS2Runtime::configureIoPathsFromElf(elf.string());
            auto paths = PS2Runtime::getIoPaths();
            paths.mcRoot = data / "mc0";
            if (!iso.isCompressed())
                paths.cdImage = fs::absolute(image);
            PS2Runtime::setIoPaths(paths);

            log() << "Verified " << disc.elfName << ", data folder " << data << '\n';
            PS2Runtime runtime;
            host.attach(runtime);
#ifdef PORT_DECLARED_FEATURES
            ps2control::addCommand("portfeatures", [](const std::string &, ps2control::Reply reply) {
                reply("ok declared" PORT_DECLARED_FEATURES);
            });
#endif
            if (!runtime.initialize(disc.title) || !runtime.loadELF(elf.string()))
                return kInitFailed;
            PS2Runtime::setIoPaths(paths); // loadELF points the card at the ELF directory
            if (const int code = host.install(runtime, data))
                return code;
            gtasa::startWatchdog(runtime);
            runtime.run();

            uint32_t pc = 0, ra = 0;
            const bool failed = ps2GameEndedUnexpectedly(&pc, &ra);
            if (failed)
                log() << "Guest thread ended at pc=0x" << std::hex << pc << " ra=0x" << ra << '\n';
            std::cout.flush();
            std::cerr.flush();
            platform::exitNow(failed ? kError : kOk); // runtime workers can still be unwinding
        }
        catch (const std::exception &e)
        {
            log() << e.what() << '\n';
            return kError;
        }
    }
}
