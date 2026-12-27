// [sa] Gameplay recording through an ffmpeg program (record_encoder.h): the fallback where the system has no encoder
// we use (Windows, Linux), or on macOS when Recording > Encoder says so. The game ships no ffmpeg; one installed by
// the player (on the PATH, or SA_RECORD_FFMPEG=<program>) is used.
//
// Video: raw RGBA frames into ffmpeg's stdin at a constant rate (a frame the game did not deliver repeats the last one),
// encoded with libx264 into <name>.video.mp4 (fragmented, so it plays even if the game dies). Sound: <name>.audio.wav
// (its header kept valid every 2 s). At the end both are muxed into <name>.mp4 (video copied, sound to AAC) and the two
// parts are deleted; if that fails they stay for the player, with ffmpeg's own words in <name>.ffmpeg.txt.
// ffmpeg is started directly (util/spawn.h), never through a shell: cmd.exe took the quotes off `"...ffmpeg.exe" ...
// "...video.mp4"` and found no program, so every recording on Windows ended as a sound file alone.
#include "core/capture/record_encoder.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/file_io.h" // sa_util::readTail
#include "util/spawn.h" // sa_spawn::Fed
#include "util/str.h" // sa_util::trim
#include "util/u8path.h" // sa_util::u8

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace core::record
{
    namespace
    {
        using sa_util::u8; // path as UTF-8 text (util/u8path.h)

        FILE *createFile(const std::string &utf8)
        {
#if defined(_WIN32)
            return _wfopen(fs::u8path(utf8).c_str(), L"wb");
#else
            return std::fopen(utf8.c_str(), "wb");
#endif
        }

        void writeWavHeader(FILE *f, uint64_t frames)
        {
            const uint32_t dataBytes = static_cast<uint32_t>(std::min<uint64_t>(frames * 4u, 0xFFFFFFF0u));
            const uint32_t riff = 36u + dataBytes, fmtSize = 16, rate = kAudioRate, byteRate = kAudioRate * 4u;
            const uint16_t format = 1, channels = 2, align = 4, bits = 16;
            std::fseek(f, 0, SEEK_SET);
            std::fwrite("RIFF", 1, 4, f);
            std::fwrite(&riff, 4, 1, f);
            std::fwrite("WAVEfmt ", 1, 8, f);
            std::fwrite(&fmtSize, 4, 1, f);
            std::fwrite(&format, 2, 1, f);
            std::fwrite(&channels, 2, 1, f);
            std::fwrite(&rate, 4, 1, f);
            std::fwrite(&byteRate, 4, 1, f);
            std::fwrite(&align, 2, 1, f);
            std::fwrite(&bits, 2, 1, f);
            std::fwrite("data", 1, 4, f);
            std::fwrite(&dataBytes, 4, 1, f);
            std::fseek(f, 0, SEEK_END);
        }

        class FfmpegEncoder final : public Encoder
        {
        public:
            const char *name() const override { return "ffmpeg (libx264 / AAC)"; }

            bool start(const EncoderConfig &config, std::string &error) override
            {
                m_config = config;
                if (config.ffmpeg.empty())
                {
                    error = "no ffmpeg program found (install ffmpeg, or set SA_RECORD_FFMPEG)";
                    return false;
                }
                const fs::path out = fs::u8path(config.path);
                m_videoPath = u8(out.parent_path() / (u8(out.stem()) + ".video.mp4"));
                m_audioPath = u8(out.parent_path() / (u8(out.stem()) + ".audio.wav"));
                m_logPath = u8(out.parent_path() / (u8(out.stem()) + ".ffmpeg.txt"));
                m_wav = createFile(m_audioPath);
                if (!m_wav)
                {
                    error = "cannot write " + m_audioPath;
                    return false;
                }
                writeWavHeader(m_wav, 0);
                using std::to_string;
                if (!m_ffmpeg.start({config.ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgba", "-s",
                                     to_string(config.width) + "x" + to_string(config.height), "-r", to_string(config.fps), "-i", "-",
                                     "-c:v", "libx264", "-preset", "veryfast", "-tune", "zerolatency", "-b:v", to_string(config.videoKbps) + "k",
                                     "-maxrate", to_string(config.videoKbps * 3 / 2) + "k", "-bufsize", to_string(config.videoKbps * 2) + "k",
                                     "-g", to_string(config.fps * 2), "-pix_fmt", "yuv420p", "-movflags",
                                     "+frag_keyframe+empty_moov+default_base_moof", "-f", "mp4", m_videoPath},
                                    m_logPath))
                {
                    error = "cannot start " + config.ffmpeg;
                    std::fclose(m_wav); // no sound file without a picture
                    m_wav = nullptr;
                    remove(m_audioPath);
                    remove(m_logPath);
                    return false;
                }
                m_running = true;
                m_last.resize(static_cast<size_t>(config.width) * config.height * 4u);
                return true;
            }

            bool video(const uint8_t *rgba, uint32_t rowPitch, int64_t frame) override
            {
                if (!m_running || m_broken || frame <= m_lastFrame)
                    return false;
                const size_t row = static_cast<size_t>(m_config.width) * 4u;
                // frames the game did not deliver: the last one again (constant rate), at most 10 s of them
                // (as much as the sound's silence: a window held by its title bar stops the pictures on Windows)
                const int64_t gap = std::min<int64_t>(frame - m_lastFrame - 1, m_config.fps * 10);
                for (int64_t i = 0; i < gap && m_lastFrame >= 0; ++i)
                    put(m_last.data(), m_last.size());
                for (int y = 0; y < m_config.height; ++y)
                    std::memcpy(m_last.data() + y * row, rgba + static_cast<size_t>(y) * rowPitch, row);
                put(m_last.data(), m_last.size());
                m_lastFrame = frame;
                return !m_broken;
            }

            bool broken() const override { return m_broken; }

            void audio(const int16_t *stereo, uint32_t frames, int64_t at) override
            {
                if (!m_wav)
                    return;
                // the WAV has no timestamps: silence for a gap, an overlap cut
                if (at > m_audioFrames)
                {
                    const std::vector<int16_t> zero(static_cast<size_t>(std::min<int64_t>(at - m_audioFrames, kAudioRate * 10)) * 2u);
                    std::fwrite(zero.data(), 4, zero.size() / 2u, m_wav);
                    m_audioFrames += static_cast<int64_t>(zero.size() / 2u);
                }
                int64_t skip = std::max<int64_t>(0, m_audioFrames - at);
                if (skip >= frames)
                    return;
                std::fwrite(stereo + skip * 2, 4, frames - static_cast<size_t>(skip), m_wav);
                m_audioFrames += frames - skip;
                if (m_audioFrames - m_headerAt >= kAudioRate * 2)
                {
                    writeWavHeader(m_wav, static_cast<uint64_t>(m_audioFrames));
                    std::fflush(m_wav);
                    m_headerAt = m_audioFrames;
                }
            }

            bool finish(int64_t endFrame, std::string &error) override
            {
                (void)endFrame; // the video holds every frame up to the last; -shortest below cuts the sound there
                if (m_wav)
                {
                    writeWavHeader(m_wav, static_cast<uint64_t>(m_audioFrames));
                    std::fclose(m_wav);
                    m_wav = nullptr;
                }
                const bool whole = m_ffmpeg.finish() == 0 && !m_broken;
                m_running = false;
                const std::string said = lastWords(); // of the encoding: the joining writes the file anew
                std::error_code ec;
                if (m_lastFrame < 0 || fs::file_size(fs::u8path(m_videoPath), ec) == 0 || ec)
                {
                    remove(m_videoPath);
                    error = "ffmpeg made no video" + said + ". The sound is kept: " + m_audioPath;
                    return false;
                }
                // pictures there are, if not all: what there is becomes the recording
                sa_spawn::Fed join;
                std::vector<std::string> args = {m_config.ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "error", "-y", "-i", m_videoPath};
                if (m_audioFrames > 0) // a film without sound (the second screen's): beside an empty track -shortest leaves no picture
                    args.insert(args.end(), {"-i", m_audioPath, "-map", "0:v", "-map", "1:a", "-c:a", "aac", "-b:a", std::to_string(m_config.audioKbps) + "k", "-shortest"});
                args.insert(args.end(), {"-c:v", "copy", "-movflags", "+faststart", m_config.path});
                const bool joined = join.start(args, m_logPath) && join.finish() == 0 && fs::file_size(fs::u8path(m_config.path), ec) > 0 && !ec;
                if (!joined)
                {
                    remove(m_config.path); // half a file plays nowhere
                    error = "ffmpeg could not put video and sound together" + (whole ? lastWords() : said) + ". Both are kept: " + m_videoPath + ", " + m_audioPath;
                    return false;
                }
                remove(m_videoPath);
                remove(m_logPath);
                if (!whole)
                {
                    error = "ffmpeg stopped early" + said + ". Saved up to there: " + m_config.path + ", the whole sound: " + m_audioPath;
                    return false;
                }
                remove(m_audioPath);
                return true;
            }

            ~FfmpegEncoder() override
            {
                if (m_wav)
                    std::fclose(m_wav);
            }

        private:
            void put(const uint8_t *data, size_t n)
            {
                if (!m_broken && !m_ffmpeg.write(data, n))
                    m_broken = true;
            }
            static void remove(const std::string &path)
            {
                std::error_code ec;
                fs::remove(fs::u8path(path), ec);
            }
            // the end of what ffmpeg wrote, as " (...)"; nothing when it said nothing
            std::string lastWords() const
            {
                std::string t = sa_util::trim(sa_util::readTail(fs::u8path(m_logPath), 300));
                t = t.substr(t.find_last_of("\r\n") + 1); // npos + 1 = 0
                return t.empty() ? t : " (" + t + ")";
            }

            EncoderConfig m_config;
            std::string m_videoPath, m_audioPath, m_logPath;
            sa_spawn::Fed m_ffmpeg;
            FILE *m_wav = nullptr;
            std::vector<uint8_t> m_last;
            int64_t m_lastFrame = -1, m_audioFrames = 0, m_headerAt = 0;
            bool m_running = false, m_broken = false;
        };
    }

    std::unique_ptr<Encoder> makeFfmpegEncoder() { return std::make_unique<FfmpegEncoder>(); }

#if !defined(__APPLE__)
    // dup-ok: one backend per platform (record_apple.mm / record_ffmpeg.cpp): only one is compiled in a build
    std::unique_ptr<Encoder> makeSystemEncoder() { return nullptr; }
#endif

    std::string findFfmpeg()
    {
        if (const char *e = sa_env::nonEmpty("SA_RECORD_FFMPEG"))
            return fs::exists(fs::u8path(e)) ? std::string(e) : std::string();
#if defined(_WIN32)
        const char sep = ';';
        const char *names[] = {"ffmpeg.exe"};
#else
        const char sep = ':';
        const char *names[] = {"ffmpeg"};
#endif
        std::vector<std::string> dirs;
#if defined(_WIN32)
        const wchar_t *path = _wgetenv(L"PATH"); // a folder with any letters in it (the narrow one is not UTF-8)
#else
        const char *path = sa_env::rawValue("PATH");
#endif
        if (path)
        {
            const std::string p = u8(fs::path(path));
            for (size_t i = 0; i <= p.size();)
            {
                const size_t j = std::min(p.find(sep, i), p.size());
                if (j > i)
                    dirs.push_back(p.substr(i, j - i));
                i = j + 1;
            }
        }
#if defined(__APPLE__)
        // a game started from Finder gets a short PATH: Homebrew's folders too
        dirs.push_back("/opt/homebrew/bin");
        dirs.push_back("/usr/local/bin");
#endif
        for (const std::string &d : dirs)
            for (const char *n : names)
            {
                std::error_code ec;
                const fs::path p = fs::u8path(d) / n;
                if (fs::is_regular_file(p, ec))
                    return u8(p);
            }
        return {};
    }
}
