#include "model/media.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "core/text.h"
#include "util/bytes.h" // be32
#include "model/system.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <initializer_list>
#include <map>

namespace fs = std::filesystem;

namespace launcher::media
{
    namespace
    {
        double toEpoch(fs::file_time_type t)
        {
            // file_clock to system_clock without clock_cast (not in every standard library the launcher builds with)
            const auto sys = std::chrono::system_clock::now() + (t - fs::file_time_type::clock::now());
            return std::chrono::duration<double>(sys.time_since_epoch()).count();
        }

        fs::path envPath(const char *name, const fs::path &fallback)
        {
            const char *e = sa_env::nonEmpty(name);
            return e ? pathFrom(e) : fallback;
        }

        bool sameFolder(const fs::path &a, const fs::path &b)
        {
            std::error_code ec;
            return !a.empty() && !b.empty() && a.lexically_normal().generic_string() == b.lexically_normal().generic_string();
        }

        // what a scan read from a file once: the next scans reuse it while the file is the same
        struct Cached
        {
            uint64_t key = 0;
            double seconds = 0;
            std::string summary;
        };
        std::map<std::string, Cached> g_cache;

        using sa_util::be32; // big endian 32 bits (src/util/bytes.h)
        uint64_t be64(const unsigned char *p) { return uint64_t(be32(p)) << 32 | be32(p + 4); }

        // the state.txt line "build: ..." (what version took the capture), or its first useful line
        std::string buildLine(const fs::path &stateTxt)
        {
            std::ifstream in(stateTxt, std::ios::binary);
            std::string line;
            for (int n = 0; n < 12 && std::getline(in, line); ++n)
            {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
                    line.pop_back();
                if (line.rfind("build:", 0) == 0)
                {
                    std::string v = line.substr(6);
                    v.erase(0, v.find_first_not_of(' '));
                    return v;
                }
            }
            return {};
        }

