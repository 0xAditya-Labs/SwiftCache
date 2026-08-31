#pragma once
#include "node.h"
#include <optional>
#include <string>
#include <unordered_map>

// PHASE 1 TARGET. Single-shard, NOT thread-safe on its own — thread
// safety is added one layer up, by wrapping this in GlobalLockCache or
// having ShardedCache own N instances of this (each with its own mutex).
// Keep this class free of any locking/mutex logic — that separation is
// deliberate: it lets the exact same engine be reused under either
// locking strategy without duplicating cache logic. See README >
// Architecture Decisions > Data Structure.
class LRUCache {
public:
  explicit LRUCache(size_t capacity);
  ~LRUCache();

  // Non-copyable (owns raw Node* pointers) — pass by pointer/reference,
  // or add move semantics explicitly if you need to relocate one.
  LRUCache(const LRUCache &) = delete;
  LRUCache &operator=(const LRUCache &) = delete;

  std::optional<std::string> get(const std::string &key);
  void put(const std::string &key, const std::string &value, int ttl_seconds);
  void del(const std::string &key);
  void
  sweep_expired(); // remove all expired nodes; called under the CALLER's lock
  size_t size() const;

private:
  size_t capacity_;
  std::unordered_map<std::string, Node *> map_; // ONE map, not two — see README
  Node *head_ = nullptr; // least-recently-used end (evicted first)
  Node *tail_ = nullptr; // most-recently-used end

  void move_to_tail(Node *node);
  void evict_head();
  void add_node(Node *node);
  void remove_node(Node *node);
};

// TODO (Phase 1):
// - Implement all methods above.
// - KNOWN BUG TO AVOID (seen in an earlier hand-rolled version of this
//   exact logic): after unlink()-ing the head or tail node, the NEW
//   head/tail's now-dangling prev/next pointer must be explicitly set to
//   nullptr. Double-check this in both get() (recency move) and
//   evict_head() (capacity eviction) paths.
// - evict_head() must `delete` the Node* — no memory leak. Run with
//   ENABLE_ASAN=ON and confirm clean.
// - Write unit tests in tests/test_lru_cache.cpp BEFORE moving to Phase 2:
//   capacity eviction removes the correct key, get() promotes recency,
//   repeated put() on an existing key updates value without duplicating
//   the node.
