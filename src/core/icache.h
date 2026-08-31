#pragma once
#include <string>
#include <optional>

// The plug-in interface for "a cache." GlobalLockCache and ShardedCache
// both implement this — the protocol/ and io/ layers only ever talk to
// an ICache*, never to a concrete class. This is what lets you swap
// GLOBAL <-> SHARDED (or add a future implementation, e.g. MVCC-lite)
// without touching protocol/ or io/ at all — see README > Future Scope.
class ICache {
public:
    virtual ~ICache() = default;

    virtual std::optional<std::string> get(const std::string& key) = 0;
    virtual void put(const std::string& key, const std::string& value, int ttl_seconds) = 0;
    virtual void del(const std::string& key) = 0;

    // Called periodically by the TTL reaper thread. Each implementation
    // decides its own locking strategy for this (see Reaper docs in
    // src/ttl/reaper.h).
    virtual void sweep_expired() = 0;

    virtual size_t size() const = 0;
};