        void addCapture(const fs::path &dir, std::vector<Item> &out)
        {
            Item it;
            it.kind = Kind::Capture;
            it.path = dir;
            it.name = pathText(dir.filename());
            std::error_code ec;
            double newest = toEpoch(fs::last_write_time(dir, ec));
            std::vector<std::string> frames;
            std::vector<std::string> others;
            for (const fs::directory_entry &e : fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec))
            {
                std::error_code e2;
                if (!e.is_regular_file(e2))
                    continue;
                it.bytes += e.file_size(e2);
                newest = std::max(newest, toEpoch(e.last_write_time(e2)));
                const std::string n = pathText(e.path().filename());
                if (core::lowerAscii(n).rfind("frame_", 0) == 0 && core::lowerAscii(n).size() > 4 && core::lowerAscii(n).substr(core::lowerAscii(n).size() - 4) == ".png")
                    frames.push_back(pathText(e.path()));
                else if (e.path().parent_path() == dir)
                    others.push_back(n);
            }
            std::sort(frames.begin(), frames.end());
            std::sort(others.begin(), others.end());
            it.frames = int(frames.size());
            if (!frames.empty())
                it.preview = pathFrom(frames[frames.size() / 2]);
            for (const std::string &o : others)
                it.files += (it.files.empty() ? "" : ", ") + o;
            it.time = newest;
            const fs::path state = dir / "state.txt";
            if (fs::is_regular_file(state, ec))
            {
                const uint64_t key = uint64_t(fs::file_size(state, ec)) ^ uint64_t(toEpoch(fs::last_write_time(state, ec)));
                Cached &c = g_cache[pathText(state)];
                if (c.key != key)
                {
                    c.key = key;
                    c.summary = buildLine(state);
                }
                it.summary = c.summary;
            }
            out.push_back(std::move(it));
        }
    }

    Roots rootsFor(const fs::path &screenshots, const fs::path &recordings, const fs::path &captures, const fs::path &photos)
    {
        return {envPath("SA_SCREENSHOT_DIR", screenshots), envPath("SA_RECORD_DIR", recordings), envPath("SA_BUGSHOT_DIR", captures),
                envPath("SA_PHOTO_DIR", photos)};
    }

    fs::path picture(const Item &item)
    {
        const fs::path &p = item.kind == Kind::Capture ? item.preview : item.path;
        if (item.kind == Kind::Video || p.empty() || core::lowerAscii(pathText(p.extension())) != ".png")
            return {};
        return p;
    }

    double mp4Seconds(const fs::path &file)
    {
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return 0;
        in.seekg(0, std::ios::end);
        const uint64_t size = uint64_t(in.tellg());
        uint64_t pos = 0;
        auto box = [&](uint64_t at, std::string &type, uint64_t &len) {
            unsigned char h[16];
            in.clear();
            in.seekg(std::streamoff(at));
            in.read(reinterpret_cast<char *>(h), 8);
            if (in.gcount() < 8)
                return false;
            len = be32(h);
            type.assign(reinterpret_cast<char *>(h) + 4, 4);
            if (len == 1)
            {
                in.read(reinterpret_cast<char *>(h + 8), 8);
                if (in.gcount() < 8)
                    return false;
                len = be64(h + 8);
            }
            else if (len == 0)
                len = size - at;
            return len >= 8;
        };
        std::string type;
        uint64_t len = 0;
        for (int guard = 0; guard < 64 && pos + 8 <= size && box(pos, type, len); ++guard)
        {
            if (type == "moov")
            {
                // inside it, the movie header: mvhd (version, flags, times, timescale, duration)
                uint64_t inner = pos + 8;
                const uint64_t end = std::min(pos + len, size);
                std::string t2;
                uint64_t l2 = 0;
                while (inner + 8 <= end && box(inner, t2, l2))
                {
                    if (t2 == "mvhd")
                    {
                        unsigned char b[32] = {};
                        in.clear();
                        in.seekg(std::streamoff(inner + 8));
                        in.read(reinterpret_cast<char *>(b), sizeof b);
                        const bool v1 = b[0] == 1;
                        const uint32_t scale = v1 ? be32(b + 20) : be32(b + 12);
                        const uint64_t dur = v1 ? be64(b + 24) : be32(b + 16);
                        return scale ? double(dur) / double(scale) : 0.0;
                    }
                    inner += l2;
                }
                return 0;
            }
            pos += len;
        }
        return 0;
    }

    std::vector<Item> scan(const Roots &roots)
    {
        std::vector<Item> out;
        std::error_code ec;
        auto files = [&](const fs::path &dir, Kind kind, std::initializer_list<const char *> exts) {
            if (dir.empty() || !fs::is_directory(dir, ec))
                return;
            for (const fs::directory_entry &e : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec))
            {
                std::error_code e2;
                if (!e.is_regular_file(e2))
                    continue;
                const std::string ext = core::lowerAscii(pathText(e.path().extension()));
                if (std::none_of(exts.begin(), exts.end(), [&](const char *x) { return ext == x; }))
                    continue;
                Item it;
                it.kind = kind;
                it.path = e.path();
                it.name = pathText(e.path().filename());
                it.bytes = e.file_size(e2);
                it.time = toEpoch(e.last_write_time(e2));
                if (kind == Kind::Video)
                {
                    Cached &c = g_cache[pathText(it.path)];
                    const uint64_t key = it.bytes ^ uint64_t(it.time);
                    if (c.key != key)
                    {
                        c.key = key;
                        c.seconds = mp4Seconds(it.path);
                    }
                    it.seconds = c.seconds;
                }
                out.push_back(std::move(it));
            }
        };
        files(roots.screenshots, Kind::Screenshot, {".png"});
        files(roots.recordings, Kind::Video, {".mp4"});
        if (!sameFolder(roots.photos, roots.screenshots)) // the same folder twice would list every picture twice
            files(roots.photos, Kind::Photo, {".png", ".jpg", ".jpeg"});
        if (!roots.captures.empty() && fs::is_directory(roots.captures, ec))
            for (const fs::directory_entry &e : fs::directory_iterator(roots.captures, fs::directory_options::skip_permission_denied, ec))
            {
                std::error_code e2;
                if (e.is_directory(e2))
                    addCapture(e.path(), out);
            }
        std::stable_sort(out.begin(), out.end(), [](const Item &a, const Item &b) { return a.time > b.time; });
        return out;
    }

    bool deletable(const Roots &roots, const Item &item)
    {
        const fs::path parent = item.path.parent_path();
        if (item.path.empty() || item.path.filename().empty())
            return false;
        switch (item.kind)
        {
        case Kind::Screenshot: return sameFolder(parent, roots.screenshots);
        case Kind::Video: return sameFolder(parent, roots.recordings);
        case Kind::Capture: return sameFolder(parent, roots.captures);
        case Kind::Photo: return sameFolder(parent, roots.photos);
        }
        return false;
    }

    bool remove(const Roots &roots, const Item &item, std::string &error)
    {
        if (!deletable(roots, item))
        {
            error = "Not in one of the capture folders: left alone.";
            return false;
        }
        std::error_code ec;
        if (item.kind == Kind::Capture && !fs::is_symlink(item.path, ec))
            fs::remove_all(item.path, ec);
        else
            fs::remove(item.path, ec);
        if (ec)
        {
            error = ec.message();
            return false;
        }
        return true;
    }

    std::vector<std::string> captureDetails(const Item &item, size_t maxLines)
    {
        std::vector<std::string> lines;
        std::ifstream in(item.path / "state.txt", std::ios::binary);
        std::string line;
        while (lines.size() < maxLines && std::getline(in, line))
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' '))
                line.pop_back();
            if (!line.empty())
                lines.push_back(line);
        }
        return lines;
    }

    std::string timeText(double seconds)
    {
        const std::time_t t = std::time_t(seconds);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &t);
#else
        localtime_r(&t, &local);
#endif
        char b[32];
        std::strftime(b, sizeof b, "%Y-%m-%d %H:%M", &local);
        return b;
    }

    std::string sizeText(uint64_t bytes)
    {
        char b[32];
        if (bytes >= (1ull << 30))
            std::snprintf(b, sizeof b, "%.1f GB", double(bytes) / double(1ull << 30));
        else if (bytes >= (1ull << 20))
            std::snprintf(b, sizeof b, "%.1f MB", double(bytes) / double(1ull << 20));
        else
            std::snprintf(b, sizeof b, "%.0f KB", double(bytes) / 1024.0);
        return b;
    }

    std::string lengthText(double seconds)
    {
        const int s = int(seconds + 0.5);
        char b[16];
        if (s >= 3600)
            std::snprintf(b, sizeof b, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
        else
            std::snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
        return b;
    }
}
