// The pictures in a release's notes: notes_images.h.
#include "notes_images.h"
#include "image_decode.h"

#include "util/env.h"
#include "util/file_io.h"
#include "util/https.h"
#include "util/u8path.h"

#ifdef __ANDROID__
#include "../../src/android/https_android.h"
#endif

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>


namespace launcher::notes_images
{
    namespace
    {
        // GitHub's own hosts: the page, its picture proxy and file hosts, and the store a user attachment is sent on to
        const std::vector<std::string> kHosts = {
            "github.com",
            "user-images.githubusercontent.com",
            "private-user-images.githubusercontent.com",
            "raw.githubusercontent.com",
            "media.githubusercontent.com",
            "objects.githubusercontent.com",
            "camo.githubusercontent.com",
            "github-production-user-asset-6210df.s3.amazonaws.com",
        };
        constexpr size_t kMaxPixels = size_t(40) << 20; // a picture's own size before shrinking (8192 x 5120)
        constexpr int kWorkers = 2;
        constexpr size_t kCacheFiles = 64; // pictures kept on disk; the oldest go first

        struct Shared
        {
            std::mutex lock;
            std::condition_variable wake;
            std::unordered_map<std::string, std::unique_ptr<Picture>> pictures;
            std::deque<std::pair<std::string, Picture *>> queue;
            std::filesystem::path cacheDir;
            bool cacheWritable = false;
            uint64_t nextSerial = 1;
            int workers = 0;
        };

        // never destroyed: the workers may still run when the program ends
        Shared &noteRegistry()
        {
            static Shared *s = new Shared();
            return *s;
        }

        uint64_t fnv1a(const std::string &s)
        {
            uint64_t h = 1469598103934665603ull;
            for (unsigned char c : s)
                h = (h ^ c) * 1099511628211ull;
            return h;
        }

        std::filesystem::path cacheFile(const std::filesystem::path &dir, const std::string &url)
        {
            char name[32];
            std::snprintf(name, sizeof name, "%016llx.img", static_cast<unsigned long long>(fnv1a(url)));
            return dir / name;
        }

        std::string readCached(const std::filesystem::path &p)
        {
            std::string bytes;
            return sa_util::readFile(p, bytes) && bytes.size() <= kMaxBytes ? bytes : std::string();
        }

        void storeBytes(const std::filesystem::path &dir, const std::string &url, const std::string &bytes)
        {
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            const std::filesystem::path file = cacheFile(dir, url);
            const std::filesystem::path part = file.string() + ".part";
            {
                std::ofstream out(part, std::ios::binary | std::ios::trunc);
                if (!out || !out.write(bytes.data(), std::streamsize(bytes.size())))
                {
                    std::filesystem::remove(part, ec);
                    return;
                }
            }
            std::filesystem::rename(part, file, ec);
            // at most kCacheFiles: the oldest go
            std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
            for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
                if (it->path().extension() == ".img")
                    files.emplace_back(it->last_write_time(ec), it->path());
            if (files.size() <= kCacheFiles)
                return;
            std::sort(files.begin(), files.end());
            for (size_t i = 0; i + kCacheFiles < files.size(); ++i)
                std::filesystem::remove(files[i].second, ec);
        }

        std::string fetch(const std::string &url)
        {
            sa_https::Request r;
            r.url = url;
            r.allowHosts = kHosts;
            r.redirectToAllowedHosts = true; // github.com/user-attachments sends the file on to its store
            r.userAgent = "GTASARecompiled-launcher";
            r.accept = "image/png, image/jpeg, image/gif";
            r.timeoutSeconds = 20;
            r.maxBytes = kMaxBytes;
            r.maxRedirects = 3;
            const sa_https::Response answer = sa_https::perform(r);
            return answer.error == sa_https::Error::None && answer.status == 200 ? answer.body : std::string();
        }

        void workerLoop()
        {
            Shared &s = noteRegistry();
            for (;;)
            {
                std::string url;
                Picture *pic = nullptr;
                std::filesystem::path dir;
                bool writable = false;
                {
                    std::unique_lock<std::mutex> lk(s.lock);
                    s.wake.wait(lk, [&] { return !s.queue.empty(); });
                    url = s.queue.front().first;
                    pic = s.queue.front().second;
                    s.queue.pop_front();
                    dir = s.cacheDir;
                    writable = s.cacheWritable;
                }
                std::string bytes = dir.empty() ? std::string() : readCached(cacheFile(dir, url));
                bool fromCache = !bytes.empty();
                if (fromCache && !decodePicture(bytes, *pic))
                    bytes.clear(), fromCache = false; // a broken file: fetch it again
                if (!fromCache)
                {
                    bytes = fetch(url);
                    if (bytes.empty() || !decodePicture(bytes, *pic))
                    {
                        pic->state.store(State::Failed, std::memory_order_release);
                        continue;
                    }
                    if (!dir.empty() && writable)
                        storeBytes(dir, url, bytes);
                }
                pic->state.store(State::Ready, std::memory_order_release);
            }
        }

