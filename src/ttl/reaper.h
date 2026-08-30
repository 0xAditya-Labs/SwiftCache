#pragma once
#include "../core/icache.h"
#include <thread>
#include <atomic>
#include <condition_variable>
#include <mutex>

// Background thread that periodically calls cache->sweep_expired(). This
// class works identically regardless of which ICache implementation is
// injected — it doesn't know or care if it's GLOBAL or SHARDED. That's
// the plug-in interface (ICache) doing its job.
class Reaper {
public:
    Reaper(ICache* cache, int interval_ms);
    ~Reaper();

    void start();
    void stop();

private:
    ICache* cache_;
    int interval_ms_;
    std::atomic<bool> running_{false};
    std::thread thread_;
    std::mutex cv_mutex_;
    std::condition_variable cv_;
    void run();
};

// TODO (Antigravity, Phase 4):
// - run(): loop while running_, cv_.wait_for(lock, interval_ms) then call
//   cache_->sweep_expired(). Use the condition_variable (not sleep()) so
//   stop() can wake it immediately instead of waiting out the interval.
// - stop(): set running_ = false, notify the cv, join the thread.
