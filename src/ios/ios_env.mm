// [ios] The log and env.txt (ios_app.h): stdout / stderr copied to Documents/logs/game.log, switches read from
// Documents/env.txt before the game starts (as Android's).
#import <Foundation/Foundation.h>

#include "ios/ios_app.h"
#include "util/kv.h" // sa_util::forEachEnvTxtLine

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace sa_ios
{
    double freeDiskGb()
    {
        NSDictionary *fs = [NSFileManager.defaultManager attributesOfFileSystemForPath:@(documentsDir().c_str()) error:nil];
        return fs ? [fs[NSFileSystemFreeSize] doubleValue] / 1e9 : 0.0;
    }

    void startLog()
    {
        const std::string logs = documentsDir() + "/logs";
        [NSFileManager.defaultManager createDirectoryAtPath:@(logs.c_str()) withIntermediateDirectories:YES attributes:nil error:nil];
        const std::string path = logs + "/game.log";
        std::rename(path.c_str(), (logs + "/game.previous.log").c_str());
        FILE *file = std::fopen(path.c_str(), "w");
        if (!file)
            return;
        // stdout and stderr into one pipe; a thread copies it to the file and to the console it had before
        int fds[2];
        if (pipe(fds) != 0)
        {
            std::fclose(file);
            return;
        }
        const int console = dup(STDERR_FILENO);
        std::fflush(stdout);
        std::fflush(stderr);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        setvbuf(stdout, nullptr, _IOLBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
        std::thread([rd = fds[0], file, console] {
            char buf[4096];
            for (;;)
            {
                const ssize_t n = read(rd, buf, sizeof(buf));
                if (n <= 0)
                    break;
                std::fwrite(buf, 1, static_cast<size_t>(n), file);
                std::fflush(file);
                if (console >= 0)
                    (void)write(console, buf, static_cast<size_t>(n));
            }
        }).detach();
    }

    void loadEnvFile()
    {
        sa_util::forEachEnvTxtLine(documentsDir() + "/env.txt", [](const std::string &line, const std::string &name, const std::string &value) {
            setenv(name.c_str(), value.c_str(), 1);
            std::fprintf(stderr, "[ios] env.txt: %s\n", line.c_str());
        });
    }

}
