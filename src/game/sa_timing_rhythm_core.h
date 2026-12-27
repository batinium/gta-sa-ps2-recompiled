// [sa] The maths of the rhythm games' frame rate fixes (sa_timing_rhythm.cpp, sa_timing_scripts.cpp), free of the runtime: tests/engine_tick
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gtasa::timing::rhythm
{
    constexpr float kRefMs = 1000.0f / 30.0f; // the PS2's frame

    // What the scripts judge is the time to a beat as the sound driver told it in the frame before (one frame old), for a button that was
    // pressed half a frame ago on average: the middle of the window lies half a frame off, a constant at 30 fps. This is what is missing of
    // it in a frame of `r` PS2 frames, in whole milliseconds (the unit of the game's own beat times).
    inline int32_t beatShiftMs(float r) { return r > 0.0f && r < 1.0f ? static_cast<int32_t>(std::lround((1.0f - r) * 0.5f * kRefMs)) : 0; }

    // The beat times of the game: 20 pairs of time in ms and button, 0 0 = no such beat. A time of 0 means "none" to the script command
    // that reads the next beat, so a shifted one never becomes 0.
    inline int32_t shiftedBeat(int32_t ms, int32_t button, int32_t shift)
    {
        if (shift == 0 || button == 0)
            return ms;
        return ms + shift != 0 ? ms + shift : 1;
    }

    // Optional lowrider assistance. Ease the time seen by the contest script near a beat,
    // leaving distant beats, their sign and the game's zero sentinel unchanged.
    inline int32_t forgivingHopMs(int32_t ms)
    {
        if (ms < -200 || ms > 200 || ms == 0)
            return ms;
        const int32_t distance = ms < 0 ? -ms : ms;
        const int32_t ease = std::min({distance / 5, 20, 200 - distance});
        return ms < 0 ? ms + ease : ms - ease;
    }

    // A wider window can change the score band only when it crosses a native threshold.
    inline bool widenedHopBand(int32_t before, int32_t after)
    {
        if (before < -200 || before > 200)
            return false;
        const int32_t a = before < 0 ? -before : before, b = after < 0 ? -after : after;
        for (int32_t threshold : {35, 50, 100})
            if (a >= threshold && b < threshold)
                return true;
        return false;
    }

    // The sound driver counts the song in blocks of 299 ms. When the chip has begun the next block and the driver has not counted it yet, the
    // answer of that one frame is a block back: every beat 299 ms further away. At 30 fps one block in 40 or so has such a frame,
    // at 200 fps nearly every one, and a hit judged in it is "too early", a miss. The place in the song before it and the time since
    // tell such an answer; a song that really jumped, began or stood still stays as it is.
    struct SteadyBeats
    {
        static constexpr int kPairs = 20, kNext = 10; // beats next - 10 .. next + 9
        static constexpr int32_t kBlockMs = 299;
        static constexpr int64_t kLongestNs = 100000000; // the gap is a few ms long: after that an answer is believed
        int32_t ms[kPairs]{}, button[kPairs]{}, next = 0;
        int64_t ns = -kLongestNs * 2;
        // raw: the pairs, index: the number of the beat at kNext, now: when the driver was asked; true: put right
        bool mend(int32_t (&raw)[kPairs * 2], int32_t &index, int64_t now)
        {
            if (now - ns <= kLongestNs)
                for (int i = 0; i < kPairs; ++i)
                {
                    const int j = i + index - next; // the same beat in the last good answer
                    if (j < 0 || j >= kPairs || !raw[i * 2 + 1] || raw[i * 2 + 1] != button[j])
                        continue;
                    const int32_t back = raw[i * 2] - ms[j] + static_cast<int32_t>((now - ns) / 1000000);
                    if (back < kBlockMs - 60 || back > kBlockMs + 60)
                        break;
                    for (int k = 0; k < kPairs; ++k)
                        if (raw[k * 2 + 1])
                            raw[k * 2] = raw[k * 2] == kBlockMs ? 1 : raw[k * 2] - kBlockMs; // 0 is "no beat"
                    while (raw[kNext * 2 + 1] && raw[kNext * 2] < 0) // a beat that has gone by since
                    {
                        for (int k = 0; k + 2 < kPairs * 2; ++k)
                            raw[k] = raw[k + 2];
                        raw[kPairs * 2 - 2] = raw[kPairs * 2 - 1] = 0;
                        ++index;
                    }
                    return true;
                }
            for (int i = 0; i < kPairs; ++i)
                ms[i] = raw[i * 2], button[i] = raw[i * 2 + 1];
            next = index;
            ns = now;
            return false;
        }
    };

    // The hit flash of the arrows (script BDISPLY): after a hit its brightness goes down by peak / (ms of this frame) * 4 in every frame
    // (whole numbers), so at 120 fps it is gone in 25 ms instead of 300. At `r` < 1: the 30 fps step, by the frame's part of it.
    struct FlashFade
    {
        float carry = 0.0f;
        int32_t step(int32_t peak, float r)
        {
            carry += static_cast<float>(peak / 33 * 4) * r;
            const int32_t whole = static_cast<int32_t>(carry);
            carry -= static_cast<float>(whole);
            return whole;
        }
    };

    // The hydraulics' counter of a car goes one up or down per frame (60 frames without the stick: the car sinks back). Outside the 30 fps
    // frames such a step is taken back. Going from 1 to 0 also plays the hiss: `before` hands the game a 2 in those frames.
    struct HeldCounter
    {
        static uint32_t before(uint32_t count, bool due) { return !due && count == 1u ? 2u : count; }
        static uint32_t after(uint32_t count, uint32_t given, uint32_t now, bool due)
        {
            const int32_t d = static_cast<int32_t>(now) - static_cast<int32_t>(given);
            return !due && d >= -1 && d <= 1 ? count : now;
        }
    };

    // The picture of a dance step (1 Cross, 2 Square, 3 Triangle, 4 Circle) as the arrow to where that button is on the pad; anything else as is
    inline int arrowOfButton(int button)
    {
        constexpr int kArrow[5] = {0, 14, 9, 13, 10};
        return button >= 1 && button <= 4 ? kArrow[button] : button;
    }

    // The right stick as the hopping contest reads it: 0 in the middle, 9 left, 10 right, 11 up right, 12 down left, 13 up, 14 down,
    // 15 up left, 16 down right (the angles are the script's: 15 degrees around up and down, 30 around left and right)
    inline int direction(int x, int y)
    {
        const float fx = static_cast<float>(x), fy = static_cast<float>(y);
        if (!(std::sqrt(fx * fx + fy * fy) > 64.0f))
            return 0;
        const float a = std::atan2(std::fabs(fx), -fy) * 57.29578f; // from straight up
        if (a < 15.0f)
            return 13;
        if (a < 75.0f)
            return x > 0 ? 11 : 15;
        if (a < 105.0f)
            return x > 0 ? 10 : 9;
        if (a < 165.0f)
            return x > 0 ? 16 : 12;
        return 14;
    }
    // `dir` is one of the two halves of the diagonal `wanted`
    inline bool halfOf(int dir, int wanted)
    {
        switch (wanted)
        {
        case 11: return dir == 13 || dir == 10;
        case 12: return dir == 14 || dir == 9;
        case 15: return dir == 13 || dir == 9;
        case 16: return dir == 14 || dir == 10;
        default: return false;
        }
    }
    // A diagonal made with two keys passes through one half of it for some milliseconds. The script judges the first direction it sees,
    // once a beat: at 30 fps a frame seldom falls into that gap, at 120 nearly always. Such a half counts as nothing until it is a PS2 frame old.
    struct HalfPress
    {
        float heldMs = 0.0f;
        bool hides(int dir, int wanted, float frameMs)
        {
            if (!halfOf(dir, wanted))
            {
                heldMs = 0.0f;
                return false;
            }
            const bool hide = heldMs < kRefMs - 0.5f;
            heldMs += frameMs;
            return hide;
        }
    };
    // The mouse or a finger as the stick of a hop: a flick pushes the stick its way, by the distance and not by the speed, so it is the same
    // at every poll rate. It goes back to the middle after a short rest; the way back of the hand, without a rest, is no push.
    struct Flick
    {
        static constexpr int64_t kRestNs = 90000000;
        float x = 0.0f, y = 0.0f;
        int64_t movedNs = 0;
        bool back = false;
        // dx, dy: counts since the last poll, down positive as the stick; full: counts from the middle to the edge
        void move(float dx, float dy, float full, int64_t nowNs)
        {
            const bool moved = dx != 0.0f || dy != 0.0f;
            if (nowNs - movedNs > kRestNs)
                x = y = 0.0f, back = false;
            if (!moved)
                return;
            movedNs = nowNs;
            if (back)
                return;
            const float length = std::sqrt(x * x + y * y);
            if (length > 0.25f && dx * x + dy * y < 0.0f)
            {
                x = y = 0.0f, back = true;
                return;
            }
            x += dx / full, y += dy / full;
            if (const float l = std::sqrt(x * x + y * y); l > 1.0f)
                x /= l, y /= l;
        }
    };
}