        // area average of a w x h RGBA picture into dw x dh
        std::vector<uint8_t> shrink(const uint8_t *src, int w, int h, int dw, int dh)
        {
            std::vector<uint8_t> out(size_t(dw) * size_t(dh) * 4);
            const double sx = double(w) / dw, sy = double(h) / dh;
            for (int y = 0; y < dh; ++y)
            {
                const int y0 = int(y * sy), y1 = std::max(y0 + 1, std::min(h, int((y + 1) * sy)));
                for (int x = 0; x < dw; ++x)
                {
                    const int x0 = int(x * sx), x1 = std::max(x0 + 1, std::min(w, int((x + 1) * sx)));
                    uint32_t sum[4] = {0, 0, 0, 0};
                    for (int yy = y0; yy < y1; ++yy)
                    {
                        const uint8_t *p = src + (size_t(yy) * size_t(w) + size_t(x0)) * 4;
                        for (int xx = x0; xx < x1; ++xx, p += 4)
                        {
                            const uint32_t a = p[3];
                            sum[0] += p[0] * a, sum[1] += p[1] * a, sum[2] += p[2] * a, sum[3] += a;
                        }
                    }
                    uint8_t *d = &out[(size_t(y) * size_t(dw) + size_t(x)) * 4];
                    const uint32_t n = uint32_t((y1 - y0) * (x1 - x0));
                    for (int c = 0; c < 3; ++c)
                        d[c] = sum[3] ? uint8_t(sum[c] / sum[3]) : 0;
                    d[3] = uint8_t(sum[3] / n);
                }
            }
            return out;
        }
    }

    bool allowedUrl(const std::string &url)
    {
        sa_https::Request r;
        r.allowHosts = kHosts;
        return url.rfind("https://", 0) == 0 && sa_https::urlPermitted(url, r);
    }

    bool decodePicture(const std::string &bytes, Picture &out)
    {
        if (bytes.empty() || bytes.size() > kMaxBytes)
            return false;
        int w = 0, h = 0;
        uint8_t *px = images::decodePixels(bytes, kMaxPixels, true, w, h);
        if (!px)
            return false;
        int dw = w, dh = h;
        if (dw > kMaxWidth)
            dh = std::max(1, int(int64_t(dh) * kMaxWidth / dw)), dw = kMaxWidth;
        if (dh > kMaxHeight)
            dw = std::max(1, int(int64_t(dw) * kMaxHeight / dh)), dh = kMaxHeight;
        if (dw == w && dh == h)
            out.rgba.assign(px, px + size_t(w) * size_t(h) * 4);
        else
            out.rgba = shrink(px, w, h, dw, dh);
        images::freePixels(px);
        out.w = dw;
        out.h = dh;
        return true;
    }

    void setCacheDir(const std::filesystem::path &dir, bool writable)
    {
        Shared &s = noteRegistry();
        std::lock_guard<std::mutex> lk(s.lock);
        if (const char *test = sa_env::nonEmpty("SA_LAUNCHER_NOTES_CACHE"))
            s.cacheDir = sa_util::pathOf(test);
        else
            s.cacheDir = dir;
        s.cacheWritable = writable;
    }

    const Picture *peek(const std::string &url)
    {
        Shared &s = noteRegistry();
        std::lock_guard<std::mutex> lk(s.lock);
        auto it = s.pictures.find(url);
        return it == s.pictures.end() ? nullptr : it->second.get();
    }

    const Picture &notePicture(const std::string &url)
    {
        Shared &s = noteRegistry();
        std::lock_guard<std::mutex> lk(s.lock);
        auto it = s.pictures.find(url);
        if (it != s.pictures.end())
            return *it->second;
        auto pic = std::make_unique<Picture>();
        pic->serial = s.nextSerial++;
        Picture *p = pic.get();
        s.pictures.emplace(url, std::move(pic));
        if (!allowedUrl(url))
        {
            p->state.store(State::Failed, std::memory_order_release);
            return *p;
        }
#ifdef __ANDROID__
        sa_android_https::installBackends(); // the app's own HTTPS (false: the picture fails as with no network)
#endif
        s.queue.emplace_back(url, p);
        if (s.workers < kWorkers)
        {
            ++s.workers;
            std::thread(workerLoop).detach();
        }
        s.wake.notify_one();
        return *p;
    }
}
