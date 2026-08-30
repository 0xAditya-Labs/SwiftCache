#include "../src/concurrency/sharded_cache.h"
#include <iostream>
#include <thread>
#include <vector>
#include <cassert>
#include <atomic>

// Hammers the cache from many threads simultaneously. Each thread does a
// mix of SET/GET/DEL on overlapping keys. The goal is NOT to test values
// (ordering between threads is inherently non-deterministic) — the goal
// is to surface data races, deadlocks, and crashes under ThreadSanitizer.

void test_concurrent_writes() {
    ShardedCache cache(16, 100);
    const int num_threads = 8;
    const int ops_per_thread = 5000;

    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&cache, t, ops_per_thread]() {
            for (int i = 0; i < ops_per_thread; ++i) {
                std::string key = "key_" + std::to_string(i % 200);
                std::string val = "val_" + std::to_string(t) + "_" + std::to_string(i);
                cache.put(key, val, 0);
            }
        });
    }
    for (auto& th : threads) th.join();
    std::cout << "test_concurrent_writes passed\n";
}

void test_concurrent_reads_and_writes() {
    ShardedCache cache(16, 100);
    const int num_threads = 8;
    const int ops_per_thread = 5000;

    // Pre-populate some keys
    for (int i = 0; i < 200; ++i) {
        cache.put("key_" + std::to_string(i), "initial_" + std::to_string(i), 0);
    }

    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&cache, t, ops_per_thread]() {
            for (int i = 0; i < ops_per_thread; ++i) {
                std::string key = "key_" + std::to_string(i % 200);
                if (i % 3 == 0) {
                    // Write
                    cache.put(key, "val_" + std::to_string(t), 0);
                } else if (i % 3 == 1) {
                    // Read — result is non-deterministic, just must not crash
                    cache.get(key);
                } else {
                    // Delete
                    cache.del(key);
                }
            }
        });
    }
    for (auto& th : threads) th.join();
    std::cout << "test_concurrent_reads_and_writes passed\n";
}

void test_shard_consistency() {
    ShardedCache cache(16, 100);
    // Verify that the same key always maps to the same shard by checking
    // that concurrent puts/gets for a specific key always return consistent
    // values (not corrupted by cross-shard access)
    const int num_threads = 8;
    const int ops_per_thread = 2000;
    std::atomic<bool> failed{false};

    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&cache, t, ops_per_thread, &failed]() {
            // Each thread owns a unique key — no contention on that key
            std::string my_key = "unique_" + std::to_string(t);
            for (int i = 0; i < ops_per_thread; ++i) {
                std::string expected = "v_" + std::to_string(i);
                cache.put(my_key, expected, 0);
                auto got = cache.get(my_key);
                // Since no other thread touches this key, the value must
                // be exactly what we just wrote
                if (!got.has_value() || got.value() != expected) {
                    failed.store(true);
                }
            }
        });
    }
    for (auto& th : threads) th.join();
    assert(!failed.load());
    std::cout << "test_shard_consistency passed\n";
}

void test_concurrent_eviction_stress() {
    // Small capacity per shard forces constant evictions under contention
    ShardedCache cache(4, 10);
    const int num_threads = 8;
    const int ops_per_thread = 5000;

    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&cache, t, ops_per_thread]() {
            for (int i = 0; i < ops_per_thread; ++i) {
                std::string key = "stress_" + std::to_string(i % 50);
                cache.put(key, "v_" + std::to_string(t), 0);
                cache.get(key);
                if (i % 5 == 0) cache.del(key);
            }
        });
    }
    for (auto& th : threads) th.join();
    std::cout << "test_concurrent_eviction_stress passed\n";
}

int main() {
    test_concurrent_writes();
    test_concurrent_reads_and_writes();
    test_shard_consistency();
    test_concurrent_eviction_stress();
    std::cout << "All concurrency tests passed!\n";
    return 0;
}
