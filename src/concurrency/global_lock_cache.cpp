#include "global_lock_cache.h"
#include <stdexcept>

GlobalLockCache::GlobalLockCache(size_t capacity) : cache_(capacity) {
}

std::optional<std::string> GlobalLockCache::get(const std::string& key) {
    throw std::runtime_error("GlobalLockCache not yet implemented");
}

void GlobalLockCache::put(const std::string& key, const std::string& value, int ttl_seconds) {
    throw std::runtime_error("GlobalLockCache not yet implemented");
}

void GlobalLockCache::del(const std::string& key) {
    throw std::runtime_error("GlobalLockCache not yet implemented");
}

void GlobalLockCache::sweep_expired() {
    throw std::runtime_error("GlobalLockCache not yet implemented");
}

size_t GlobalLockCache::size() const {
    throw std::runtime_error("GlobalLockCache not yet implemented");
}
