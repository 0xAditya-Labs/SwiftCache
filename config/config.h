#pragma once
#include <cstddef>

// ============================================================
// THE DECISIONS BLOCK — the single place architecture choices
// live. Change a value here, rebuild, and only the code paths
// that branch on it are affected elsewhere in the codebase.
// This is the literal "plug-in switch" — see README.md >
// Architecture Decisions for the reasoning behind each option.
// ============================================================

enum class IOMode {
    THREAD_POOL,   // implemented in src/io/threadpool_server.*
    EPOLL          // implemented in src/io/epoll_server.*  (future scope)
};

enum class LockGranularity {
    GLOBAL,        // implemented in src/concurrency/global_lock_cache.*
    SHARDED        // implemented in src/concurrency/sharded_cache.*
};

struct Config {
    // --- swap these to change architecture, nothing else needs editing ---
    static constexpr IOMode io_mode = IOMode::THREAD_POOL;
    static constexpr LockGranularity lock_granularity = LockGranularity::SHARDED;

    // --- tuning knobs ---
    static constexpr size_t num_shards          = 16;   // used only if lock_granularity == SHARDED
    static constexpr size_t thread_count        = 16;   // used only if io_mode == THREAD_POOL
    static constexpr size_t capacity_per_shard  = 1000; // GLOBAL mode: total capacity = capacity_per_shard * num_shards
    static constexpr int    port                = 9000;
    static constexpr int    ttl_sweep_interval_ms = 1000;
};
