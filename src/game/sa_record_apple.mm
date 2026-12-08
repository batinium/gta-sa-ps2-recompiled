// [sa] Gameplay recording on macOS (sa_record_encoder.h): AVAssetWriter with the system's H.264 (VideoToolbox, on the
// media engine where there is one) and AAC encoders. Objective-C++ with ARC.
//
// The file is an MP4 written in movie fragments (movieFragmentInterval 2 s): if the game ends without finishing it (a
// crash, a kill), what was written up to the last fragment still opens and plays.
#include "game/sa_record_encoder.h"

#import <AVFoundation/AVFoundation.h>
#import <Accelerate/Accelerate.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

namespace gtasa::record
{
    namespace
    {
        std::string describe(NSError *e)
        {
            if (!e)
                return "unknown error";
            return std::string([[e localizedDescription] UTF8String] ?: "error") + " (" + std::to_string([e code]) + ")";
        }

        class AppleEncoder final : public Encoder
        {
        public:
            const char *name() const override { return "AVFoundation (H.264 / AAC)"; }

            bool start(const EncoderConfig &config, std::string &error) override
            {
                @autoreleasepool
                {
                    m_fps = config.fps;
                    NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:config.path.c_str()]];
                    NSError *e = nil;
                    m_writer = [[AVAssetWriter alloc] initWithURL:url fileType:AVFileTypeMPEG4 error:&e];
                    if (!m_writer)
                    {
                        error = "cannot write the file: " + describe(e);
                        return false;
                    }
                    m_writer.movieFragmentInterval = CMTimeMakeWithSeconds(2.0, 600);
                    m_writer.shouldOptimizeForNetworkUse = NO;

                    NSDictionary *compression = @{
                        AVVideoAverageBitRateKey : @(config.videoKbps * 1000),
                        AVVideoExpectedSourceFrameRateKey : @(config.fps),
                        AVVideoMaxKeyFrameIntervalKey : @(config.fps * 2),
                        AVVideoProfileLevelKey : AVVideoProfileLevelH264HighAutoLevel,
                        AVVideoAllowFrameReorderingKey : @NO,
                    };
                    NSDictionary *video = @{
                        AVVideoCodecKey : AVVideoCodecTypeH264,
                        AVVideoWidthKey : @(config.width),
                        AVVideoHeightKey : @(config.height),
                        AVVideoCompressionPropertiesKey : compression,
                    };
                    m_video = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:video];
                    m_video.expectsMediaDataInRealTime = YES;
                    NSDictionary *pixels = @{
                        (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
                        (id)kCVPixelBufferWidthKey : @(config.width),
                        (id)kCVPixelBufferHeightKey : @(config.height),
                    };
                    m_adaptor = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:m_video
                                                                                                 sourcePixelBufferAttributes:pixels];
                    if (![m_writer canAddInput:m_video])
                    {
                        error = "the H.264 encoder refused the video settings";
                        return false;
                    }
                    [m_writer addInput:m_video];

                    AudioChannelLayout layout{};
                    layout.mChannelLayoutTag = kAudioChannelLayoutTag_Stereo;
                    NSDictionary *audio = @{
                        AVFormatIDKey : @(kAudioFormatMPEG4AAC),
                        AVSampleRateKey : @(kAudioRate),
                        AVNumberOfChannelsKey : @2,
                        AVEncoderBitRateKey : @(config.audioKbps * 1000),
                        AVChannelLayoutKey : [NSData dataWithBytes:&layout length:sizeof(layout)],
                    };
                    m_audio = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:audio];
                    m_audio.expectsMediaDataInRealTime = YES;
                    if ([m_writer canAddInput:m_audio])
                        [m_writer addInput:m_audio];
                    else
                        m_audio = nil;

