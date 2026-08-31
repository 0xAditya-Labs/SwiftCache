#include "sharded_cache.h"
#include <functional>

ShardedCache::ShardedCache(size_t num_shards, size_t capacity_per_shard) {
    for (size_t i = 0; i < num_shards; ++i) {
        shards_.push_back(std::make_unique<Shard>(capacity_per_shard));
    }
}

size_t ShardedCache::shard_for(const std::string& key) const {
    return std::hash<std::string>{}(key) % shards_.size();
}

std::optional<std::string> ShardedCache::get(const std::string& key) {
    auto& shard = shards_[shard_for(key)];
    std::lock_guard<std::mutex> lock(shard->mutex);
    return shard->cache.get(key);
}

void ShardedCache::put(const std::string& key, const std::string& value, int ttl_seconds) {
    auto& shard = shards_[shard_for(key)];
    std::lock_guard<std::mutex> lock(shard->mutex);
    shard->cache.put(key, value, ttl_seconds);
}

void ShardedCache::del(const std::string& key) {
    auto& shard = shards_[shard_for(key)];
    std::lock_guard<std::mutex> lock(shard->mutex);
    shard->cache.del(key);
}

void ShardedCache::sweep_expired() {
    for (auto& shard : shards_) {
        std::lock_guard<std::mutex> lock(shard->mutex);
        shard->cache.sweep_expired();
    }
}

size_t ShardedCache::size() const {
    size_t total = 0;
    for (const auto& shard : shards_) {
        std::lock_guard<std::mutex> lock(shard->mutex);
        total += shard->cache.size();
    }
    return total;
}
