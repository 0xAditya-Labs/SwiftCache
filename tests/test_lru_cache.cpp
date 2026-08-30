#include "../src/core/lru_cache.h"
#include <iostream>
#include <cassert>

void test_capacity_eviction() {
    LRUCache cache(2);
    cache.put("k1", "v1", 0);
    cache.put("k2", "v2", 0);
    cache.put("k3", "v3", 0); // Should evict k1

    assert(cache.get("k1") == std::nullopt);
    assert(cache.get("k2") == "v2");
    assert(cache.get("k3") == "v3");
    std::cout << "test_capacity_eviction passed\n";
}

void test_recency_promotion() {
    LRUCache cache(2);
    cache.put("k1", "v1", 0);
    cache.put("k2", "v2", 0);
    
    // Access k1, making k2 the LRU
    cache.get("k1");
    
    // Put k3, should evict k2
    cache.put("k3", "v3", 0);
    
    assert(cache.get("k2") == std::nullopt);
    assert(cache.get("k1") == "v1");
    assert(cache.get("k3") == "v3");
    std::cout << "test_recency_promotion passed\n";
}

void test_update_existing_key() {
    LRUCache cache(2);
    cache.put("k1", "v1", 0);
    cache.put("k1", "v1_updated", 0);
    
    assert(cache.get("k1") == "v1_updated");
    
    cache.put("k2", "v2", 0);
    cache.put("k3", "v3", 0); // k1 should be evicted
    
    assert(cache.get("k1") == std::nullopt);
    assert(cache.get("k2") == "v2");
    assert(cache.get("k3") == "v3");
    std::cout << "test_update_existing_key passed\n";
}

void test_dangling_pointers() {
    LRUCache cache(3);
    cache.put("1", "1", 0);
    cache.put("2", "2", 0);
    cache.put("3", "3", 0);
    
    cache.put("4", "4", 0); // Evict 1
    cache.put("5", "5", 0); // Evict 2
    
    cache.del("5"); // unlinks tail
    cache.del("3"); // unlinks head
    
    cache.put("6", "6", 0);
    
    assert(cache.get("4") == "4");
    assert(cache.get("6") == "6");
    std::cout << "test_dangling_pointers passed\n";
}

int main() {
    test_capacity_eviction();
    test_recency_promotion();
    test_update_existing_key();
    test_dangling_pointers();
    std::cout << "All tests passed!\n";
    return 0;
}
