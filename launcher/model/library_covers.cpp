// Cover art on this device. Only bounded JPEG and PNG inputs are accepted.
#include "library_covers.h"
#include "library_preferences.h"
#include "image_decode.h"
#ifdef __ANDROID__
#include "android/https_android.h"
#endif

#include "util/file_io.h"
#include "util/https.h"
#include "util/playtime_lock.h"
#include "util/sa_home.h"
#include "util/str.h"
#include "util/u8path.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <fstream>
#include <future>
#include <map>
#include <memory>

namespace launcher::library
{
    namespace
    {
        namespace fs = std::filesystem;
        constexpr size_t kCoverBytes = 8u << 20;
        constexpr uint64_t kCoverPixels = 16u << 20;
        constexpr int kCoverEdge = 512;

        struct TitleCoverIdentity
        {
            const char *id, *discSerial;
        };
        constexpr TitleCoverIdentity kTitleCoverIdentities[]{
            {"sa", "SLUS-20946"}, {"bully", "SLUS-21269"}, {"lcs", "SLUS-21423"}, {"vcs", "SLUS-21590"},
            {"piglet", "SLUS-20659"}, {"etheria", "SLES-53768"},
        };

        struct FetchedCover
        {
            std::string bytes;
            std::unique_ptr<Cover> decoded;
        };

        using CoverClock = std::chrono::steady_clock;

        struct CoverRetry
        {
            int attempts = 0;
            CoverClock::time_point after{};
        };

        struct CoverStore
        {
            std::map<std::string, std::unique_ptr<Cover>> images;
            uint64_t serial = 0;
            std::string requestedId;
            fs::path requestedPath;
            bool automaticRequest = false;
            std::array<CoverRetry, std::size(kTitleCoverIdentities)> retries{};
            std::atomic<bool> stopRequest{false};
            std::future<FetchedCover> request;
            ~CoverStore() { stopRequest = true; }
        };

        CoverStore &coverStore()
        {
            static CoverStore store;
            return store;
        }

        fs::path coverPath(const std::string &id)
        {
            if (id.empty() || id.size() > 64 || id.front() < 'a' || id.front() > 'z' ||
                !std::all_of(id.begin(), id.end(), [](char c) {
                    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
                }))
                return {};
            // Windows treats these names as devices even with an extension.
            if (id == "con" || id == "prn" || id == "aux" || id == "nul" ||
                (id.size() == 4 && (id.compare(0, 3, "com") == 0 || id.compare(0, 3, "lpt") == 0) &&
                 id[3] >= '1' && id[3] <= '9'))
                return {};
            const auto home = preferencesRoot();
            return !home.empty() ? home / "covers" / (id + ".cover") : fs::path();
        }

        fs::path automaticCoverPreferencePath()
        {
            const auto path = coverPath("sa");
            return path.empty() ? path : path.parent_path() / "automatic-downloads";
        }

        std::string readCoverBytes(const fs::path &path)
        {
            std::error_code ec;
            if (path.empty() || !fs::is_regular_file(path, ec) || fs::file_size(path, ec) > kCoverBytes || ec)
                return {};
            auto in = sa_util::openRead(path);
            if (!in)
                return {};
            std::string bytes;
            char buffer[16384];
            while (in)
            {
                in.read(buffer, sizeof buffer);
                const auto n = static_cast<size_t>(in.gcount());
                if (n > kCoverBytes - bytes.size())
                    return {};
                bytes.append(buffer, n);
            }
            return in.eof() ? bytes : std::string();
        }

        std::unique_ptr<Cover> decodeCover(const std::string &bytes, int edge = kCoverEdge)
        {
            if (bytes.size() > kCoverBytes)
                return {};
            int w = 0, h = 0;
            uint8_t *pixels = images::decodePixels(bytes, kCoverPixels, false, w, h);
            if (!pixels)
                return {};

            auto result = std::make_unique<Cover>();
            const int longest = std::max(w, h);
            result->width = std::max(1, int(uint64_t(w) * std::min(longest, edge) / longest));
            result->height = std::max(1, int(uint64_t(h) * std::min(longest, edge) / longest));
            result->rgb.resize(size_t(result->width) * size_t(result->height) * 3);
            // Average source pixels into each output cell. Composite alpha onto
            // a neutral dark background before passing RGB to the renderer.
            for (int y = 0; y < result->height; ++y)
                for (int x = 0; x < result->width; ++x)
                {
                    const int x0 = x * w / result->width, x1 = (x + 1) * w / result->width;
                    const int y0 = y * h / result->height, y1 = (y + 1) * h / result->height;
                    uint64_t sum[3] = {}, count = 0;
                    for (int sy = y0; sy < y1; ++sy)
                        for (int sx = x0; sx < x1; ++sx)
                        {
                            const uint8_t *p = pixels + (size_t(sy) * size_t(w) + size_t(sx)) * 4;
                            for (int c = 0; c < 3; ++c)
                                sum[c] += (unsigned(p[c]) * p[3] + 24u * (255u - p[3]) + 127u) / 255u;
                            ++count;
                        }
                    const size_t offset = (size_t(y) * size_t(result->width) + size_t(x)) * 3;
                    for (int c = 0; c < 3; ++c)
                        result->rgb[offset + size_t(c)] = uint8_t(sum[c] / count);
                }
            images::freePixels(pixels);
            return result;
        }

