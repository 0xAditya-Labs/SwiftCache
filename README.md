<div align="center">
  <h1>⚡ SwiftCache</h1>
  <p><b>A thread-safe, concurrent, in-memory LRU cache server in C++</b></p>
</div>

> [!NOTE] 
> SwiftCache speaks a custom TCP protocol. It's essentially a small, understandable Redis—**not** just another REST wrapper around a dictionary.

---

## 🚀 Overview

SwiftCache holds key-value pairs in memory, bounded by a capacity limit. It gracefully evicts the **least-recently-used (LRU)** entry when full, and features optional **per-key TTL expiration**. 

Clients connect over raw TCP and issue commands as persistent, multiplexed connections rather than one-shot HTTP requests. This forces real concurrency handling!

---

## ⌨️ Input & Output

**📥 Input** — Send one command per line over an open TCP connection:
```text
SET key value ttl_seconds     # ttl_seconds optional; omit or 0 = no expiry
GET key
DEL key
```

**📤 Output** — Receive one response per command on the same connection:
```text
+OK\r\n                  # SET / DEL success
$<value>\r\n             # GET hit
(nil)\r\n                # GET miss / expired
-ERR <message>\r\n        # malformed command
```

> [!TIP]
> **Connection model:** Persistent and multiplexed. One client can send many commands over one connection, and many clients can connect concurrently. 

---

## 📂 Directory Structure

Here is how the project is organized. Every layer (core, concurrency, protocol, io) only depends on the interfaces of the layer below it, never on a concrete class.

```text
swiftcache/
├── config/config.h          — THE DECISIONS BLOCK. Flip one value here to change architecture.
├── src/
│   ├── core/                — Cache engine. Decision-agnostic: knows nothing about locking or networking.
│   │   ├── node.h           — intrusive doubly-linked-list node (key, value, expiry, prev*, next*)
│   │   ├── icache.h         — PLUG-IN INTERFACE #1: what "a cache" must do
│   │   └── lru_cache.h/.cpp — single-shard LRU engine (Phase 1)
│   ├── concurrency/         — Thread-safety wrappers around core/. Two ICache implementations:
│   │   ├── global_lock_cache.h/.cpp  — one mutex, whole cache
│   │   └── sharded_cache.h/.cpp      — N independent locked shards
│   ├── ttl/reaper.h/.cpp    — background expiry sweep thread; works against any ICache
│   ├── protocol/            — wire format, decoupled from both the cache and the transport
│   │   ├── parser.h/.cpp    — bytes in, Command out (handles split/partial TCP reads)
│   │   └── response.h/.cpp  — Command result out, bytes out
│   ├── io/                  — Transport layer. Two IServer implementations:
│   │   ├── iserver.h        — PLUG-IN INTERFACE #2: what "a server" must do
│   │   ├── threadpool_server.h/.cpp  — blocking sockets + thread pool
│   │   └── epoll_server.h/.cpp       — non-blocking + event loop (future scope)
│   └── main.cpp             — composition root: reads config/config.h, wires the concrete implementations.
├── tools/benchmark/load_client.cpp  — standalone load generator (Phase 5)
├── tests/                   — unit + concurrency tests, one file per layer
├── scripts/                 — build.sh, run_local.sh
└── docs/                    — (empty; drop protocol/architecture notes here as they grow)
```

> [!IMPORTANT]
> `main.cpp` is the single place that "plugs in" concrete choices. This dependency inversion makes the plug-in model actually work!

---

## 🧠 Architecture Decisions & Tradeoffs

Each row represents a real fork in the road, what we picked, why it wins for this project's goals, and what would have to change to pick differently.

| Decision | Chosen | Why it wins here | Alternative |
|---|---|---|---|
| **Core data structure** | `unordered_map` + intrusive list | O(1) lookup, move-to-front, and evict without extra allocation per list node. | Hand-rolled hashmap (adds bugs for zero gain). |
| **Concurrency model** | Sharded locks (`ShardedCache`) | Real parallelism across cores. Threads touching different shards run simultaneously. | `GlobalLockCache` (wins for *correctness-first bring-up*). |
| **LRU exactness** | Approximate global LRU | Deliberate tradeoff—a global list forces a global lock, defeating sharding. | Exact global LRU (only matters for strict fairness guarantees). |
| **I/O model** | Thread pool, blocking sockets | Simple to reason about and get *correct* under a 1-day build constraint. | `epoll` (wins once connections scale past thousands). |
| **TTL strategy** | Lazy expiration **+** active reaper | Lazy leaks memory for untouched keys; Active wastes CPU if TTLs are rare. Both together = real systems! | N/A — this is the correct answer for any TTL system. |
| **Wire protocol** | Custom TCP text protocol | Persistent connections, no HTTP overhead, direct control over framing. | REST/HTTP (connection-per-request cost, header overhead). |
| **Persistence** | None (in-memory only) | Correctly out of scope for a fast build. | Periodic snapshotting (Redis RDB analog). |

<details>
<summary><b>🔍 A note on thread count (Click to expand)</b></summary>
With blocking sockets, a thread waiting on <code>read()</code> isn't executing. By Little's Law, the right thread count is usually a multiple of core count, not equal to it. This constraint disappears entirely under epoll.
</details>

---

## 🔮 Future Scope

These are deliberately deferred, not forgotten. Each has a clear plug-in point built into the interfaces above!

- **epoll event loop**: Replaces thread-per-connection with a single event-loop thread. Swap point: flip `Config::io_mode` to `EPOLL`.
- **Persistence**: Periodic snapshot to disk, reload on restart (closest analog to Redis RDB).
- **Replication**: Primary syncs writes to a replica node.
- **Consistent hashing**: The natural next step after in-process sharding.
- **MVCC-lite**: Version keys instead of locking, so reads never block writes.

---

## 🛠️ Prerequisites (Linux required)

This project uses POSIX sockets and (later) epoll — Linux-only APIs with no native Windows equivalent. 

> [!WARNING]
> On Windows, everything below must run inside **WSL2**, not in PowerShell, Git Bash, or plain Windows gcc. Keep the repo inside the WSL filesystem (e.g. `~/swiftcache`), not under `/mnt/c/...` which is much slower.

- **Linux or WSL2 Ubuntu**, with:
  - `build-essential` (gcc/g++, make)
  - `cmake` (>= 3.16)
  - `git`

---

## ⚙️ Build & Run

### 1. Grant Execution Permissions (First time only)
```bash
chmod +x scripts/check_setup.sh
chmod +x scripts/build.sh
chmod +x scripts/run_local.sh
```

### 2. Build the Project
```bash
./scripts/check_setup.sh    # verifies build-essential/cmake/git are present
./scripts/build.sh          # builds with AddressSanitizer on by default
```

### 3. Start the Server
```bash
./scripts/run_local.sh      # starts the server on Config::port
```

---

## 🎮 Test Manually

Test manually in the terminal using `nc` (netcat), then type raw commands:

```bash
# 1. Open a connection to the server
nc localhost 9000

# 2. Type your commands directly into the terminal!
SET testkey1 value1 10
GET testkey1
DEL testkey1
```

---

## 📊 Benchmark Results

*(Fill in after Phase 5 — record Config values used, QPS, p50/p95/p99, and the before/after numbers from any tuning pass.)*
