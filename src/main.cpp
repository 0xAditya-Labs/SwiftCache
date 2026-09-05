#include "../config/config.h"
#include "core/icache.h"
#include "concurrency/global_lock_cache.h"
#include "concurrency/sharded_cache.h"
#include "ttl/reaper.h"
#include "io/iserver.h"
#include "io/threadpool_server.h"
#include "io/epoll_server.h"
#include <memory>
#include <iostream>

// Composition root: the ONLY place that reads Config and decides which
// concrete classes to instantiate. Every other file depends on the
// interfaces (ICache, IServer), never on GlobalLockCache / ShardedCache /
// ThreadPoolServer / EpollServer directly. This is what makes flipping a
// single Config value enough to change architecture — see README >
// Architecture Decisions and > Future Scope.

int main() {
    std::unique_ptr<ICache> cache;
    if constexpr (Config::lock_granularity == LockGranularity::GLOBAL) {
        cache = std::make_unique<GlobalLockCache>(Config::capacity_per_shard * Config::num_shards);
    } else {
        cache = std::make_unique<ShardedCache>(Config::num_shards, Config::capacity_per_shard);
    }

    Reaper reaper(cache.get(), Config::ttl_sweep_interval_ms);
    reaper.start();

    std::unique_ptr<IServer> server;
    if constexpr (Config::io_mode == IOMode::THREAD_POOL) {
        server = std::make_unique<ThreadPoolServer>(Config::thread_count);
    } else {
        server = std::make_unique<EpollServer>();
    }

    std::cout << "[Lifecycle] SwiftCache starting on port " << Config::port << "...\n";
    server->start(cache.get(), Config::port); // blocks forever

    reaper.stop();
    return 0;
}

// TODO (Antigravity): this file should need NO changes when swapping an
// architecture Config value, or even when ADDING a brand new ICache or
// IServer implementation (e.g. an MVCC-lite cache) — only config/config.h
// and the new implementation file change. If a feature request makes you
// want to edit this file for anything other than "add a new architecture
// option to one of the two if-constexpr branches," that's a signal the
// feature belongs behind ICache or IServer instead, not here.
