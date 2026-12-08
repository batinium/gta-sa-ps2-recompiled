// [sa] PRESENT TIMELINE): a lock-free ring of the last
// 1024 presented host frames, for judder that is invisible in the renderer's own output (a frame the display shows twice
// or late). Per presented frame: the game frame shown (a serial and its game-time stamp; unchanged = a repeat), the time
// the host frame started, the drawable acquisition (and how long it waited), the semaphore wait for a free frame in
// flight, the command buffer commit, the GPU start / end (MTLCommandBuffer GPUStartTime / GPUEndTime) and the time the
// display really showed it (CAMetalDrawable presentedTime via addPresentedHandler). All times are steady_clock ns; 0 = the
// backend does not report it (Vulkan / D3D11 / null: only the CPU-side fields; a hidden Metal window may give no
// presentedTime). PS2X_PRESENT_LOG=0 turns the recording off; it never changes pacing (no waits, no allocation per frame).
#pragma once

#include "util/clock.h" // sa_clock::nowNs

#include <cstdint>
#include <string>
#include <vector>

namespace presentlog
{
    bool enabled();
    using sa_clock::nowNs; // steady_clock ns (src/util/clock.h)

    // ---- main thread, in the presenter -----------------------------------------------------------------------
    void hostFrameBegin();                           // present::beginFrame: the host frame starts
    void noteShown(uint64_t serial, int64_t stampNs); // the game frame the picture shows (before present)
    uint64_t beginPresent();                         // before Device::present(): opens the row, returns its sequence number (0 = off)
    void endPresent();                               // after Device::present(): the call's CPU time
    uint64_t currentSeq();                           // the row beginPresent opened (a backend's present() reads it; 0 = none)

    // ---- backends (Metal) ------------------------------------------------------------------------------------
    void noteAcquire(int64_t startNs, int64_t waitNs);  // a drawable was acquired this frame (first call counts)
    void noteSemaphoreWait(int64_t waitNs);             // waited for a frame in flight
    void noteCommit(uint64_t seq, int64_t commitNs);    // the command buffer holding the present was committed
    // Any thread (completion handlers). Times are steady_clock ns; presentedNs 0 with reported = dropped / not shown.
    void noteGpu(uint64_t seq, int64_t gpuStartNs, int64_t gpuEndNs);
    void notePresented(uint64_t seq, int64_t presentedNs);
    void markReporting();                               // the backend reports GPU / presented times

    // [sa] frame generation: when the display really showed each drawable of a generated + real pair (the timeline above has one
    // row per real frame only). Any thread. kind 1 = the generated picture, 0 = the real one; ns 0 = not shown.
    void noteDisplayed(bool generated, int64_t presentedNs);
    // The last 1024 shown pictures in time order: the gap to the one before in refreshes (histogram), and for a pair the offset
    // generated -> real and real -> next generated in ms. `csvPath` non-empty: also one line per picture.
    std::string displayedReport(double periodMs, const std::string &csvPath);

    // ---- reading -------------------------------------------------------------------------------------------
    // `periodMs`: the display refresh period (intervals are counted in refreshes). rows: the last N rows listed.
    std::string report(double periodMs, int rows);     // summary + last `rows` rows (the `presents` command)
    bool dump(const std::string &path, double periodMs); // all rows as CSV

    // [sa jrec] (sa_jitterrec.cpp) the last `maxRows` rows as plain data, oldest first. units: refreshes between this row's
    // presentedTime and the previous row's (-1 = unknown: no presentedTime on one of them).
    struct Info
    {
        uint64_t seq = 0, serial = 0;
        int64_t stampNs = 0, hostStartNs = 0, commitNs = 0, gpuStartNs = 0, gpuEndNs = 0, presentedNs = 0;
        bool repeat = false;
        double dtMs = -1.0;
        int units = -1;
    };
    std::vector<Info> recent(double periodMs, size_t maxRows);
}