        void cacheCover(const std::string &id, std::unique_ptr<Cover> decoded)
        {
            auto &store = coverStore();
            // The shared atlas also contains release notes (3) and achievement badges (4).
            if (decoded)
                decoded->key = (uint64_t(5) << 60) | ++store.serial;
            store.images[id] = std::move(decoded);
        }

        bool coverPathMissing(const fs::path &path)
        {
            std::error_code ec;
            return !path.empty() && fs::symlink_status(path, ec).type() == fs::file_type::not_found;
        }

        bool publishCover(const std::string &id, const fs::path &path, const std::string &bytes,
                          std::unique_ptr<Cover> decoded, bool missingOnly, bool automatic = false)
        {
            if (!decoded)
                return false;
            // Another launcher may save a cover while this one is decoding.
            const sa_util::playtime::MetadataLock lock(path.parent_path());
            if (!lock || (automatic && !automaticCoverDownloads()) ||
                (missingOnly && !coverPathMissing(path)) || !sa_util::writeFileAtomic(path, bytes))
                return false;
            cacheCover(id, std::move(decoded));
            return true;
        }

        bool saveLocalCover(const std::string &id, const fs::path &picked, bool missingOnly)
        {
            const auto path = coverPath(id);
            if (path.empty())
                return false;
            if (missingOnly)
            {
                std::error_code ec;
                if (!fs::is_regular_file(fs::symlink_status(picked, ec)) || ec || !coverPathMissing(path))
                    return false;
            }
            const std::string bytes = readCoverBytes(picked);
            return publishCover(id, path, bytes, decodeCover(bytes), missingOnly);
        }
    }

    const Cover *galleryPhoto(const unsigned char *bytes, size_t size)
    {
        // One decode per embedded image, on first use. Keep it out of the writable cover cache.
        static std::map<const unsigned char *, std::unique_ptr<Cover>> images;
        if (!bytes || !size || size > kCoverBytes)
            return nullptr;
        const auto [it, added] = images.try_emplace(bytes);
        if (added)
        {
            it->second = decodeCover(std::string(reinterpret_cast<const char *>(bytes), size), 800);
            if (it->second)
                it->second->key = (uint64_t(5) << 60) | ++coverStore().serial;
        }
        return it->second.get();
    }

    const Cover *cover(const std::string &id)
    {
        auto &images = coverStore().images;
        auto it = images.find(id);
        if (it == images.end())
        {
            const auto path = coverPath(id);
            if (path.empty())
                return nullptr;
            cacheCover(id, decodeCover(readCoverBytes(path)));
            it = images.find(id);
        }
        return it->second.get();
    }

    bool setCover(const std::string &id, const std::filesystem::path &picked)
    {
        return saveLocalCover(id, picked, false);
    }

    bool clearCover(const std::string &id)
    {
        const auto path = coverPath(id);
        if (path.empty())
            return false;
        const sa_util::playtime::MetadataLock lock(path.parent_path());
        if (!lock)
            return false;
        std::error_code ec;
        std::filesystem::remove(path, ec);
        if (ec)
            return false;
        auto &store = coverStore();
        store.images.erase(id);
        for (size_t i = 0; i < store.retries.size(); ++i)
            if (id == kTitleCoverIdentities[i].id)
                store.retries[i].attempts = 2; // Keep an explicitly removed cover absent for this session.
        if (store.automaticRequest && store.requestedId == id)
            store.stopRequest = true;
        return true;
    }

    int importCovers(const fs::path &folder)
    {
        std::error_code ec;
        fs::path directory = folder.lexically_normal();
        if (directory.filename().empty() && directory != directory.root_path())
            directory = directory.parent_path();
        if (directory.empty() || !fs::is_directory(fs::symlink_status(directory, ec)) || ec)
            return 0;

        struct TitleCover
        {
            std::vector<fs::path> serialFiles, idFiles;
        };
        std::array<TitleCover, std::size(kTitleCoverIdentities)> titles;
        for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
        {
            const fs::path file = it->path();
            const std::string extension = sa_util::lowerAscii(sa_util::u8(file.extension()));
            if (extension != ".png" && extension != ".jpg" && extension != ".jpeg")
                continue;
            std::error_code status;
            if (!fs::is_regular_file(it->symlink_status(status)) || status)
                continue;
            const std::string stem = sa_util::lowerAscii(sa_util::u8(file.stem()));
            for (size_t i = 0; i < titles.size(); ++i)
            {
                const auto &identity = kTitleCoverIdentities[i];
                if (stem == sa_util::lowerAscii(identity.discSerial))
                    titles[i].serialFiles.push_back(file);
                else if (stem == identity.id)
                    titles[i].idFiles.push_back(file);
            }
        }
        if (ec)
            return 0;

        auto importFirst = [](const char *id, std::vector<fs::path> &files) {
            std::sort(files.begin(), files.end());
            return std::any_of(files.begin(), files.end(), [&](const fs::path &file) { return saveLocalCover(id, file, true); });
        };
        int imported = 0;
        for (size_t i = 0; i < titles.size(); ++i)
        {
            const char *id = kTitleCoverIdentities[i].id;
            if (importFirst(id, titles[i].serialFiles) || importFirst(id, titles[i].idFiles))
                ++imported;
        }
        return imported;
    }

