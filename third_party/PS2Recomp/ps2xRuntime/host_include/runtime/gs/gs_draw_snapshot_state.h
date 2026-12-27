// [gta-recomp] Internal token and publication state for the optional draw snapshot.
#pragma once

#include "runtime/gs/gs_draw_snapshot.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <new>
#include <utility>

namespace gsdrawsnapshot
{
    class State
    {
    public:
        explicit State(std::atomic<uint64_t> &pending) : pending_(pending) {}

        uint64_t request(int64_t nowNs)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active_ = ++generation_;
            requestedNs_ = nowNs;
            result_.reset();
            pending_.store(active_, std::memory_order_release);
            ready_.notify_all();
            return active_;
        }

        std::shared_ptr<Frame> begin(int64_t startNs, int64_t stampNs, bool replay, bool had3d, size_t commands)
        {
            if (!pending_.load(std::memory_order_acquire) || !startNs || !stampNs || replay || !had3d || commands <= 64)
                return {};
            std::lock_guard<std::mutex> lock(mutex_);
            const uint64_t token = pending_.load(std::memory_order_relaxed);
            if (!token || token != active_ || startNs < requestedNs_)
                return {};
            if (startNs - requestedNs_ > 250000000ll)
            {
                active_ = 0;
                pending_.store(0, std::memory_order_release);
                ready_.notify_all();
                return {};
            }
            pending_.store(0, std::memory_order_release);
            try
            {
                auto frame = std::make_shared<Frame>();
                // At most one candidate is appended per command.
                frame->draws.reserve(std::min<size_t>(kMaxDraws, commands));
                frame->token = token;
                frame->requestedNs = requestedNs_;
                frame->hostStartNs = startNs;
                frame->gameStampNs = stampNs;
                return frame;
            }
            catch (const std::bad_alloc &)
            {
                active_ = 0; // Still under the lock for this token.
                ready_.notify_all();
                return {};
            }
        }

        void publish(std::shared_ptr<Frame> frame, int64_t nowNs)
        {
            if (!frame)
                return;
            std::lock_guard<std::mutex> lock(mutex_);
            if (active_ != frame->token)
                return;
            frame->executedNs = nowNs;
            // The writer may start after PNG encoding. Reject a late executor completion here.
            if (nowNs < frame->hostStartNs || nowNs - frame->requestedNs > 500000000ll)
                active_ = 0;
            else
                result_ = std::move(frame);
            ready_.notify_all();
        }

        std::shared_ptr<const Frame> wait(uint64_t token, unsigned timeoutMs)
        {
            if (!token)
                return {};
            std::unique_lock<std::mutex> lock(mutex_);
            ready_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this, token] { return active_ != token || result_; });
            if (active_ != token)
                return {};
            auto result = std::move(result_);
            active_ = 0;
            pending_.store(0, std::memory_order_release);
            return result;
        }

    private:
        std::atomic<uint64_t> &pending_;
        std::mutex mutex_;
        std::condition_variable ready_;
        uint64_t generation_ = 0, active_ = 0;
        int64_t requestedNs_ = 0;
        std::shared_ptr<const Frame> result_;
    };
}
