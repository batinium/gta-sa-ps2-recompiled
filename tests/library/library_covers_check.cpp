// Synthetic cover import and cache checks. HTTP uses a fake transport.
#include "model/library_covers.h"
#include "util/file_io.h"
#include "util/https.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

namespace lib = launcher::library;
namespace fs = std::filesystem;
int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    const fs::path files = argv[1];
    const std::string mode = argv[2];
    int failures = 0;
    const auto check = [&](bool ok, const char *name) {
        if (!ok)
        {
            ++failures;
            std::cerr << "FAIL " << name << '\n';
        }
    };
    if (mode == "fetch")
    {
        using namespace std::chrono_literals;
        int calls = 0, status = 200;
        sa_https::Request seen;
        std::string response = sa_util::readFile(files / "cover.jpg");
        sa_https::setTransport([&](const sa_https::Request &request, const std::atomic<bool> *) {
            seen = request;
            ++calls;
            return sa_https::Response{status, response, sa_https::Error::None, {}};
        });
        const auto awaitCover = [] {
            const auto until = std::chrono::steady_clock::now() + 3s;
            while (lib::coverBusy() && std::chrono::steady_clock::now() < until)
            {
                if (const int progress = lib::pollCover(); progress)
                    return progress;
                std::this_thread::sleep_for(1ms);
            }
            return 0;
        };
        check(!lib::coverBusy() && lib::pollCover() == 0 && !lib::requestCover("unknown") && !lib::requestCover("../sa"),
              "idle or unsupported title does not start a request");
        check(lib::requestCover("sa") && lib::coverBusy() && !lib::requestCover("lcs"), "only one request at a time");
        check(awaitCover() == 1 && lib::cover("sa") && lib::cover("sa")->width == 2, "the fetched JPEG is saved");
        check(calls == 1 && seen.url == "https://raw.githubusercontent.com/xlenore/ps2-covers/main/covers/default/SLUS-20946.jpg" &&
              seen.allowHosts == std::vector<std::string>{"raw.githubusercontent.com"} && seen.method == "GET" &&
              seen.maxBytes == (8u << 20) && seen.timeoutSeconds == 8 && !seen.allowLoopbackHttp && seen.maxRedirects == 0,
              "fixed HTTPS URL, single host, no redirects, bounded transport");
        check(!lib::requestCover("sa") && lib::pollCover() == 0, "saved cover needs no second fetch");

        response = sa_util::readFile(files / "animated.gif");
        check(lib::requestCover("bully") && awaitCover() == -1 && !lib::cover("bully"), "non-JPEG/PNG response is refused");
        check(seen.url.ends_with("/SLUS-21269.jpg"), "Bully uses its supported serial");
        response = sa_util::readFile(files / "cover.jpg");
        check(lib::requestCover("lcs") && lib::setCover("lcs", files / "cover.png") && awaitCover() == -1 &&
              lib::cover("lcs") && lib::cover("lcs")->width == 341, "a cover imported during the request is preserved");
        check(seen.url.ends_with("/SLUS-21423.jpg"), "LCS uses its own Stories serial");
        status = 404;
        check(lib::requestCover("vcs") && awaitCover() == -1 && !lib::cover("vcs"), "HTTP failure does not save a cover");
        status = 200;
        response = sa_util::readFile(files / "oversized.png");
        check(lib::requestCover("vcs") && awaitCover() == -1 && !lib::cover("vcs"), "oversized transport body is refused");
        response = sa_util::readFile(files / "cover.png");
        check(lib::requestCover("vcs") && awaitCover() == 1 && lib::cover("vcs") && lib::cover("vcs")->width == 341,
              "valid PNG is accepted and retry can complete");
        check(seen.url.ends_with("/SLUS-21590.jpg"), "VCS uses its own Stories serial");
        sa_https::setTransport({});
    }
    else if (mode == "automatic")
    {
        using namespace std::chrono_literals;
        using Clock = std::chrono::steady_clock;
        const auto now = Clock::now();
        std::vector<std::string> requests;
        const std::string jpeg = sa_util::readFile(files / "cover.jpg");
        sa_https::setTransport([&](const sa_https::Request &request, const std::atomic<bool> *) {
            requests.push_back(request.url);
            return request.url.ends_with("/SLUS-21269.jpg")
                ? sa_https::Response{404, {}, sa_https::Error::None, {}}
                : sa_https::Response{200, jpeg, sa_https::Error::None, {}};
        });
        const auto finishAutomatic = [&] {
            const auto until = Clock::now() + 3s;
            while (lib::coverBusy() && Clock::now() < until)
            {
                check(lib::pollCover() == 0, "background results do not surface as manual toasts");
                std::this_thread::sleep_for(1ms);
            }
            check(!lib::coverBusy(), "background request finishes");
        };
        check(lib::automaticCoverDownloads() && requests.empty(), "missing preference defaults to on without fetching yet");
        check(lib::setCover("sa", files / "cover.png") && lib::automaticCoverDownloads(),
              "default stays on when local art creates the covers folder");
        check(!lib::queueAutomaticCovers(false, now) && requests.empty(), "test frames do not queue downloads");
        check(lib::queueAutomaticCovers(true, now) && lib::coverBusy(), "first missing title starts in the background");
        finishAutomatic();
        check(requests.size() == 1 && requests.back().ends_with("/SLUS-21269.jpg") &&
              lib::cover("sa") && lib::cover("sa")->width == 341, "existing art is untouched and never fetched");

        check(lib::queueAutomaticCovers(true, now) && lib::setCover("lcs", files / "cover.png"),
              "local artwork can be imported while the next request runs");
        finishAutomatic();
        check(lib::cover("lcs") && lib::cover("lcs")->width == 341, "background publication preserves the local winner");
        check(lib::queueAutomaticCovers(true, now) && lib::setAutomaticCoverDownloads(false),
              "opt-out while the next request is pending");
        finishAutomatic();
        check(!lib::cover("vcs") && !lib::queueAutomaticCovers(true, now + 30s), "opt-out discards pending art and blocks future requests");

        check(lib::setAutomaticCoverDownloads(true) && lib::queueAutomaticCovers(true, now + 30s), "retry the failed cover once");
        finishAutomatic();
        check(requests.size() >= 4 && requests.back().ends_with("/SLUS-21269.jpg"), "failed request observes retry delay");
        check(lib::queueAutomaticCovers(true, now + 30s), "resume another missing cover after opting in again");
        finishAutomatic();
        check(lib::cover("vcs") && lib::cover("vcs")->width == 2, "the fetched cover is cached");
        check(lib::queueAutomaticCovers(true, now + 30s), "request artwork for the first preview");
        finishAutomatic();
        check(lib::cover("piglet") && requests.back().ends_with("/SLUS-20659.jpg"), "Piglet uses its own serial");
        check(lib::queueAutomaticCovers(true, now + 30s), "request artwork for the second preview");
        finishAutomatic();
        check(lib::cover("etheria") && requests.back().ends_with("/SLES-53768.jpg"), "Etheria uses its European serial");
        check(lib::clearCover("vcs") && !lib::queueAutomaticCovers(true, now + 120s) &&
              requests.size() == 7 && !lib::cover("vcs"), "retry limit and explicit removal prevent repeated requests");
        sa_https::setTransport({});
    }
    else if (mode == "automatic-reload")
    {
        check(lib::automaticCoverDownloads() && lib::cover("sa") && lib::cover("sa")->width == 341,
              "device-wide opt-in and local artwork survive restart");
    }
    else if (mode == "fetch-reload")
    {
        check(lib::cover("sa") && lib::cover("sa")->width == 2, "downloaded JPEG survives restart without a fetch");
        check(lib::cover("lcs") && lib::cover("lcs")->width == 341, "winning local cover survives restart");
        check(lib::cover("vcs") && lib::cover("vcs")->width == 341, "downloaded PNG survives restart without a fetch");
        check(!lib::cover("bully") && !lib::coverBusy(), "malformed response was not cached");
    }
    else if (mode == "reload")
    {
        const auto *saved = lib::cover("sa");
        check(saved && saved->width == 2 && saved->height == 3 && saved->rgb.size() == 18, "JPEG survives restart");
        check(!lib::cover("bully"), "cleared cover stays absent");
        check(lib::cover("lcs") && lib::cover("lcs")->width == 341, "bulk LCS cover survives restart");
        check(lib::cover("vcs") && lib::cover("vcs")->width == 2, "bulk VCS cover survives restart");
    }
    else
    {
        check(!lib::cover("sa") && !lib::cover("../sa"), "missing and invalid IDs");
        check(!lib::setCover("../sa", files / "cover.png") && !lib::clearCover("../sa"), "reject unsafe IDs");
        check(!lib::setCover("con", files / "cover.png") && !lib::clearCover("com1"), "reject device names");
        check(lib::setCover("sa", files / "cover.png"), "import PNG");
        const auto *png = lib::cover("sa");
        check(png && png->width == 341 && png->height == 512 && png->rgb.size() == size_t(341 * 512 * 3), "bounded PNG resize");
        const uint64_t key = png ? png->key : 0;
        check((key >> 60) == 5, "cover keys separate from badges and release notes");
        check(!lib::setCover("sa", files), "reject non-regular source");
        check(!lib::setCover("sa", files / "broken.png") && lib::cover("sa") && lib::cover("sa")->key == key, "bad image preserves cover");
        check(!lib::setCover("sa", files / "oversized.png") && lib::cover("sa")->key == key, "oversize preserves cover");
        check(!lib::setCover("sa", files / "huge-dim.png") && lib::cover("sa")->key == key, "pixel budget preserves cover");
        check(!lib::setCover("sa", files / "animated.gif"), "GIF is not cover art");
        check(lib::setCover("sa", files / "cover.jpg"), "import JPEG");
        const auto *jpeg = lib::cover("sa");
        check(jpeg && jpeg->width == 2 && jpeg->height == 3 && jpeg->key != key, "new image has unique renderer key");
        check(lib::setCover("bully", files / "cover.png") && lib::clearCover("bully") && !lib::cover("bully"), "independent clear");
        const uint64_t jpegKey = jpeg ? jpeg->key : 0;
        const auto folder = files / "bulk";
        fs::create_directories(folder / "subfolder");
        fs::copy_file(files / "cover.png", folder / "SLUS-20946.png");
        fs::copy_file(files / "broken.png", folder / "SLUS-21269.png");
        fs::copy_file(files / "cover.jpg", folder / "BuLlY.JPEG");
        fs::copy_file(files / "cover.png", folder / "my-slus-21423.png");
        fs::copy_file(files / "cover.png", folder / "lcs.png.bak");
        fs::copy_file(files / "cover.png", folder / "subfolder" / "SLUS-21590.png");
        fs::create_directory(folder / "vcs.png");
        std::error_code linkError;
        const auto linkedPng = folder / "SLUS-21423.png";
        fs::create_symlink(files / "cover.png", linkedPng, linkError);
        const auto linkedFolder = files / "linked-bulk";
        std::error_code folderLinkError;
        fs::create_directory_symlink(folder, linkedFolder, folderLinkError);
        if (!folderLinkError)
            check(lib::importCovers(linkedFolder / ".") == 0, "bulk skips a selected folder symlink");
        check(lib::importCovers(folder) == 1, "bulk imports exact title-name JPEG after invalid serial PNG");
        check(lib::cover("sa") && lib::cover("sa")->key == jpegKey, "bulk preserves existing cover");
        check(!lib::cover("lcs") && !lib::cover("vcs"), "bulk skips symlink, subfolder, directories and inexact names");

        if (!linkError)
            fs::remove(linkedPng);
        fs::copy_file(files / "cover.png", folder / "slus-21423.PNG");
        fs::copy_file(files / "cover.jpg", folder / "SLUS-21590.jpg");
        fs::copy_file(files / "cover.png", folder / "vcs.jpeg");
        check(lib::importCovers(folder) == 2, "bulk imports both Stories serials");
        check(lib::cover("lcs") && lib::cover("lcs")->width == 341 &&
              lib::cover("vcs") && lib::cover("vcs")->width == 2, "serial takes precedence over title ID");
        check(lib::importCovers(folder) == 0, "repeated bulk import skips all existing covers");

        check(lib::clearCover("sa") && lib::clearCover("bully"), "clear covers for serial-only bulk test");
        fs::remove(folder / "BuLlY.JPEG");
        fs::copy_file(files / "cover.png", folder / "SLUS-21269.png", fs::copy_options::overwrite_existing);
        check(lib::importCovers(folder) == 2 && lib::cover("sa") && lib::cover("sa")->width == 341 &&
              lib::cover("bully") && lib::cover("bully")->width == 341, "bulk recognizes the SA and Bully serials");
        check(lib::setCover("sa", files / "cover.jpg") && lib::clearCover("bully"), "restore reload fixture state");

    }
    std::cout << "local covers: " << failures << " failures\n";
    return failures ? 1 : 0;
}
