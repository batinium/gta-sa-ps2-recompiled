// [sa] Gameplay recording through an ffmpeg program (sa_record_encoder.h): the fallback where the system has no encoder
// we use (Windows, Linux), or on macOS when Recording > Encoder says so. The game ships no ffmpeg; one installed by
// the player (on the PATH, or SA_RECORD_FFMPEG=<program>) is used.
//
// Video: raw RGBA frames into ffmpeg's stdin at a constant rate (a frame the game did not deliver repeats the last one),
// encoded with libx264 into <name>.video.mp4 (fragmented, so it plays even if the game dies). Sound: <name>.audio.wav
// (its header kept valid every 2 s). At the end both are muxed into <name>.mp4 (video copied, sound to AAC) and the two
// parts are deleted; if that fails they stay for the player.
#include "game/sa_record_encoder.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/u8path.h" // sa_util::u8

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#if defined(_WIN32)
#define popen _popen
#define pclose _pclose
#else
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace gtasa::record
{
    namespace
    {
        using sa_util::u8; // path as UTF-8 text (util/u8path.h)

        std::string quote(const std::string &s)
        {
#if defined(_WIN32)
            return "\"" + s + "\"";
#else
            std::string q = "'";
            for (char c : s)
                q += c == '\'' ? std::string("'\\''") : std::string(1, c);
            return q + "'";
#endif
        }

        std::string nullDevice()
        {
#if defined(_WIN32)
            return "NUL";
#else
            return "/dev/null";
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
                m_wav = std::fopen(m_audioPath.c_str(), "wb");
                if (!m_wav)
                {
                    error = "cannot write " + m_audioPath;
                    return false;
                }
                writeWavHeader(m_wav, 0);
                const std::string cmd = quote(config.ffmpeg) +
                                        " -hide_banner -loglevel error -y -f rawvideo -pix_fmt rgba -s " +
                                        std::to_string(config.width) + "x" + std::to_string(config.height) + " -r " +
                                        std::to_string(config.fps) + " -i - -c:v libx264 -preset veryfast -tune zerolatency -b:v " +
                                        std::to_string(config.videoKbps) + "k -maxrate " + std::to_string(config.videoKbps * 3 / 2) +
                                        "k -bufsize " + std::to_string(config.videoKbps * 2) + "k -g " + std::to_string(config.fps * 2) +
                                        " -pix_fmt yuv420p -movflags +frag_keyframe+empty_moov+default_base_moof -f mp4 " +
                                        quote(m_videoPath);
#if defined(_WIN32)
                m_pipe = popen(cmd.c_str(), "wb");
#else
                m_pipe = popen(cmd.c_str(), "w");
#endif
                if (!m_pipe)
                {
                    error = "cannot start " + config.ffmpeg;
                    return false;
                }
#if defined(__APPLE__)
                fcntl(fileno(m_pipe), F_SETNOSIGPIPE, 1); // ffmpeg gone: an error from fwrite, not a SIGPIPE for the game
#elif !defined(_WIN32)
                signal(SIGPIPE, SIG_IGN);
#endif
                m_row.resize(static_cast<size_t>(config.width) * 4u);
                m_last.resize(static_cast<size_t>(config.width) * config.height * 4u);
                return true;
            }

            bool video(const uint8_t *rgba, uint32_t rowPitch, int64_t frame) override
            {
                if (!m_pipe || m_broken || frame <= m_lastFrame)
                    return false;
                const size_t row = static_cast<size_t>(m_config.width) * 4u;
                // frames the game did not deliver: the last one again (constant rate), at most 2 s of them
                const int64_t gap = std::min<int64_t>(frame - m_lastFrame - 1, m_config.fps * 2);
                for (int64_t i = 0; i < gap && m_lastFrame >= 0; ++i)
                    put(m_last.data(), m_last.size());
                for (int y = 0; y < m_config.height; ++y)
                    std::memcpy(m_last.data() + y * row, rgba + static_cast<size_t>(y) * rowPitch, row);
                put(m_last.data(), m_last.size());
                m_lastFrame = frame;
                return !m_broken;
            }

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
                const int videoStatus = m_pipe ? pclose(m_pipe) : -1;
                m_pipe = nullptr;
                if (videoStatus != 0 || m_broken)
                {
                    error = "ffmpeg failed while encoding the video (" + m_videoPath + ", " + m_audioPath + " kept)";
                    return false;
                }
                const std::string cmd = quote(m_config.ffmpeg) + " -hide_banner -loglevel error -y -i " + quote(m_videoPath) +
                                        " -i " + quote(m_audioPath) + " -map 0:v -map 1:a -c:v copy -c:a aac -b:a " +
                                        std::to_string(m_config.audioKbps) + "k -shortest -movflags +faststart " + quote(m_config.path) +
                                        " < " + nullDevice();
#if defined(SA_IOS)
                (void)cmd; // [ios] no other programs on iOS (the System encoder records there)
                if (true)
#else
                if (std::system(cmd.c_str()) != 0)
#endif
                {
                    error = "ffmpeg could not put video and sound together (" + m_videoPath + ", " + m_audioPath + " kept)";
                    return false;
                }
                std::error_code ec;
                fs::remove(fs::u8path(m_videoPath), ec);
                fs::remove(fs::u8path(m_audioPath), ec);
                return true;
            }

            ~FfmpegEncoder() override
            {
                if (m_wav)
                    std::fclose(m_wav);
                if (m_pipe)
                    pclose(m_pipe);
            }

        private:
            void put(const uint8_t *data, size_t n)
            {
                if (!m_broken && std::fwrite(data, 1, n, m_pipe) != n)
                    m_broken = true;
            }

            EncoderConfig m_config;
            std::string m_videoPath, m_audioPath;
            FILE *m_pipe = nullptr, *m_wav = nullptr;
            std::vector<uint8_t> m_row, m_last;
            int64_t m_lastFrame = -1, m_audioFrames = 0, m_headerAt = 0;
            bool m_broken = false;
        };
    }

    std::unique_ptr<Encoder> makeFfmpegEncoder() { return std::make_unique<FfmpegEncoder>(); }

#if !defined(__APPLE__)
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
        if (const char *path = sa_env::rawValue("PATH"))
        {
            std::string p = path;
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
