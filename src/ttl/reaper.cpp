#include "reaper.h"
#include <iostream>

Reaper::Reaper(ICache* cache, int interval_ms) : cache_(cache), interval_ms_(interval_ms) {}

Reaper::~Reaper() {
    stop();
}

void Reaper::start() {
    running_ = true;
    thread_ = std::thread(&Reaper::run, this);
    std::cout << "[Lifecycle] Reaper background thread started with interval " << interval_ms_ << "ms.\n";
}

void Reaper::stop() {
    if (running_) {
        running_ = false;
        cv_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }
}

void Reaper::run() {
    while (running_) {
        std::unique_lock<std::mutex> lock(cv_mutex_);
        cv_.wait_for(lock, std::chrono::milliseconds(interval_ms_));
        if (!running_) break;
        lock.unlock(); // Release lock before calling cache methods
        
        cache_->sweep_expired();
    }
}
