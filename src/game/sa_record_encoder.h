// [sa] Gameplay recording (sa_record.h): the encoders behind it. One per file; every call from the recording's worker
// thread. Video frames are RGBA8 rows top-down at the size given to start(); frame n is shown at n / fps s. Audio is
// 48 kHz interleaved 16-bit stereo; `at` is the first frame's place on the same timeline in samples (n / 48000 s).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace gtasa::record
{
    struct EncoderConfig
    {
        std::string path; // the .mp4 to write
        int width = 0, height = 0, fps = 30;
        int videoKbps = 12000;
        int audioKbps = 160;
        std::string ffmpeg; // the ffmpeg program (FfmpegEncoder)
    };

    class Encoder
    {
    public:
        virtual ~Encoder() = default;
        virtual const char *name() const = 0;
        virtual bool start(const EncoderConfig &config, std::string &error) = 0;
        // false: this frame was not taken (the encoder is behind); the caller counts it as dropped
        virtual bool video(const uint8_t *rgba, uint32_t rowPitch, int64_t frame) = 0;
        virtual void audio(const int16_t *stereo, uint32_t frames, int64_t at) = 0;
        // closes the file (a playable MP4 afterwards), both tracks cut at video frame `endFrame` (the sound may run a
        // little past the last picture); false and `error` when it could not
        virtual bool finish(int64_t endFrame, std::string &error) = 0;
    };

    constexpr int kAudioRate = 48000;

    // macOS: AVFoundation's AVAssetWriter (VideoToolbox H.264, AudioToolbox AAC), written in fragments every 2 s so a
    // file cut short by a crash still plays. Null elsewhere.
    std::unique_ptr<Encoder> makeSystemEncoder();
    // Any desktop: raw frames piped to an ffmpeg program (libx264, fragmented MP4) and the sound kept in a WAV beside
    // it, both muxed into the .mp4 (AAC) at the end.
    std::unique_ptr<Encoder> makeFfmpegEncoder();
    // The ffmpeg program to use: SA_RECORD_FFMPEG, else `ffmpeg` on the PATH (and Homebrew's folders on macOS); "" if
    // none.
    std::string findFfmpeg();
}
