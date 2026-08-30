#pragma once
#include <string>
#include <chrono>

// A single cache entry, and a node in the intrusive doubly linked list.
// "Intrusive" = prev/next live directly on this struct, no separate
// list-node allocation (see README > Architecture Decisions > Data
// Structure). One Node serves both the hashmap value and the list link.
struct Node {
    std::string key;
    std::string value;
    std::chrono::steady_clock::time_point expiry; // time_point::max() == no TTL
    Node* prev = nullptr;
    Node* next = nullptr;

    Node(std::string k, std::string v, std::chrono::steady_clock::time_point exp)
        : key(std::move(k)), value(std::move(v)), expiry(exp) {}
};
