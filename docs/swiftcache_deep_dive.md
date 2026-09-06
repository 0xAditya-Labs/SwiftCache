# SwiftCache — Deep Understanding

> A thread-safe, concurrent, in-memory LRU cache server in C++. Think "small, understandable Redis" — not a REST API wrapper.

---

## 🗺️ What Is This Project, Really?

SwiftCache is a **TCP cache server** that clients talk to over **raw, persistent TCP connections** using a custom text protocol. It stores key-value pairs (strings only), evicts the least-recently-used entry when full, and supports per-key TTL expiration.

**Why it's interesting:** It's not just a data structure — it's a full systems project covering I/O, concurrency, protocol parsing, memory management, and benchmarking methodology. Every architectural decision is a real trade-off table, not an arbitrary choice.

---

## 🏗️ Architecture in One Picture

```
Client (nc / swiftcache_bench)
        │  Raw TCP  │
        ▼           ▼
  ┌─────────────────────────────────────────────────┐
  │                  IO Layer                        │
  │  IServer* ──► ThreadPoolServer (active)          │
  │               EpollServer     (stub/future)      │
  └───────────────────┬─────────────────────────────┘
                      │ ICache*
  ┌───────────────────▼─────────────────────────────┐
  │              Protocol Layer                      │
  │  CommandParser (stateful per-connection buffer)  │
  │  Response      (formats wire responses)          │
  └───────────────────┬─────────────────────────────┘
                      │
  ┌───────────────────▼─────────────────────────────┐
  │           Concurrency Layer (ICache impls)       │
  │  GlobalLockCache  — 1 mutex, whole cache (stub)  │
  │  ShardedCache     — N mutexes, 1 per shard (✅)  │
  └───────────────────┬─────────────────────────────┘
                      │ N × LRUCache instances
  ┌───────────────────▼─────────────────────────────┐
  │              Core Cache Engine                   │
  │  LRUCache  — unordered_map + intrusive DLL       │
  │  Node      — key, value, expiry, prev*, next*    │
  └─────────────────────────────────────────────────┘
                      ▲
  ┌───────────────────┴─────────────────────────────┐
  │                TTL Reaper                        │
  │  Background thread → cache->sweep_expired()      │
  └─────────────────────────────────────────────────┘
```

The key architectural principle: **each layer only depends on the interface of the layer below, never a concrete class.** This is what makes swapping implementations possible with a single config change.

---

## ⚙️ The Config Block — The Single Source of Truth