                    AudioStreamBasicDescription asbd{};
                    asbd.mSampleRate = kAudioRate;
                    asbd.mFormatID = kAudioFormatLinearPCM;
                    asbd.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
                    asbd.mBytesPerPacket = 4;
                    asbd.mFramesPerPacket = 1;
                    asbd.mBytesPerFrame = 4;
                    asbd.mChannelsPerFrame = 2;
                    asbd.mBitsPerChannel = 16;
                    if (CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &asbd, sizeof(layout), &layout, 0, nullptr, nullptr,
                                                       &m_pcmFormat) != noErr)
                        m_audio = nil;

                    if (![m_writer startWriting])
                    {
                        error = "cannot start writing: " + describe(m_writer.error);
                        return false;
                    }
                    [m_writer startSessionAtSourceTime:kCMTimeZero];
                    return true;
                }
            }

            bool video(const uint8_t *rgba, uint32_t rowPitch, int64_t frame) override
            {
                @autoreleasepool
                {
                    if (m_writer.status != AVAssetWriterStatusWriting || !m_video.readyForMoreMediaData || frame <= m_lastFrame)
                        return false;
                    CVPixelBufferPoolRef pool = m_adaptor.pixelBufferPool;
                    CVPixelBufferRef pb = nullptr;
                    if (!pool || CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &pb) != kCVReturnSuccess || !pb)
                        return false;
                    CVPixelBufferLockBaseAddress(pb, 0);
                    vImage_Buffer src{const_cast<uint8_t *>(rgba), CVPixelBufferGetHeight(pb), CVPixelBufferGetWidth(pb), rowPitch};
                    vImage_Buffer dst{CVPixelBufferGetBaseAddress(pb), CVPixelBufferGetHeight(pb), CVPixelBufferGetWidth(pb),
                                      CVPixelBufferGetBytesPerRow(pb)};
                    const uint8_t toBgra[4] = {2, 1, 0, 3};
                    vImagePermuteChannels_ARGB8888(&src, &dst, toBgra, kvImageNoFlags);
                    CVPixelBufferUnlockBaseAddress(pb, 0);
                    const BOOL ok = [m_adaptor appendPixelBuffer:pb withPresentationTime:CMTimeMake(frame, m_fps)];
                    CVPixelBufferRelease(pb);
                    if (ok)
                        m_lastFrame = frame;
                    return ok;
                }
            }

            void audio(const int16_t *stereo, uint32_t frames, int64_t at) override
            {
                @autoreleasepool
                {
                    if (!m_audio || !frames || m_writer.status != AVAssetWriterStatusWriting)
                        return;
                    // real-time input: it is ready again within a few ms; a block that still finds it busy is dropped
                    for (int i = 0; i < 50 && !m_audio.readyForMoreMediaData; ++i)
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    if (!m_audio.readyForMoreMediaData)
                        return;
                    const size_t bytes = static_cast<size_t>(frames) * 4u;
                    CMBlockBufferRef block = nullptr;
                    if (CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, bytes, kCFAllocatorDefault, nullptr, 0, bytes,
                                                           kCMBlockBufferAssureMemoryNowFlag, &block) != noErr)
                        return;
                    CMBlockBufferReplaceDataBytes(stereo, block, 0, bytes);
                    CMSampleBufferRef sample = nullptr;
                    if (CMAudioSampleBufferCreateReadyWithPacketDescriptions(kCFAllocatorDefault, block, m_pcmFormat, frames,
                                                                             CMTimeMake(at, kAudioRate), nullptr, &sample) == noErr)
                    {
                        [m_audio appendSampleBuffer:sample];
                        CFRelease(sample);
                    }
                    CFRelease(block);
                }
            }

            bool finish(int64_t endFrame, std::string &error) override
            {
                @autoreleasepool
                {
                    if (!m_writer)
                        return false;
                    if (m_writer.status != AVAssetWriterStatusWriting)
                    {
                        error = "the writer stopped: " + describe(m_writer.error);
                        return false;
                    }
                    [m_video markAsFinished];
                    if (m_audio)
                        [m_audio markAsFinished];
                    if (endFrame > 0) // the sound that runs past the last picture is cut (an edit of the file, no re-encode)
                        [m_writer endSessionAtSourceTime:CMTimeMake(endFrame, m_fps)];
                    dispatch_semaphore_t done = dispatch_semaphore_create(0);
                    [m_writer finishWritingWithCompletionHandler:^{
                      dispatch_semaphore_signal(done);
                    }];
                    if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) != 0)
                    {
                        error = "finishing the file took more than 10 s";
                        return false;
                    }
                    if (m_writer.status != AVAssetWriterStatusCompleted)
                    {
                        error = "finishing the file failed: " + describe(m_writer.error);
                        return false;
                    }
                    return true;
                }
            }

            ~AppleEncoder() override
            {
                if (m_writer && m_writer.status == AVAssetWriterStatusWriting)
                    [m_writer cancelWriting];
                if (m_pcmFormat)
                    CFRelease(m_pcmFormat);
            }

        private:
            AVAssetWriter *m_writer = nil;
            AVAssetWriterInput *m_video = nil, *m_audio = nil;
            AVAssetWriterInputPixelBufferAdaptor *m_adaptor = nil;
            CMAudioFormatDescriptionRef m_pcmFormat = nullptr;
            int m_fps = 30;
            int64_t m_lastFrame = -1;
        };
    }

    std::unique_ptr<Encoder> makeSystemEncoder() { return std::make_unique<AppleEncoder>(); }
}
