# SwiftCache — Complete Deep-Dive Documentation

> **For someone understanding the project from scratch, in full depth.**
> Every file, every design decision, every line of thinking — explained.

---

## Table of Contents

1. [What Is SwiftCache?](#1-what-is-swiftcache)
2. [Project Map — Every File and Its Purpose](#2-project-map--every-file-and-its-purpose)
3. [The Architecture — How All the Layers Stack](#3-the-architecture--how-all-the-layers-stack)
4. [Layer 1: Core Cache Engine (`src/core/`)](#4-layer-1-core-cache-engine)
5. [Layer 2: Concurrency Layer (`src/concurrency/`)](#5-layer-2-concurrency-layer)
6. [Layer 3: Wire Protocol (`src/protocol/`)](#6-layer-3-wire-protocol)
7. [Layer 4: I/O & Networking (`src/io/`)](#7-layer-4-io--networking)
8. [Layer 5: TTL Expiration (`src/ttl/`)](#8-layer-5-ttl-expiration)
9. [The Composition Root (`src/main.cpp`)](#9-the-composition-root)
10. [The Config Block (`config/config.h`)](#10-the-config-block)
11. [The Benchmark System](#11-the-benchmark-system)
12. [The Test Suite](#12-the-test-suite)
13. [The Build System](#13-the-build-system)
14. [Scripts & Tooling](#14-scripts--tooling)
15. [Design Decisions & Trade-Off Table](#15-design-decisions--trade-off-table)
16. [Where Time Goes — Latency Decomposition](#16-where-time-goes--latency-decomposition)
17. [Data Flow: Life of a Request](#17-data-flow-life-of-a-request)
18. [Dependency Graph](#18-dependency-graph)
19. [What Is NOT Built (Yet)](#19-what-is-not-built-yet)

---

## 1. What Is SwiftCache?

SwiftCache is a **thread-safe, sharded, concurrent in-memory LRU cache server** written in C++17. Clients connect over **raw persistent TCP connections** (not HTTP) and issue commands using a custom text protocol. It is, conceptually, a small, fully-understood Redis — not a REST wrapper around a dictionary.

**What it does:**
- Stores string key-value pairs in memory
- Evicts the **least-recently-used** entry when full
- Supports optional **per-key TTL** (time-to-live) expiration
- Serves thousands of concurrent clients via a thread pool
- Shards the cache into N independent buckets so threads touching different shards **never contend** for locks

**What makes it a *systems* project (not just a data structure):**
- Custom TCP protocol with a stateful, streaming byte parser
- Thread pool I/O with shared connection queue and condition variables
- Two-strategy TTL expiration (lazy + active reaper)
- Pluggable architecture — two abstract interfaces (`ICache`, `IServer`) allow swapping concurrency models and I/O models by changing a single compile-time config value
- A 989-line automated 5-phase benchmark orchestrator with Zipfian load generation, CPU pinning, and matplotlib graph generation

**Tech stack:** C++17, CMake, POSIX sockets, pthreads, Python 3 (matplotlib), Bash. Linux/WSL2 only.

**Codebase size:** ~1,551 lines of C++ across 26 source files, plus ~990 lines of Bash orchestration, ~344 lines of Python plotting, and ~2,000+ lines of documentation.

---

## 2. Project Map — Every File and Its Purpose

```
SwiftCache/
├── config/
│   └── config.h                    ← THE single source of truth for all architecture decisions
│
├── src/
│   ├── main.cpp                    ← Composition root — reads Config, wires everything together
│   │
│   ├── core/                       ← Layer 1: Pure data structure (no threads, no locks)
│   │   ├── node.h                  ← The Node struct: key + value + expiry + prev/next pointers
│   │   ├── icache.h                ← Abstract interface: ICache (get/put/del/sweep/size)
│   │   ├── lru_cache.h             ← LRUCache class declaration (hashmap + intrusive DLL)
│   │   └── lru_cache.cpp           ← LRUCache implementation (123 lines, all O(1) operations)
│   │
│   ├── concurrency/                ← Layer 2: Thread-safe wrappers around LRUCache
│   │   ├── global_lock_cache.h     ← GlobalLockCache: 1 mutex, entire cache (STUB — throws)
│   │   ├── global_lock_cache.cpp   ← Placeholder implementation
│   │   ├── sharded_cache.h         ← ShardedCache: N mutexes, N LRUCache instances (ACTIVE)
│   │   └── sharded_cache.cpp       ← Full implementation — hash-routes keys to shards
│   │
│   ├── protocol/                   ← Layer 3: Wire protocol parsing and response formatting
│   │   ├── parser.h                ← CommandParser: stateful, per-connection TCP byte parser
│   │   ├── parser.cpp              ← Scans for \r\n, tokenizes, returns Command structs
│   │   ├── response.h              ← Response namespace: ok(), value(), nil(), error()
│   │   └── response.cpp            ← Formats wire-format strings (+OK\r\n, $val\r\n, etc.)
│   │
│   ├── io/                         ← Layer 4: Network servers
│   │   ├── iserver.h               ← Abstract interface: IServer (start method)
│   │   ├── threadpool_server.h     ← ThreadPoolServer declaration
│   │   ├── threadpool_server.cpp   ← Full implementation: accept loop + shared FD queue + workers
│   │   ├── epoll_server.h          ← EpollServer declaration (STUB — future scope)
│   │   └── epoll_server.cpp        ← Placeholder (throws)
│   │
│   └── ttl/                        ← Layer 5: TTL expiration
│       ├── reaper.h                ← Reaper: background thread that sweeps expired keys
│       └── reaper.cpp              ← Implementation using condition_variable for clean stop
│
├── tools/
│   └── benchmark/
│       └── load_client.cpp         ← Standalone TCP benchmark client (452 lines, zero server deps)
│
├── tests/
│   ├── test_lru_cache.cpp          ← Unit tests: eviction, recency, update, dangling pointers
│   ├── test_concurrency.cpp        ← Stress tests: 8 threads × 5000 ops, shard consistency
│   ├── test_ttl.cpp                ← TTL tests: lazy expiry on GET, active reaper sweep
│   └── test_protocol_parser.cpp    ← TODO stub (empty main)
│
├── scripts/
│   ├── check_setup.sh              ← Pre-flight environment checker (130 lines)
│   ├── build.sh                    ← cmake + make wrapper (ASan ON by default)
│   ├── run_local.sh                ← Starts the server on port 9000
│   └── end_to_end_benchmark.sh     ← 989-line automated 5-phase benchmark orchestrator
│
├── results/                        ← Generated output (gitignored on your machine)
│   ├── raw_results.json            ← Machine-readable benchmark numbers
│   ├── benchmark_report.md         ← Auto-generated human-readable report
│   └── graphs/
│       ├── plot_results.py         ← Python graph generator (344 lines, matplotlib)
│       ├── shard_scaling.png       ← Phase B chart
│       ├── saturation_curve.png    ← Phase C chart
│       └── workload_comparison.png ← Phase D/E chart
│
├── docs/
│   ├── swiftcache_deep_dive.md     ← High-level architecture walkthrough
│   ├── ARCHITECTURE_EPOLL.md       ← Thread pool vs. epoll deep dive
│   └── benchmarking/
│       ├── guide.md                ← Complete 733-line benchmarking guide
│       ├── strategy.md             ← Workload pattern descriptions
│       ├── setup_and_methodology.md← 702-line methodology & interview defense
│       └── qna.md                  ← 447-line anticipated Q&A
│
├── CMakeLists.txt                  ← Build system definition
├── requirements.txt                ← Python deps (matplotlib, numpy)
└── .gitignore                      ← Excludes build/, non_github_docs/, .vscode/
```

---

## 3. The Architecture — How All the Layers Stack

```mermaid
graph TD
    Client["Client<br/>(nc / swiftcache_bench)"]
    TCP["Raw TCP Connection<br/>Port 9000"]
    IO["Layer 4: I/O Layer<br/>IServer* → ThreadPoolServer"]
    Proto["Layer 3: Protocol Layer<br/>CommandParser + Response"]
    Conc["Layer 2: Concurrency Layer<br/>ICache* → ShardedCache"]
    Core["Layer 1: Core Engine<br/>16 × LRUCache instances"]
    TTL["Layer 5: TTL Reaper<br/>Background thread"]

    Client -->|"SET foo bar 10\r\n"| TCP
    TCP --> IO
    IO -->|"bytes → parser.feed()"| Proto
    Proto -->|"Command{SET, foo, bar, 10}"| Conc
    Conc -->|"hash(foo) % 16 → shard 7"| Core
    Core -->|"node.expiry = now+10s"| Core
    TTL -->|"every 1s: sweep_expired()"| Conc

    style Client fill:#2196F3,color:#fff
    style IO fill:#FF9800,color:#fff
    style Proto fill:#9C27B0,color:#fff
    style Conc fill:#4CAF50,color:#fff
    style Core fill:#F44336,color:#fff
    style TTL fill:#607D8B,color:#fff
```

> [!IMPORTANT]
> **The critical architectural principle:** Each layer depends only on the **interface** of the layer below it, never a concrete class. `ICache*` and `IServer*` are the two plug-in points. This is what makes swapping implementations possible by changing a single compile-time config value.

---

## 4. Layer 1: Core Cache Engine

### 4.1 The Node ([node.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/core/node.h))

```cpp
struct Node {
    std::string key;
    std::string value;
    std::chrono::steady_clock::time_point expiry;  // time_point::max() == no TTL
    Node* prev = nullptr;
    Node* next = nullptr;

    Node(std::string k, std::string v, std::chrono::steady_clock::time_point exp)
        : key(std::move(k)), value(std::move(v)), expiry(exp) {}
};
```

This is the **fundamental building block**. One `Node` struct serves **dual purposes** simultaneously:
1. It is the **value** stored in the hashmap (`unordered_map<string, Node*>`)
2. It is a **link** in the intrusive doubly-linked list (via `prev`/`next` pointers)

**Why "intrusive"?** In a non-intrusive design, you'd have a separate `ListNode` struct wrapping a pointer to the data. That means two allocations per cache entry and an extra pointer dereference (cache miss) on every access. In the intrusive design, the list pointers live *inside* the data struct itself — one allocation, one pointer dereference, better cache locality.

### 4.2 The ICache Interface ([icache.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/core/icache.h))

```cpp
class ICache {
public:
    virtual ~ICache() = default;
    virtual std::optional<std::string> get(const std::string& key) = 0;
    virtual void put(const std::string& key, const std::string& value, int ttl_seconds) = 0;
    virtual void del(const std::string& key) = 0;
    virtual void sweep_expired() = 0;
    virtual size_t size() const = 0;
};
```

This is the **plug-in interface** for "a cache." Both `GlobalLockCache` and `ShardedCache` implement it. The protocol layer, I/O layer, and TTL reaper only ever hold an `ICache*` — they never know which concrete class is behind it. This is what makes swapping architectures a one-line config change.

### 4.3 The LRU Cache Engine ([lru_cache.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/core/lru_cache.h), [lru_cache.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/core/lru_cache.cpp))

**The data structure** is a combination of:

```
unordered_map<string, Node*>    ← O(1) lookup by key
        +
Intrusive doubly-linked list    ← O(1) recency reordering & eviction
        |
  head(dummy) ↔ [LRU] ↔ ... ↔ [MRU] ↔ tail(dummy)
```

**Sentinel nodes:** The constructor creates two dummy nodes (`head_` and `tail_`) that are never real entries. This eliminates all `nullptr` edge-case checks when inserting or removing from an empty list — every real node is always between two valid nodes.

```cpp
LRUCache::LRUCache(size_t capacity) : capacity_(capacity) {
    head_ = new Node("", "", std::chrono::steady_clock::time_point::max());
    tail_ = new Node("", "", std::chrono::steady_clock::time_point::max());
    head_->next = tail_;
    tail_->prev = head_;
}
```

**The four core list operations** (all O(1)):

| Operation | What it does | Pointer changes |
|-----------|-------------|-----------------|
| `add_node(node)` | Insert right before `tail_` (MRU end) | 4 pointer writes |
| `remove_node(node)` | Unlink from list by bridging neighbors | 4 pointer writes + 2 nullptr clears |
| `move_to_tail(node)` | `remove_node` + `add_node` | Promotes to most-recently-used |
| `evict_head()` | Remove node after `head_` (LRU end), erase from map, `delete` | Frees memory |

**The `get` method — lazy expiration:**

```cpp
std::optional<std::string> LRUCache::get(const std::string& key) {
    auto it = map_.find(key);                                      // O(1) hashmap lookup
    if (it == map_.end()) return std::nullopt;                     // cache miss

    Node* node = it->second;
    if (node->expiry != time_point::max() && now() > node->expiry) {
        del(key);                                                  // lazy TTL expiration
        return std::nullopt;
    }
    move_to_tail(node);                                            // promote recency
    return node->value;
}
```

**The `put` method — update-or-insert with eviction:**

```cpp
void LRUCache::put(const std::string& key, const std::string& value, int ttl_seconds) {
    // ... calculate expiry ...

    auto it = map_.find(key);
    if (it != map_.end()) {          // key exists → update in-place (no new allocation!)
        it->second->value = value;
        it->second->expiry = expiry;
        move_to_tail(it->second);
        return;
    }
    if (map_.size() >= capacity_) {  // cache full → evict LRU
        evict_head();
    }
    Node* new_node = new Node(key, value, expiry);   // heap allocation
    map_[key] = new_node;
    add_node(new_node);
}
```

> [!NOTE]
> **Deliberate design:** `LRUCache` contains **zero locking logic**. Thread safety is added one layer up. This separation lets the same engine be reused under either locking strategy (global lock or per-shard lock) without duplicating cache logic.

**The `sweep_expired` method:**

Walks the entire linked list, checking each node's expiry. Deletes any node whose TTL has passed. This is called by the reaper thread under the caller's lock.

```cpp
void LRUCache::sweep_expired() {
    auto now = steady_clock::now();
    Node* curr = head_->next;
    while (curr != tail_) {
        Node* next = curr->next;           // save next BEFORE deletion
        if (curr->expiry != max() && curr->expiry <= now) {
            del(curr->key);                // unlink + erase + delete
        }
        curr = next;
    }
}
```

> [!WARNING]
> **Known bug to avoid (documented in the header):** After unlinking the head or tail node, the new head/tail's dangling prev/next pointer must be set to `nullptr`. The sentinel node design avoids this entirely — `head_` and `tail_` are never deleted.

---

## 5. Layer 2: Concurrency Layer

### 5.1 GlobalLockCache ([global_lock_cache.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/concurrency/global_lock_cache.h), [global_lock_cache.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/concurrency/global_lock_cache.cpp))

**Status: STUB** — every method throws `std::runtime_error("GlobalLockCache not yet implemented")`.

The design intent: one `std::mutex` guards the entire `LRUCache`. Every `get`/`put`/`del` acquires the global lock. Simple and correct — intended as a "before" baseline to benchmark against ShardedCache.

```cpp
class GlobalLockCache : public ICache {
    std::mutex mutex_;
    LRUCache cache_;     // single LRUCache instance
};
```

### 5.2 ShardedCache ([sharded_cache.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/concurrency/sharded_cache.h), [sharded_cache.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/concurrency/sharded_cache.cpp))

**Status: ACTIVE** — fully implemented and the default configuration.

```
ShardedCache
  shards_[0]  → { mutex, LRUCache(1000) }   keys where hash(key) % 16 == 0
  shards_[1]  → { mutex, LRUCache(1000) }   keys where hash(key) % 16 == 1
  ...
  shards_[15] → { mutex, LRUCache(1000) }   keys where hash(key) % 16 == 15
```

**Routing logic:**

```cpp
size_t ShardedCache::shard_for(const std::string& key) const {
    return std::hash<std::string>{}(key) % shards_.size();
}
```

**Every public method follows the same pattern:**

```cpp
std::optional<std::string> ShardedCache::get(const std::string& key) {
    auto& shard = shards_[shard_for(key)];       // 1. Route to the correct shard
    std::lock_guard<std::mutex> lock(shard->mutex); // 2. Lock ONLY that shard
    return shard->cache.get(key);                   // 3. Delegate to the inner LRUCache
}
```

**The key parallelism insight:** Two threads touching **different shards** never contend. With 16 shards and 16 worker threads, operations on different keys (that hash to different shards) run in **true parallel** on different cores. Contention only occurs when two threads happen to hit the same shard simultaneously.

**The accepted tradeoff — Approximate Global LRU:**

Each shard maintains its own independent LRU order. The globally least-recently-used key across the entire cache may NOT be evicted first — a shard evicts its own LRU. This is a **deliberate, documented design choice**, not a bug. A true global LRU list would require a global lock, defeating the purpose of sharding.

**The deadlock hazard in `sweep_expired()`:**

```cpp
void ShardedCache::sweep_expired() {
    for (auto& shard : shards_) {
        std::lock_guard<std::mutex> lock(shard->mutex);  // lock ONE shard
        shard->cache.sweep_expired();                     // sweep it
    }   // lock released here, BEFORE the next shard
}
```

> [!CAUTION]
> The reaper iterates shards and acquires each lock **one at a time**, sweeps that shard, then releases before acquiring the next. Never holding two shard locks simultaneously. If it did, two concurrent calls could deadlock (A holds shard 0, waits for shard 1; B holds shard 1, waits for shard 0).

---

## 6. Layer 3: Wire Protocol

### 6.1 CommandParser ([parser.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/protocol/parser.h), [parser.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/protocol/parser.cpp))

The protocol is a simple text protocol over TCP:

```
SET key value [ttl_seconds]\r\n   → +OK\r\n
GET key\r\n                       → $value\r\n   or  (nil)\r\n
DEL key\r\n                       → +OK\r\n
<malformed>\r\n                   → -ERR <message>\r\n
```

**The fundamental problem:** TCP is a **byte stream**, not a message stream. A single `read()` call can return:
- Half a command (`"SET foo b"`) — the rest arrives in the next `read()`
- Three complete commands concatenated (`"GET a\r\nGET b\r\nGET c\r\n"`)
- One and a half commands (`"SET x y\r\nGET"`)

**The solution:** A **stateful, per-connection parser** that accumulates bytes in an internal buffer:

```cpp
class CommandParser {
    std::string buffer_;      // accumulated bytes from all feed() calls
public:
    void feed(const std::string& bytes);          // append new bytes
    std::optional<Command> try_extract_command();  // extract ONE command if \r\n found
};
```

**Extraction logic:**

```cpp
std::optional<Command> CommandParser::try_extract_command() {
    size_t pos = buffer_.find("\r\n");
    if (pos == std::string::npos) return std::nullopt;  // no complete command yet

    std::string line = buffer_.substr(0, pos);
    buffer_.erase(0, pos + 2);  // consume INCLUDING the \r\n delimiter

    // Tokenize by whitespace and parse into a Command struct
    // Malformed lines return Command{type=UNKNOWN} — parser never gets stuck
}
```

> [!TIP]
> The caller must loop `try_extract_command()` until it returns `nullopt` — a single `feed()` may deposit multiple complete commands in the buffer.

### 6.2 Response ([response.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/protocol/response.h), [response.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/protocol/response.cpp))

Formats wire-format response strings. Kept separate from parsing so a future protocol change (e.g., binary format) touches one file:

```cpp
namespace Response {
    std::string ok()                            → "+OK\r\n"
    std::string value(const std::string& v)     → "$" + v + "\r\n"
    std::string nil()                           → "(nil)\r\n"
    std::string error(const std::string& msg)   → "-ERR " + msg + "\r\n"
}
```

---

## 7. Layer 4: I/O & Networking

### 7.1 IServer Interface ([iserver.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/io/iserver.h))

```cpp
class IServer {
public:
    virtual ~IServer() = default;
    virtual void start(ICache* cache, int port) = 0;  // blocking call; runs the server loop
};
```

The other plug-in interface (alongside `ICache`). `main.cpp` holds an `IServer*` and calls `start()`. Swapping thread pool for epoll is a config change + rebuild — zero code changes in `main.cpp`.

### 7.2 ThreadPoolServer ([threadpool_server.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/io/threadpool_server.h), [threadpool_server.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/io/threadpool_server.cpp))

**Status: ACTIVE** — fully implemented, 136 lines.

**Architecture:**

```mermaid
sequenceDiagram
    participant MT as Main Thread<br/>(accept loop)
    participant Q as Shared FD Queue<br/>(mutex + condvar)
    participant W1 as Worker Thread 1
    participant W2 as Worker Thread 2

    Note over MT: bind() → listen(fd, 128) → loop
    MT->>Q: accept() returns client_fd=5 → push to queue
    Q->>W1: condvar.notify_one() → worker wakes, pops fd=5
    MT->>Q: accept() returns client_fd=6 → push to queue
    Q->>W2: condvar.notify_one() → worker wakes, pops fd=6

    Note over W1: handle_client(fd=5, cache*)
    W1->>W1: read() → parser.feed() → loop try_extract_command()
    W1->>W1: cache->get/put/del → write(response)
    W1->>W1: repeat until read()=0 → close(fd=5)
```

**Server socket setup:**

```cpp
int server_fd = socket(AF_INET, SOCK_STREAM, 0);
setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));  // immediate rebind after restart
bind(server_fd, ...);
listen(server_fd, 128);  // 128 = TCP backlog depth
```

**Thread pool implementation:**

The server creates a shared `std::queue<int>` (holding accepted client file descriptors), a `std::mutex`, and a `std::condition_variable`. Workers block on the condvar until a new connection is pushed.

```cpp
auto worker = [&]() {
    while (true) {
        int client_fd;
        {
            std::unique_lock<std::mutex> lock(queue_mutex);
            queue_cv.wait(lock, [&]{ return !connection_queue.empty() || shutting_down; });
            if (shutting_down && connection_queue.empty()) return;
            client_fd = connection_queue.front();
            connection_queue.pop();
        }
        handle_client(client_fd, cache);
    }
};
```

**Per-connection handler (`handle_client`):**

```cpp
static void handle_client(int client_socket, ICache* cache) {
    CommandParser parser;           // one parser per connection — handles TCP partial reads
    char buf[1024];

    while (true) {
        ssize_t bytes_read = read(client_socket, buf, sizeof(buf));
        if (bytes_read <= 0) break;                          // client disconnected

        parser.feed(std::string(buf, bytes_read));

        while (auto cmd_opt = parser.try_extract_command()) {   // drain all complete commands
            Command cmd = cmd_opt.value();
            std::string response;
            if (cmd.type == CommandType::GET) {
                auto val = cache->get(cmd.key);
                response = val ? Response::value(*val) : Response::nil();
            } else if (cmd.type == CommandType::SET) {
                cache->put(cmd.key, cmd.value, cmd.ttl_seconds);
                response = Response::ok();
            } else if (cmd.type == CommandType::DEL) {
                cache->del(cmd.key);
                response = Response::ok();
            } else {
                response = Response::error("unknown or malformed command");
            }
            write(client_socket, response.c_str(), response.length());
        }
    }
    close(client_socket);
}
```

> [!NOTE]
> **Why `thread_count > core_count`:** In blocking I/O, a thread waiting on `read()` isn't doing anything useful — it's sleeping. By Little's Law, to keep all cores busy you need more threads than cores (some threads are always sleeping). The default is 16 threads. Under epoll, this constraint vanishes — a single thread monitors all FDs.

### 7.3 EpollServer ([epoll_server.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/io/epoll_server.h), [epoll_server.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/io/epoll_server.cpp))

**Status: STUB** — `throw std::runtime_error("EpollServer not yet implemented")`.

The design is fully documented in [ARCHITECTURE_EPOLL.md](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/docs/ARCHITECTURE_EPOLL.md). The key idea: a single event-loop thread calls `epoll_wait()` to monitor all connected FDs. When data is ready, the event loop reads and parses it. Only complete, fully-parsed `Command` objects are handed to a small worker thread pool — never raw FDs. This prevents two workers from racing on reads from the same socket.

---

## 8. Layer 5: TTL Expiration

### The Reaper ([reaper.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/ttl/reaper.h), [reaper.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/ttl/reaper.cpp))

A background `std::thread` that periodically calls `cache_->sweep_expired()`. It works identically regardless of which `ICache` implementation is injected.

```cpp
void Reaper::run() {
    while (running_) {
        std::unique_lock<std::mutex> lock(cv_mutex_);
        cv_.wait_for(lock, std::chrono::milliseconds(interval_ms_));
        if (!running_) break;
        lock.unlock();                 // release lock BEFORE calling cache methods
        cache_->sweep_expired();       // sweep under cache's own locks
    }
}
```

**Why `condition_variable`, not `sleep()`?**
`stop()` can wake the reaper immediately by calling `cv_.notify_all()` — no waiting out the full 1-second interval. This is critical for clean shutdown.

**SwiftCache uses BOTH lazy and active TTL expiration:**

| Strategy | Where | What it does | Problem alone |
|----------|-------|-------------|---------------|
| **Lazy** | `LRUCache::get()` | Check expiry on every GET; delete if expired | Keys nobody ever GETs sit in memory **forever** past their TTL → memory leak |
| **Active** | `Reaper::run()` | Walk list every 1s, delete all expired | Wastes CPU if TTLs are rare |

> [!IMPORTANT]
> **Why both are needed:** Lazy alone → memory bloat for untouched expired keys. Active alone → wasted CPU scanning when TTLs are rare. Real systems (Redis) use both — and so does SwiftCache.

**The reaper's lock contention impact:** During a sweep of shard `i`, the reaper holds shard `i`'s mutex. Any client `GET`/`SET`/`DEL` for a key in shard `i` blocks until the sweep finishes. Under heavy TTL churn ("TTL Storm" workload), this manifests as p99 latency spikes.

---

## 9. The Composition Root

### main.cpp ([main.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/src/main.cpp))

The **only** file that reads `Config` and decides which concrete classes to instantiate. Every other file depends on `ICache*` or `IServer*` interfaces.

```cpp
int main() {
    // 1. Create the cache (pluggable via Config::lock_granularity)
    std::unique_ptr<ICache> cache;
    if constexpr (Config::lock_granularity == LockGranularity::GLOBAL) {
        cache = std::make_unique<GlobalLockCache>(Config::capacity_per_shard * Config::num_shards);
    } else {
        cache = std::make_unique<ShardedCache>(Config::num_shards, Config::capacity_per_shard);
    }

    // 2. Start the TTL reaper
    Reaper reaper(cache.get(), Config::ttl_sweep_interval_ms);
    reaper.start();

    // 3. Create and start the server (pluggable via Config::io_mode)
    std::unique_ptr<IServer> server;
    if constexpr (Config::io_mode == IOMode::THREAD_POOL) {
        server = std::make_unique<ThreadPoolServer>(Config::thread_count);
    } else {
        server = std::make_unique<EpollServer>();
    }

    server->start(cache.get(), Config::port);   // blocks forever
    reaper.stop();
    return 0;
}
```

> [!TIP]
> `if constexpr` evaluates at **compile time** — the dead branch is entirely eliminated from the binary. No runtime cost, no virtual dispatch overhead for the architecture selection.

---

## 10. The Config Block

### config.h ([config.h](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/config/config.h))

```cpp
enum class IOMode       { THREAD_POOL, EPOLL };
enum class LockGranularity { GLOBAL, SHARDED };

struct Config {
    // --- swap these to change architecture ---
    static constexpr IOMode io_mode               = IOMode::THREAD_POOL;
    static constexpr LockGranularity lock_granularity = LockGranularity::SHARDED;

    // --- tuning knobs ---
    static constexpr size_t num_shards            = 16;
    static constexpr size_t thread_count          = 16;
    static constexpr size_t capacity_per_shard    = 1000;
    static constexpr int    port                  = 9000;
    static constexpr int    ttl_sweep_interval_ms = 1000;
};
```

This is the **single source of truth** for all architectural decisions. Change a value here, rebuild — only the code paths that branch on it change. No runtime flag parsing, no environment variables — compile-time guarantees.

| Parameter | Value | Effect |
|-----------|-------|--------|
| `io_mode` | `THREAD_POOL` | Uses `ThreadPoolServer` (blocking I/O, worker threads) |
| `lock_granularity` | `SHARDED` | Uses `ShardedCache` (N independent mutexes) |
| `num_shards` | 16 | 16 independent LRU cache partitions |
| `thread_count` | 16 | 16 worker threads in the thread pool |
| `capacity_per_shard` | 1000 | Each shard holds 1000 entries (total capacity: 16,000) |
| `port` | 9000 | TCP listen port |
| `ttl_sweep_interval_ms` | 1000 | Reaper wakes every 1 second |

---

## 11. The Benchmark System

The benchmark system is a **production-grade, fully automated, 5-phase experimental pipeline**. It answers four concrete engineering questions:

1. Does sharding reduce lock contention? Where does it stop helping?
2. At what connection count does the server saturate?
3. How does it degrade under overload — graceful or cliff?
4. How do workload patterns affect performance?

### 11.1 The Load Client ([load_client.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/tools/benchmark/load_client.cpp))

A **standalone 452-line TCP client** — zero knowledge of server internals (doesn't even link `swiftcache_lib`). It speaks the wire protocol like any real client would.

**Key design choices:**

| Choice | Mechanism | Why |
|--------|-----------|-----|
| **Zipfian key selection** | CDF table + binary search | Top 10% of keys get ~80% of traffic — matches real workloads |
| **Bernoulli operation mix** | Independent weighted coin flip | No artificial burst patterns — memoryless like real traffic |
| **Closed-loop load gen** | Send → wait for response → send | Server is always the bottleneck, not the client |
| **Per-connection thread** | One persistent TCP connection per thread | Each thread owns its own socket — no FD sharing |
| **Warmup discard** | First 5s of samples silently dropped | TCP setup, hashmap rehashing, cold caches stabilize |
| **Percentile reporting** | p50/p95/p99 from sorted latency array | Never averages — averages hide tail latency |
| **JSON output** | One JSON object to stdout | Machine-readable — captured by the orchestrating shell script |

**The Zipfian sampler:**

```
P(key rank k) = (1/k^α) / Σ(1/i^α for i=1..N)
With α=0.99 and N=1,000,000 keys:
  - Key rank 1 is accessed ~99× more often than key rank 100
  - Top 10% of keys receive ~80% of traffic
```

Construction is O(N) (build CDF table once). Each sample is O(log N) (binary search). Fast enough to not affect latency measurements.

### 11.2 The Orchestrator ([end_to_end_benchmark.sh](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/scripts/end_to_end_benchmark.sh))

A 989-line Bash script that automates the entire pipeline:

```mermaid
flowchart LR
    A["Phase A<br/>Baseline<br/>16 shards, 64 conn<br/>95% GET"] --> B["Phase B<br/>Shard Scaling<br/>1→4→16→64 shards<br/>sed patch + rebuild"]
    B --> C["Phase C<br/>Saturation Curve<br/>16→512 connections<br/>50% GET"]
    C --> D["Phase D<br/>Workload Patterns<br/>Write-Heavy + TTL Storm<br/>at optimal config"]
    D --> E["Phase E<br/>Headline Numbers<br/>95% GET at optimal"]
    E --> F["Generate<br/>raw_results.json<br/>3 PNG charts<br/>benchmark_report.md"]
```

**Process isolation:**
- Server pinned to cores 0–(N/2-1) via `taskset`
- Bench client pinned to cores (N/2)–(N-1)
- Server gets `renice -20` (~99% CPU share under CFS, safe, not real-time)
- `trap cleanup EXIT INT TERM` ensures no orphaned processes

**Each config runs 3 times, median QPS is reported.** Median is robust to one-off OS interference (antivirus scan, background update) that would poison a single run.

**Shard patching:** Phase B uses `sed` to rewrite `config.h` in-place, then rebuilds. After Phase B completes, the original value is restored.

### 11.3 The Graphs ([plot_results.py](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/results/graphs/plot_results.py))

A 344-line Python script (matplotlib) that reads `raw_results.json` and generates:

| Chart | Axes | What it shows |
|-------|------|---------------|
| `shard_scaling.png` | QPS bars + p99 line vs. shard count | Where sharding stops helping |
| `saturation_curve.png` | QPS line + p99/p50 lines vs. connection count | The saturation cliff |
| `workload_comparison.png` | Grouped p50/p95/p99 bars per workload | Write-heavy vs read-heavy vs TTL storm |

Dark navy color scheme. Dual axes. Dashed vertical lines mark optimal points.

---

## 12. The Test Suite

| Test file | Lines | What it covers | Key techniques |
|-----------|-------|----------------|----------------|
| [test_lru_cache.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/tests/test_lru_cache.cpp) | 76 | Capacity eviction, recency promotion, update-without-duplication, dangling pointer safety | `assert()`, capacity=2 stress |
| [test_concurrency.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/tests/test_concurrency.cpp) | 123 | 8-thread concurrent writes, mixed read/write/delete, per-thread key consistency, eviction stress under contention | `std::atomic<bool> failed`, 16-shard × 10-cap extreme |
| [test_ttl.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/tests/test_ttl.cpp) | 53 | Lazy expiration on GET after TTL, active reaper removes without any GET | `sleep_for(2s)`, reaper with 500ms interval |
| [test_protocol_parser.cpp](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/tests/test_protocol_parser.cpp) | 16 | **TODO** — stub, no tests written yet | — |

**Sanitizers:** The build system supports both AddressSanitizer (`-fsanitize=address`) and ThreadSanitizer (`-fsanitize=thread`) via CMake options. ASan catches use-after-free and memory leaks. TSan catches data races that pass normal testing by luck.

---

## 13. The Build System

### CMakeLists.txt ([CMakeLists.txt](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/CMakeLists.txt))

```cmake
cmake_minimum_required(VERSION 3.16)
project(SwiftCache CXX)
set(CMAKE_CXX_STANDARD 17)

# Core library — everything except main(), so tests and tools can link against it
add_library(swiftcache_lib
    src/core/lru_cache.cpp
    src/concurrency/global_lock_cache.cpp  src/concurrency/sharded_cache.cpp
    src/ttl/reaper.cpp
    src/protocol/parser.cpp  src/protocol/response.cpp
    src/io/threadpool_server.cpp  src/io/epoll_server.cpp
)
target_link_libraries(swiftcache_lib PUBLIC Threads::Threads)

# Main server binary
add_executable(swiftcache_server src/main.cpp)
target_link_libraries(swiftcache_server PRIVATE swiftcache_lib)

# Benchmark client — standalone, does NOT link swiftcache_lib
add_executable(swiftcache_bench tools/benchmark/load_client.cpp)
target_link_libraries(swiftcache_bench PRIVATE Threads::Threads)

# Test binaries
add_executable(test_lru_cache tests/test_lru_cache.cpp)
add_executable(test_ttl tests/test_ttl.cpp)
add_executable(test_protocol_parser tests/test_protocol_parser.cpp)
add_executable(test_concurrency tests/test_concurrency.cpp)
# All tests link swiftcache_lib
```

**Produced binaries:**

| Binary | Source | Links | Purpose |
|--------|--------|-------|---------|
| `swiftcache_server` | `main.cpp` | `swiftcache_lib` | The TCP cache server |
| `swiftcache_bench` | `load_client.cpp` | `Threads` only | Standalone load generator |
| `test_lru_cache` | test file | `swiftcache_lib` | Unit tests |
| `test_concurrency` | test file | `swiftcache_lib` | Stress tests |
| `test_ttl` | test file | `swiftcache_lib` | TTL tests |
| `test_protocol_parser` | test file | `swiftcache_lib` | Protocol tests (stub) |

---

## 14. Scripts & Tooling

| Script | Lines | Purpose |
|--------|-------|---------|
| [check_setup.sh](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/scripts/check_setup.sh) | 130 | Pre-flight environment check: verifies g++, cmake, python3, pip3, venv, taskset. Prints exact install commands for missing tools. |
| [build.sh](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/scripts/build.sh) | 6 | `mkdir -p build && cd build && cmake .. -DENABLE_ASAN=ON && make -j` |
| [run_local.sh](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/scripts/run_local.sh) | 3 | `./build/swiftcache_server` |
| [end_to_end_benchmark.sh](file:///\\wsl.localhost/Ubuntu/home/chauhan/projects_in_linux/SwiftCache/scripts/end_to_end_benchmark.sh) | 989 | Full 5-phase automated benchmark (see §11.2) |

---

## 15. Design Decisions & Trade-Off Table

Every row represents a real fork in the road — what was chosen, why it wins for this project, and what the alternative would require.

| Decision | Chosen | Why it wins here | Alternative | When to switch |
|----------|--------|-----------------|-------------|----------------|
| **Data structure** | `unordered_map` + intrusive DLL | O(1) lookup + O(1) move-to-front + O(1) eviction, no extra allocation per list node | Hand-rolled hashmap | Adds bugs for zero gain |
| **Concurrency** | ShardedCache (N mutexes) | True parallelism — threads on different shards never contend | GlobalLockCache (1 mutex) | Good for correctness-first bring-up |
| **LRU exactness** | Approximate global LRU | A global list requires a global lock, defeating sharding | Exact global LRU | Only if strict fairness guarantees are needed |
| **I/O model** | Thread pool, blocking sockets | Simple to reason about and get correct | epoll event loop | When connections scale past thousands (C10K) |
| **TTL strategy** | Lazy + active reaper | Neither alone is sufficient (see §8) | — | This is the correct answer for any TTL system |
| **Wire protocol** | Custom TCP text protocol | Persistent connections, no HTTP overhead, direct control | HTTP/REST | If browser clients or standard tooling needed |
| **Config mechanism** | Compile-time `constexpr` in `config.h` | Zero runtime overhead, dead branch elimination via `if constexpr` | Runtime flags / env vars | If hot-reloading is needed |
| **Sentinel nodes** | Dummy head/tail in the linked list | Eliminates all nullptr edge cases in list operations | Explicit nullptr checks | Never — sentinels are strictly better |
| **Memory management** | Raw `new`/`delete` for Nodes | Simple, predictable. ASan catches leaks. | Smart pointers, arena allocator | Arena for extreme throughput (>1M QPS) |

---

## 16. Where Time Goes — Latency Decomposition

For a single GET request on loopback (127.0.0.1):

| Stage | Time | % of Total | Notes |
|-------|------|-----------|-------|
| **Hash + shard selection** | 10–25 ns | < 0.1% | ALU registers, bitwise modulo |
| **Shard mutex lock/unlock** | 15–35 ns | < 0.1% | `lock cmpxchg` (atomic CAS), no syscall when uncontended |
| **Hashmap bucket lookup** | 25–120 ns | < 0.1% | L1 hit: ~3 ns/dereference; L3 miss: ~60–100 ns |
| **LRU list splice** | 10–30 ns | < 0.1% | 4 pointer stores, no heap allocation |
| **Payload extraction** | 15–45 ns | < 0.1% | L1 cache line memcpy |
| **Total C++ engine** | **75–255 ns** | **~0.3%** | All done before any kernel involvement |
| User ↔ kernel mode switches | 1.0–2.5 µs | ~2% | 4 syscall transitions (client send/recv, server send/recv) |
| TCP protocol processing | 6.0–15.0 µs | ~12% | TCP state machine, sequence numbers, ACK generation |
| Loopback virtual driver | 3.0–8.0 µs | ~6% | `lo_xmit`, softirq, packet routing |
| Context switches + wakeups | 10.0–25.0 µs | ~25% | CFS scheduler, register save/restore, CR3 switch |
| Socket queuing + contention | 20.0–45.0 µs | ~50% | TCP recv/send queues under 64+ connections |
| **Total kernel + network** | **40–100 µs** | **~99.7%** | Dominates the measured p50 |

> [!IMPORTANT]
> **The counter-intuitive takeaway:** The C++ LRU logic takes ~0.25 µs. The measured loopback p50 is ~87 µs. Over 99% of per-request latency is the Linux TCP/IP stack and OS scheduling. Nanosecond-range lock optimization matters at scale because it keeps the *server-side* overhead near zero — so the network is the *only* bottleneck.

---

## 17. Data Flow: Life of a Request

**Complete path of `SET session:user42 "{\"name\":\"Aditya\"}" 30\r\n`:**

```mermaid
sequenceDiagram
    participant C as Client (nc/bench)
    participant K as Linux TCP Stack
    participant MT as Main Thread<br/>(accept loop)
    participant Q as Connection Queue
    participant W as Worker Thread
    participant P as CommandParser
    participant SC as ShardedCache
    participant S as Shard 7<br/>(mutex + LRUCache)
    participant R as TTL Reaper<br/>(background)

    Note over C: User types command
    C->>K: write("SET session:user42 {json} 30\r\n")
    K->>K: TCP SYN/SYN-ACK/ACK (first time only)
    K->>MT: accept() → client_fd=5 (first time only)
    MT->>Q: push(fd=5), notify_one()
    Q->>W: worker wakes, pops fd=5

    Note over W: handle_client(fd=5, cache*)
    W->>W: read(fd=5, buf, 1024) → bytes
    W->>P: parser.feed(bytes)
    P->>P: buffer_ += bytes; find "\r\n"
    P->>W: try_extract_command() → Command{SET, "session:user42", "{json}", 30}

    W->>SC: cache->put("session:user42", "{json}", 30)
    SC->>SC: shard_for("session:user42") = hash(key) % 16 = 7
    SC->>S: lock_guard(shard[7].mutex)
    S->>S: expiry = now() + 30s
    S->>S: map_.find(key) → miss → map_.size() < 1000 → no eviction
    S->>S: new Node(key, value, expiry) → add_node(tail_)
    S-->>SC: unlock

    SC-->>W: return
    W->>W: response = Response::ok() → "+OK\r\n"
    W->>C: write(fd=5, "+OK\r\n")

    Note over R: 30 seconds later...
    R->>R: cv_.wait_for(1000ms) fires
    R->>SC: cache->sweep_expired()
    SC->>S: lock shard 7 → walk list → find expired node
    S->>S: del("session:user42") → remove_node + map_.erase + delete
    S-->>SC: unlock shard 7
    SC->>SC: continue to shard 8, 9, ...
```

---

## 18. Dependency Graph

```mermaid
graph BT
    Node["node.h<br/>struct Node"]
    LRU["lru_cache.h/.cpp<br/>class LRUCache"]
    ICache["icache.h<br/>interface ICache"]
    GLC["global_lock_cache<br/>(stub)"]
    SC["sharded_cache<br/>(active)"]
    Parser["parser.h/.cpp<br/>CommandParser"]
    Response["response.h/.cpp"]
    IServer["iserver.h<br/>interface IServer"]
    TPS["threadpool_server<br/>(active)"]
    ES["epoll_server<br/>(stub)"]
    Reaper["reaper.h/.cpp"]
    Config["config.h"]
    Main["main.cpp"]

    LRU --> Node
    GLC --> ICache
    GLC --> LRU
    SC --> ICache
    SC --> LRU
    TPS --> IServer
    TPS --> Parser
    TPS --> Response
    ES --> IServer
    Reaper --> ICache
    Main --> Config
    Main --> ICache
    Main --> IServer
    Main --> GLC
    Main --> SC
    Main --> TPS
    Main --> ES
    Main --> Reaper

    style ICache fill:#4CAF50,color:#fff
    style IServer fill:#4CAF50,color:#fff
    style Main fill:#2196F3,color:#fff
    style Config fill:#FF9800,color:#fff
```

> [!TIP]
> **The rule:** Only `main.cpp` knows about concrete classes. Everything else depends on `ICache*` or `IServer*`. Adding a new implementation (e.g., MVCC-lite cache) only requires: (1) write the new class, (2) add an enum value to `config.h`, (3) add one `if constexpr` branch in `main.cpp`. No other file changes.

---

## 19. What Is NOT Built (Yet)

| Item | Status | Swap point | Difficulty |
|------|--------|------------|------------|
| `GlobalLockCache` real implementation | Stub (throws) | Flip `Config::lock_granularity = GLOBAL`, add `lock_guard` around each method | Easy (~20 min) |
| `EpollServer` implementation | Stub (throws) | Flip `Config::io_mode = EPOLL` | Medium (~2-4 hours) |
| `test_protocol_parser.cpp` tests | Empty `main()` | Write 4 test cases for: single command, multi-command, split-read, malformed | Easy (~30 min) |
| Persistence (snapshot to disk) | Not started | New `ICache` decorator or `IServer` hook | Medium |
| Replication (primary → replica sync) | Not started | Network layer above `IServer` | Hard |
| Consistent hashing | Not started | Replace `hash % N` with a ring | Medium |
| MVCC-lite (versioned keys) | Not started | New `ICache` implementation | Hard |
| Dynamic shard monitoring/resizing | Not started | Runtime metrics + rebalance logic | Hard |

---

> **This document covers every source file, interface, data structure, concurrency primitive, protocol detail, benchmark methodology, design decision, and future direction in the SwiftCache project.** It is intended to be the single reference that takes someone from zero to full understanding.
