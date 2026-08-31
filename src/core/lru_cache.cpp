#include "lru_cache.h"

// Initialize with dummy head and tail nodes to simplify pointer logic.
// This avoids edge cases for empty lists or inserting at the ends.
LRUCache::LRUCache(size_t capacity) : capacity_(capacity) {
    head_ = new Node("", "", std::chrono::steady_clock::time_point::max());
    tail_ = new Node("", "", std::chrono::steady_clock::time_point::max());
    head_->next = tail_;
    tail_->prev = head_;
}

LRUCache::~LRUCache() {
    Node* curr = head_;
    while (curr) {
        Node* next = curr->next;
        delete curr;
        curr = next;
    }
}

// O(1) add node right before the dummy tail (most-recently-used end)
void LRUCache::add_node(Node* node) {
    node->prev = tail_->prev;
    node->next = tail_;
    tail_->prev->next = node;
    tail_->prev = node;
}

// O(1) remove node from list by connecting its neighbors
void LRUCache::remove_node(Node* node) {
    Node* p = node->prev;
    Node* n = node->next;
    p->next = n;
    n->prev = p;
    // Clear pointers to avoid dangling
    node->prev = nullptr;
    node->next = nullptr;
}

// O(1) move to the most-recently-used end (tail)
void LRUCache::move_to_tail(Node* node) {
    remove_node(node);
    add_node(node);
}

// O(1) evict the least-recently-used node (right after dummy head)
void LRUCache::evict_head() {
    if (head_->next == tail_) return; // empty list
    
    Node* to_delete = head_->next;
    remove_node(to_delete);
    map_.erase(to_delete->key);
    delete to_delete;
}

std::optional<std::string> LRUCache::get(const std::string& key) {
    auto it = map_.find(key);
    if (it == map_.end()) {
        return std::nullopt;
    }
    
    Node* node = it->second;
    
    // Lazy expiration
    if (node->expiry != std::chrono::steady_clock::time_point::max() &&
        std::chrono::steady_clock::now() > node->expiry) {
        del(key);
        return std::nullopt;
    }

    move_to_tail(node);
    return node->value;
}

void LRUCache::put(const std::string& key, const std::string& value, int ttl_seconds) {
    auto expiry = std::chrono::steady_clock::time_point::max();
    if (ttl_seconds > 0) {
        expiry = std::chrono::steady_clock::now() + std::chrono::seconds(ttl_seconds);
    }

    auto it = map_.find(key);
    if (it != map_.end()) {
        Node* node = it->second;
        node->value = value;
        node->expiry = expiry;
        move_to_tail(node);
        return;
    }

    if (map_.size() >= capacity_) {
        evict_head();
    }

    Node* new_node = new Node(key, value, expiry);
    map_[key] = new_node;
    add_node(new_node);
}

void LRUCache::del(const std::string& key) {
    auto it = map_.find(key);
    if (it == map_.end()) return;
    
    Node* node = it->second;
    remove_node(node);
    map_.erase(it);
    delete node;
}

void LRUCache::sweep_expired() {
    auto now = std::chrono::steady_clock::now();
    Node* curr = head_->next;
    while (curr != tail_) {
        Node* next = curr->next;
        if (curr->expiry != std::chrono::steady_clock::time_point::max() && curr->expiry <= now) {
            del(curr->key);
        }
        curr = next;
    }
}

size_t LRUCache::size() const {
    return map_.size();
}
