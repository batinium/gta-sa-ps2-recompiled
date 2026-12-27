// The frame rate strip's rules without Dear ImGui (ui/stats_bar.h draws it): what it says, when a value is worth a colour, how large the
// text is and where the strip stands. Host test: tests/stats_bar, tools/stats_bar_check.py.
#pragma once

#include "ui/rect.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ui::statsbar
{
    enum Corner : int // display.fps_counter
    {
        Off = 0,
        TopLeft = 1,
        TopRight = 2,
        BottomLeft = 3,
        BottomRight = 4,
        TopCentre = 5,
    };
    enum Size : int // display.fps_counter_size
    {
        Medium = 0,
        Small = 1,
        Large = 2,
    };

    // What the game knows, over the last half second. A value nobody knows is left out.
    struct Numbers
    {
        double fps = 0.0;                    // the pictures on the screen a second
        double wanted = 0.0;                 // the rate the player asked for; 0: none, the colour stays plain
        double frameMs = 0.0, worstMs = 0.0; // the game's own frames: the average and the longest; 0: not known
        double gpuMs = -1.0;                 // the graphics chip's work on a frame
        int heat = -1;                       // Android's thermal status: 0 none, 1 light, 2 moderate, 3 and more severe
        int battery = -1;                    // percent
        // frame generation: the game's own rate (0: it does not run), whose it is, how many pictures of one
        double realFps = 0.0;
        std::string maker;
        int times = 0;
        bool paused = false;   // held off, the game's own rate is too low
        double screenHz = 0.0; // shown with frame generation: its limits follow it
    };
    // For a game that knows its rate: frameMs from that very number (the real one with frame generation), so that the two agree
    void setTimes(Numbers &n, double longestMs);

    enum class Level
    {
        Plain,
        Low, // amber
        Bad, // red
    };
    struct Piece
    {
        std::string before, value, after; // `before` and `after` are dim
        Level level = Level::Plain;
        int digits = 0;     // the digits before the point there is room for (0: a word), so that the strip does not jump
        bool joined = false; // belongs to the piece before it: a smaller gap
        int battery = -1;   // a battery picture this full stands before the value
    };

    // The pieces, left to right. Room once given to a digit stays for ten seconds, and a low frame rate has to last two updates to get a colour.
    class Line
    {
    public:
        const std::vector<Piece> &update(const Numbers &n, bool detailed);
        std::string text() const; // for tests and the control channel

    private:
        void number(int field, double v, bool tenths, const std::string &before, const std::string &after, bool joined = false, Level level = Level::Plain);
        std::vector<Piece> m_pieces;
        struct Room
        {
            int digits = 0, idle = 0; // the updates it was larger than needed
        } m_room[6];
        Level m_rate = Level::Plain;
    };

    // The rate a chosen cap asks for: the cap itself, or for "like the screen" and "unlimited" (0 or less) what every screen can show.
    double wantedRate(int cap, double screenHz);

    // The text's height (UI coordinates, whole pixels): 2 mm on a phone or tablet, 1.6 % of the window on a computer, at Medium.
    float stripTextSize(float viewHeight, float mm, float pixel, bool touchDevice, int size);

    // Where the strip stands. It keeps its place while that is free; when a button or a part of the HUD needs it, the next free corner, then
    // down the right edge, then in a gap along the edge it was given.
    class Placer
    {
    public:
        using Taken = std::function<bool(const Rect &)>;
        Rect place(int corner, float w, float h, const Rect &area, const Taken &taken);
        int spot() const { return m_spot; } // the corner it stands in now; Off: beside them
        bool fits() const { return m_fits; } // false: nothing was free, it covers something

    private:
        int m_corner = Off, m_spot = Off;
        bool m_fits = true;
    };

    // Counts pictures from a counter the game keeps, looked at once a host frame.
    class Meter
    {
    public:
        void start(uint64_t count, double now);
        void frame(uint64_t count, double now);
        void take(double now, Numbers &into); // fps, frameMs, worstMs since the last take

    private:
        uint64_t m_first = 0, m_last = 0;
        double m_since = 0.0, m_lastAt = 0.0, m_worst = 0.0;
    };
}
