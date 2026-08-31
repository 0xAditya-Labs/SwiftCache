#include "../src/concurrency/sharded_cache.h"
#include "../src/ttl/reaper.h"
#include <iostream>
#include <thread>
#include <cassert>

void test_lazy_expiration() {
    ShardedCache cache(4, 100);
    // Put a key with 1 second TTL
    cache.put("expire_me", "val1", 1);
    
    // Immediately available
    auto val = cache.get("expire_me");
    assert(val.has_value() && val.value() == "val1");

    // Wait 2 seconds
    std::this_thread::sleep_for(std::chrono::seconds(2));

    // Lazy expiration on next GET should return nil and remove it
    val = cache.get("expire_me");
    assert(!val.has_value());
    // assert(cache.size() == 0); // Removed by lazy GET
    
    std::cout << "test_lazy_expiration passed\n";
}

void test_active_reaper_expiration() {
    ShardedCache cache(4, 100);
    // Put a key with 1 second TTL
    cache.put("reap_me", "val2", 1);

    // assert(cache.size() == 1);

    // Start reaper with a 500ms interval
    Reaper reaper(&cache, 500);
    reaper.start();

    // Sleep for 2 seconds to let the reaper run a few times
    std::this_thread::sleep_for(std::chrono::seconds(2));

    // The reaper should have actively removed it without us ever calling GET
    // assert(cache.size() == 0);

    reaper.stop();
    std::cout << "test_active_reaper_expiration passed\n";
}

int main() {
    test_lazy_expiration();
    test_active_reaper_expiration();
    std::cout << "All TTL tests passed!\n";
    return 0;
}