    bool requestCover(const std::string &id)
    {
#if defined(SA_IOS)
        (void)id;
        return false;
#else
#ifdef __ANDROID__
        if (!sa_android_https::installBackends())
            return false;
#endif
        auto &store = coverStore();
        if (store.request.valid())
            return false;
        const auto title = std::find_if(std::begin(kTitleCoverIdentities), std::end(kTitleCoverIdentities),
                                        [&](const TitleCoverIdentity &entry) { return id == entry.id; });
        const auto path = coverPath(id);
        if (title == std::end(kTitleCoverIdentities) || !coverPathMissing(path))
            return false;

        sa_https::Request request;
        request.url = std::string("https://raw.githubusercontent.com/xlenore/ps2-covers/main/covers/default/") +
                      title->discSerial + ".jpg";
        request.allowHosts = {"raw.githubusercontent.com"};
        request.accept = "image/png, image/jpeg";
        request.userAgent = "DiscTailor-cover";
        request.maxBytes = kCoverBytes;
        request.maxRedirects = 0;
        request.timeoutSeconds = 8;
        store.automaticRequest = false;
        store.requestedId = id;
        store.requestedPath = path;
        store.stopRequest = false;
        try
        {
            store.request = std::async(std::launch::async, [request, cancel = &store.stopRequest] {
                auto response = sa_https::perform(request, cancel);
                if (response.error != sa_https::Error::None || response.status != 200)
                    return FetchedCover{};
                auto decoded = decodeCover(response.body);
                return FetchedCover{std::move(response.body), std::move(decoded)};
            });
        }
        catch (const std::exception &)
        {
            return false;
        }
        return true;
#endif
    }

    bool automaticCoverDownloads()
    {
        const auto path = automaticCoverPreferencePath();
        // Only a missing preference defaults to on. Keep unreadable or malformed choices off.
        if (coverPathMissing(path))
            return true;
        if (path.empty())
            return false;
        auto in = sa_util::openRead(path);
        return in.get() == '1' && in.get() == std::char_traits<char>::eof();
    }

    bool setAutomaticCoverDownloads(bool enabled)
    {
        const auto path = automaticCoverPreferencePath();
        if (path.empty())
            return false;
        const sa_util::playtime::MetadataLock lock(path.parent_path());
        if (!lock || !sa_util::writeFileAtomic(path, enabled ? "1" : "0"))
            return false;
        auto &store = coverStore();
        if (!enabled && store.automaticRequest)
            store.stopRequest = true;
        return true;
    }

    bool queueAutomaticCovers(bool allow, CoverClock::time_point now)
    {
        auto &store = coverStore();
        if (!allow || !automaticCoverDownloads())
        {
            if (store.automaticRequest)
                store.stopRequest = true;
            return false;
        }
        if (coverBusy())
            return true;
        bool retryPending = false;
        for (size_t i = 0; i < store.retries.size(); ++i)
        {
            auto &retry = store.retries[i];
            if (retry.attempts >= 2)
                continue;
            const char *id = kTitleCoverIdentities[i].id;
            if (!coverPathMissing(coverPath(id)))
                continue;
            if (now < retry.after)
            {
                retryPending = true;
                continue;
            }
            ++retry.attempts;
            retry.after = now + std::chrono::seconds(30);
            if (requestCover(id))
            {
                store.automaticRequest = true;
                return true;
            }
            retryPending = retryPending || retry.attempts < 2;
        }
        return retryPending;
    }

    bool coverBusy() { return coverStore().request.valid(); }

    int pollCover()
    {
        using namespace std::chrono_literals;
        auto &store = coverStore();
        if (!store.request.valid() || store.request.wait_for(0s) != std::future_status::ready)
            return 0;
        const bool automatic = store.automaticRequest;
        store.automaticRequest = false;
        try
        {
            auto result = store.request.get();
            if (automatic && store.stopRequest)
                return 0;
            const bool saved = publishCover(store.requestedId, store.requestedPath, result.bytes, std::move(result.decoded), true, automatic);
            return automatic ? 0 : saved ? 1 : -1;
        }
        catch (const std::exception &)
        {
            return automatic ? 0 : -1;
        }
    }
}