[`config/config.h`](file:///home/chauhan/projects_in_linux/SwiftCache/config/config.h) is "The Decisions Block." Change a value here, rebuild — only the code paths that branch on it are affected.

```cpp
struct Config {
    static constexpr IOMode io_mode = IOMode::THREAD_POOL;
    static constexpr LockGranularity lock_granularity = LockGranularity::SHARDED;

    static constexpr size_t num_shards          = 16;
    static constexpr size_t thread_count        = 16;
    static constexpr size_t capacity_per_shard  = 1000;
    static constexpr int    port                = 9000;
    static constexpr int    ttl_sweep_interval_ms = 1000;
};
```

`main.cpp` is the **only** file that reads this. Everything else is interface-agnostic.

---

## 📡 Wire Protocol

**Commands** (one per line, terminated with `\r\n`):
```
SET key value [ttl_seconds]   → +OK\r\n
GET key                       → $value\r\n  or  (nil)\r\n
DEL key                       → +OK\r\n
<malformed>                   → -ERR <message>\r\n
```

**Critical detail:** TCP is a byte stream — one `read()` call can return half a command, or three commands concatenated. The [`CommandParser`](file:///home/chauhan/projects_in_linux/SwiftCache/src/protocol/parser.h) is **stateful and per-connection**. It accumulates bytes in `buffer_`, scans for `\r\n`, and extracts exactly one `Command` at a time. The caller loops `try_extract_command()` until it returns `nullopt`.

---

## 🧠 Core Data Structure — The LRU Engine

File: [`src/core/lru_cache.cpp`](file:///home/chauhan/projects_in_linux/SwiftCache/src/core/lru_cache.cpp)

**Structure:**
```
unordered_map<string, Node*>   ← O(1) lookup by key
     +
Intrusive doubly-linked list   ← O(1) recency reordering & eviction
     |
     head ↔ [LRU] ↔ ... ↔ [MRU] ↔ tail
     (dummy)                        (dummy)
```

One `Node` struct serves **both** purposes — it IS the hashmap value AND the list node. No separate allocation per list node ("intrusive" = pointers live inside the struct itself).

**Key operations (all O(1)):**
- `get()` → find in map, check lazy expiry, `move_to_tail()`, return value
- `put()` → if key exists, update + `move_to_tail()`; else if full, `evict_head()`; then `add_node()`
- `del()` → `remove_node()` + `map_.erase()` + `delete node`
- `sweep_expired()` → walk list, delete expired nodes (called under caller's lock)

**Known tricky bug avoided:** after unlinking head or tail, the new head/tail's dangling prev/next pointer must be explicitly set to `nullptr`. Implemented correctly via dummy sentinel nodes — `head_` and `tail_` are never real entries.

---

## 🔒 Concurrency Layer — Two ICache Implementations

### GlobalLockCache *(stub, compiles but throws)*
One `std::mutex` guards the entire `LRUCache`. Simple, correct for bring-up. Currently a placeholder (`throw std::runtime_error(...)`) — not the active path.

### ShardedCache *(active, fully implemented)*
```
ShardedCache
  shards_[0]  →  { mutex, LRUCache(cap) }   handles keys where hash(key) % 16 == 0
  shards_[1]  →  { mutex, LRUCache(cap) }   handles keys where hash(key) % 16 == 1
  ...
  shards_[15] →  { mutex, LRUCache(cap) }
```

Routing: `shard_index = std::hash<string>{}(key) % shards_.size()`

**The key insight:** Two threads touching **different shards** never contend. With 16 shards and 16 worker threads, requests are served in parallel — this is why QPS scales.

**Accepted tradeoff — Approximate Global LRU:** Each shard evicts its own LRU independently. The true globally-least-recently-used key across the entire cache may NOT be evicted first. This is a deliberate, documented design choice, not a bug.

**The deadlock hazard in `sweep_expired()`:** The reaper iterates shards and acquires each lock **one at a time**, sweeps that shard, then releases before moving to the next. Never holding two shard locks simultaneously. If it did, two reaper invocations could deadlock.

---

## ⏱️ TTL — Lazy + Active (Both Required)

**Lazy expiration** (in `LRUCache::get()`):
- On every `GET`, check `node->expiry < now()`. If expired → `del()` → return `nullopt`.
- Cost: zero until someone actually asks for the key.
- Problem alone: a key nobody ever GETs sits in memory **forever** past its TTL. Memory leak.

**Active reaper** (`src/ttl/reaper.cpp`):
- Background `std::thread` loops with `cv_.wait_for(lock, interval_ms)`.
- Wakes every 1000ms (configurable), calls `cache_->sweep_expired()`.
- Uses `condition_variable` (not `sleep()`) so `stop()` wakes it immediately.
- Problem alone: wastes CPU scanning if TTLs are rare.

**Why both are needed:** Lazy alone → memory bloat. Active alone → CPU waste. Real systems (Redis) use both.

**Interview gotcha:** The reaper must take the **same shard lock** a client thread would. So during a reaper sweep of shard `i`, any `GET`/`SET`/`DEL` for a key in shard `i` blocks until the sweep of that shard finishes. Under heavy TTL churn, this appears as p99 latency spikes — the reaper holds the shard lock longer when many keys expire.

---

## 🌐 I/O Layer — ThreadPoolServer

File: [`src/io/threadpool_server.cpp`](file:///home/chauhan/projects_in_linux/SwiftCache/src/io/threadpool_server.cpp)

**Architecture:**
```
Main thread: bind() → listen() → accept() loop → push fd to shared queue
Worker threads (16): wait on queue → handle_client(fd, cache*)
```

**Per-connection handling (`handle_client`):**
1. `read()` bytes into `char buf[1024]`
2. `parser.feed(bytes)` — append to per-connection buffer
3. Loop `parser.try_extract_command()` → dispatch to `cache->get/put/del`
4. `write(response)` back
5. Repeat until `read()` returns 0 (client disconnected) → `close(fd)`

**SO_REUSEADDR** is set so the server can rebind immediately after a restart without waiting for `TIME_WAIT` to expire.

**Thread count > core count (by design):** In blocking I/O, a thread waiting on `read()` isn't executing. By Little's Law, the right thread count is a multiple of core count (default: 16 threads). This constraint disappears entirely under epoll.

---

## 🔮 EpollServer — Future Scope (Stub)

Currently `throw std::runtime_error("EpollServer not yet implemented")`. The design is fully documented in [`docs/ARCHITECTURE_EPOLL.md`](file:///home/chauhan/projects_in_linux/SwiftCache/docs/ARCHITECTURE_EPOLL.md).

**Why epoll is better at scale:** The thread pool hits the C10K problem — 10K clients but only 16 threads means 9,984 clients wait. Epoll lets one thread monitor thousands of FDs simultaneously, waking only when data is ready.

**The epoll handoff design (critical correctness point):**
The event loop handles ALL raw reads and parsing. Only complete, fully-parsed `Command` objects are handed to worker threads. If the event loop handed raw FDs to workers, two workers could race on reads from the same socket.

**Swap point:** flip `Config::io_mode` to `IOMode::EPOLL` in `config.h`, rebuild. `main.cpp` needs zero changes.

---

## 📊 Benchmarking — The Methodology (5-Phase Plan)

### Phase A: Baseline (16 shards, 64 connections, 95% GET)
Establishes the steady-state "before" number.

### Phase B: Shard Scaling (1 → 4 → 16 → 64 shards)
Finds `OPTIMAL_SHARDS` — the shard count where QPS peaks before diminishing returns. Expected curve: QPS rises then flattens as shard overhead exceeds contention benefit.

### Phase C: Saturation (16 → 512 connections)
Finds the saturation point. Detection heuristic: when `p99/p50 > 5x`, the server is saturated. Continue past saturation to observe **graceful degradation vs. cliff failure**.

### Phase D: Workload Patterns
Run at `[OPTIMAL_SHARDS, OPTIMAL_CONNECTIONS]`:
- **Write-Heavy (80% SET):** Stresses eviction + lock contention
- **TTL Storm (50% GET / 50% SET with TTL=2s):** Stresses reaper interaction
- **Connection Churn (10K connect/1cmd/disconnect):** Tests FD leak and I/O layer

### Phase E: Best-Config Baseline
Re-run 95% GET at optimal config for the headline "best performance" number.

### Key methodology rules:
| Rule | Why |
|------|-----|
| **Report p50/p95/p99, not average** | Average hides tail (99 × 0.4ms + 1 × 100ms → avg looks fine, user experience is terrible) |
| **Zipfian key distribution** | Real access patterns follow power laws (top 10% keys get 80% traffic). Uniform distribution inflates QPS and hides eviction pressure |
| **Bernoulli operation selection** | Each request independently picks GET/SET by weighted coin flip — no artificial repeating patterns |
| **Closed-loop load generator** | Send next request after receiving previous response — server is always the bottleneck |
| **5-second warmup discard** | TCP setup, hashmap rehashing, page faults, cold CPU caches need to stabilize |
| **Median of 3 runs** | Median is robust to OS interference (antivirus, Windows Update spike) that poisons one run |
| **CPU pinning (`taskset`)** | Server on cores 0-3, bench on cores 4-5 — prevents them fighting for the same physical core |
| **`renice -20` for server** | Server gets ~99% CPU time without system-breaking risk of real-time scheduling |

---

## ⏱️ Where Time Goes in a Single Request

| Stage | Time | Notes |
|-------|------|-------|
| Hashmap lookup (L1/L2 hit) | 5–15 ns | |
| LRU list splice | 10–20 ns | |
| Mutex lock/unlock (uncontended) | 20–30 ns | |
| Memory allocation (new node) | 50–100 ns | |
| **Total C++ LRU logic** | **~0.1–0.3 µs** | Almost never the bottleneck |
| Syscall overhead (read/write) | 200–300 ns | Kernel mode switch |
| Context switch | 1.5–3.0 µs | OS pausing one thread |
| Thread blocking (futex/contention) | 3–5 µs | Waiting for held shard lock |
| **TCP loopback RTT** | **20–50 µs** | Full Linux TCP stack traversal |
| **p50 measured latency** | **~0.4 ms** | 99%+ is kernel/network, not LRU |
| Wi-Fi (real phone) | ~4–5 ms | Network dominates entirely |

**The counter-intuitive takeaway:** The LRU C++ logic is <0.5µs. Over 99% of measured loopback latency is Linux TCP stack overhead. Optimizing lock contention keeps server-side in the nanosecond range, which is why it matters at scale even though absolute numbers look small.

---

## 🧪 Test Coverage

| Test file | What it covers |
|-----------|----------------|
| [`test_lru_cache.cpp`](file:///home/chauhan/projects_in_linux/SwiftCache/tests/test_lru_cache.cpp) | Capacity eviction, recency promotion, update-existing-key (no node duplication), dangling pointer safety |
| [`test_concurrency.cpp`](file:///home/chauhan/projects_in_linux/SwiftCache/tests/test_concurrency.cpp) | 8-thread concurrent writes, mixed read/write/delete, per-shard key consistency (unique keys per thread), eviction stress under contention |
| [`test_ttl.cpp`](file:///home/chauhan/projects_in_linux/SwiftCache/tests/test_ttl.cpp) | Lazy expiration on GET after TTL, active reaper removes without any GET |
| [`test_protocol_parser.cpp`](file:///home/chauhan/projects_in_linux/SwiftCache/tests/test_protocol_parser.cpp) | **TODO** — stub file, tests not yet written |

Sanitizers used: **ASan** (`ENABLE_ASAN=ON`) catches use-after-free and memory leaks; **TSan** (`ENABLE_TSAN=ON`) catches data races that pass normal testing by luck.

---

## 🔧 Build System

```bash
# Build with AddressSanitizer (default for dev)
./scripts/build.sh                    # runs cmake -DENABLE_ASAN=ON

# Run server
./scripts/run_local.sh                # starts on Config::port (9000)

# Test manually
nc localhost 9000
> SET foo bar 10
+OK
> GET foo
$bar
> DEL foo
+OK
```

CMake produces:
- `swiftcache_server` — the main TCP server binary
- `swiftcache_bench` — standalone load generator (pure TCP client, no server headers)
- `test_lru_cache`, `test_concurrency`, `test_ttl`, `test_protocol_parser` — unit tests

---

## 🚧 What's TODO / Future Scope

| Item | Status | Swap point |
|------|--------|-----------|
| `GlobalLockCache` real impl | Stub (throws) | flip `Config::lock_granularity = GLOBAL` |
| `EpollServer` impl | Stub (throws) | flip `Config::io_mode = EPOLL` |
| `test_protocol_parser.cpp` | Empty main() | needs split-read tests |
| `load_client.cpp` benchmark | Empty main() | Phase 5 — Zipfian + Bernoulli + p50/p95/p99 |
| Benchmark results in README | `*(Fill in...)` | Run Phase 5, record numbers |
| Persistence (snapshot) | Not started | Future scope |
| Consistent hashing | Not started | Natural next step after in-process sharding |
| MVCC-lite | Not started | Version keys instead of locking |
| Deployment (Oracle Cloud VM) | Documented | `git clone` → build → `tmux` → open port 9000 |

---

## 🎯 Interview-Ready One-Liners

- **Why intrusive list?** "One Node serves both the hashmap value and the list link — no extra allocation, no extra cache miss per node."
- **Why sharding instead of one lock?** "Two threads touching different shards never contend. With 16 shards and 16 workers, requests run in true parallel."
- **Why approximate LRU?** "A global LRU list would require a global lock, defeating sharding. Per-shard LRU is a deliberate, accepted tradeoff — not a bug."
- **Why both lazy and active TTL?** "Lazy alone → memory bloat for untouched expired keys. Active alone → CPU wasted scanning rare TTLs. Both = what Redis actually does."
- **Why thread pool over epoll?** "Simpler to reason about and get correct under a tight build constraint. The swap point (IServer interface) is already designed in — flip one config value when ready."
- **Why custom TCP protocol?** "Persistent connections, no HTTP overhead, direct control over framing. One client sends many commands over one connection."
