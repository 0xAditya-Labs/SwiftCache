#pragma once
#include "../core/icache.h"
#include "../core/lru_cache.h"
#include <mutex>

// LockGranularity::GLOBAL implementation. One mutex guards the entire
// underlying LRUCache. Simple, correct, and the right starting point —
// benchmark THIS before building/enabling ShardedCache, so you have a
// real "before" number to compare against (see README > Architecture
// Decisions > Concurrency Model, and > Future Scope for the epoll story
// this feeds into).
class GlobalLockCache : public ICache {
public:
    explicit GlobalLockCache(size_t capacity);

    std::optional<std::string> get(const std::string& key) override;
    void put(const std::string& key, const std::string& value, int ttl_seconds) override;
    void del(const std::string& key) override;
    void sweep_expired() override;
    size_t size() const override;

private:
    std::mutex mutex_;
    LRUCache cache_;
};

// TODO (Antigravity, Phase 3 if Config::lock_granularity == GLOBAL):
// - Every public method: std::lock_guard covering the WHOLE operation
//   (not individual lines) before calling into cache_.
