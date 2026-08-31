#pragma once
#include "../core/icache.h"
#include "../core/lru_cache.h"
#include <mutex>
#include <vector>
#include <memory>

// LockGranularity::SHARDED implementation. Owns num_shards independent
// LRUCache instances, each with its own mutex and its own recency list.
// See README > Architecture Decisions > "Approximate global LRU" for why
// this is a deliberate, accepted tradeoff (not a bug) — the true global
// least-recently-used key may not be the first evicted, since eviction
// is per-shard.
class ShardedCache : public ICache {
public:
    ShardedCache(size_t num_shards, size_t capacity_per_shard);

    std::optional<std::string> get(const std::string& key) override;
    void put(const std::string& key, const std::string& value, int ttl_seconds) override;
    void del(const std::string& key) override;
    void sweep_expired() override; // must lock ONE shard at a time — see TODO below
    size_t size() const override;

private:
    struct Shard {
        std::mutex mutex;
        LRUCache cache;
        explicit Shard(size_t cap) : cache(cap) {}
    };
    std::vector<std::unique_ptr<Shard>> shards_;
    size_t shard_for(const std::string& key) const;
};

// TODO (Antigravity, Phase 3 if Config::lock_granularity == SHARDED):
// - shard_for(): std::hash<std::string>{}(key) % shards_.size().
// - sweep_expired(): iterate shards_, lock each ONE AT A TIME, sweep,
//   unlock, move to the next. NEVER hold two shard locks simultaneously
//   here — that's the main deadlock/lock-ordering risk in this file, and
//   the trickiest correctness spot in the whole project (see README >
//   Architecture Decisions > TTL).
