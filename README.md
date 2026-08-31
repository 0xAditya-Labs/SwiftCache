# SwiftCache

A thread-safe, concurrent, in-memory LRU cache server in C++, speaking a custom TCP protocol — a small, understandable Redis, not a REST wrapper around a dict.

---

## Overview

SwiftCache holds key-value pairs in memory, bounded by a capacity limit, evicting the least-recently-used entry when full, with optional per-key TTL expiration. Clients connect over raw TCP and issue commands as persistent, multiplexed connections — not one-shot HTTP requests.

---

## Input & Output

**Input** — one command per line, over an open TCP connection:
```
SET key value ttl_seconds     # ttl_seconds optional; omit or 0 = no expiry
GET key
DEL key
```

**Output** — one response per command, on the same connection:
```
+OK\r\n                  # SET / DEL success
$<value>\r\n             # GET hit
(nil)\r\n                # GET miss / expired
-ERR <message>\r\n        # malformed command
```

**Connection model:** persistent and multiplexed. One client can send many commands over one connection; many clients connect concurrently. This is what forces real concurrency handling — see Architecture Decisions below.

---

## Directory Structure

```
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
│   └── main.cpp             — composition root: reads config/config.h, wires the concrete
│                               implementations together. The ONLY file that should need
│                               editing to add a brand-new architecture option.
├── tools/benchmark/load_client.cpp  — standalone load generator (Phase 5), decoupled from the server
├── tests/                   — unit + concurrency tests, one file per layer
├── scripts/                 — build.sh, run_local.sh
└── docs/                    — (empty; drop protocol/architecture notes here as they grow)
```

**Why this shape:** every layer (core, concurrency, protocol, io) only depends on the interfaces of the layer below it, never on a concrete class. `main.cpp` is the single place that "plugs in" concrete choices. This is dependency inversion applied on purpose — it's what makes the plug-in model below actually work instead of being a nice idea that breaks the first time someone tries to swap something.

---

## Architecture Decisions & Tradeoffs

Each row: the real fork in the road, what we picked, and why it wins for this project's goals — plus what would have to change to pick differently.

| Decision | Chosen | Why it wins here | Alternative & when it would win instead |
|---|---|---|---|
| **Core data structure** | `std::unordered_map<Key, Node*>` + custom intrusive doubly-linked list | O(1) lookup, O(1) move-to-front, O(1) evict — with no extra allocation per list node (pointers live on the Node itself). One map, not two — no redundant state to keep in sync. | A hand-rolled hashmap would add bug surface (hashing, collision handling, resizing) for zero real gain since STL's map is already correct and fast — not worth it here. |
| **Concurrency model** | Sharded locks (`ShardedCache`, N independent locked LRU instances) | Real parallelism across cores — two threads touching two different shards genuinely run at the same instant on multi-core hardware. This is the entire reason sharding raises throughput over one global lock. | `GlobalLockCache` wins for *correctness-first bring-up* — build and benchmark it first, always, before enabling sharding, so you have a real "before" number. |
| **LRU exactness under sharding** | Approximate global LRU (each shard evicts its own least-recently-used independently) | Accepted, deliberate tradeoff — the alternative (one global list) would force a global lock for every list mutation, defeating the entire point of sharding. | Exact global LRU only matters if eviction *precision* is the product requirement (e.g. a strict fairness guarantee) — not the case for a cache. |
| **I/O model** | Thread pool, blocking sockets | Simple to reason about and get *correct* under a 1-day build constraint; thread count tuned above core count specifically because blocking `read()` leaves cores idle during I/O-wait (see Concurrency Model note below). | epoll wins once connection count scales past thousands — see Future Scope. Same `IServer` interface either way, so this is a config flip, not a rewrite. |
| **TTL strategy** | Lazy expiration (check on access) **and** an active reaper thread | Lazy-only leaks memory for keys nobody ever accesses again post-expiry. Active-only wastes CPU scanning when TTLs are rare. Both together is what real systems (Redis) do, for the same reason. | N/A — this is the correct answer for any TTL system, not really a tradeoff to relitigate. |
| **Wire protocol** | Custom TCP text protocol (RESP-inspired) | This is what makes it a systems project instead of a web project — persistent connections, no per-request HTTP overhead, direct control over framing. | A REST/HTTP layer would be strictly worse here: connection-per-request cost, header parsing overhead, and it would hide the exact mechanics (partial reads, framing) that are the point of the exercise. |
| **Persistence** | None (in-memory only) | Correctly out of scope for a 1-day build — adding it half-built would be worse than not having it. | Periodic snapshotting is the natural next step — see Future Scope. |

### A note on thread count (Concurrency Model, expanded)
With blocking sockets, a thread waiting on `read()` isn't executing — the core it would have used sits idle unless another thread takes over. By Little's Law (`threads needed ≈ target throughput × average latency`), the right count is usually a multiple of core count, not equal to it, and is found empirically (benchmark 1x/2x/4x core count, pick the best QPS/p99). This constraint disappears entirely under epoll, where no thread blocks on I/O — see Future Scope.

---

## Future Scope

These are deliberately deferred, not forgotten — each has a clear plug-in point already built into the interfaces above, so none of them require a rewrite when their time comes:

- **epoll event loop** (`src/io/epoll_server.*`) — replaces thread-per-connection with a single event-loop thread multiplexing thousands of sockets via `epoll_wait`. Removes the C10K ceiling of the thread-pool model entirely. Swap point: flip `Config::io_mode` to `EPOLL` — `main.cpp` needs zero changes, since both servers implement `IServer`.
- **Persistence** (periodic snapshot to disk, reload on restart) — closest analog to Redis's RDB. Would live as a new method on `ICache` or a decorator wrapping any existing implementation; doesn't require touching `protocol/` or `io/`.
- **Replication** (primary syncs writes to a replica node) — the first real step into distributed-systems territory; turns this from "a cache" into "a small distributed system."
- **Consistent hashing across multiple machines** — the natural next step after in-process sharding; same `shard_for()` concept, generalized past one process.
- **MVCC-lite** (version keys instead of locking, so reads never block writes) — would ship as a third `ICache` implementation alongside `GlobalLockCache`/`ShardedCache`, directly paralleling how real databases handle concurrency control (2PL vs MVCC) — a strong explicit link if this project needs to speak to DBMS concepts.

---

## Prerequisites — Linux required (WSL2 on Windows)

This project uses POSIX sockets and (later) epoll — Linux-only APIs with no
native Windows equivalent. On Windows, everything below must run inside
**WSL2** (a real Linux environment Windows hosts), not in PowerShell/Git
Bash/plain Windows gcc.

- **Linux or WSL2 Ubuntu**, with:
  - `build-essential` (gcc/g++, make)
  - `cmake` (>= 3.16)
  - `git`

- **Keep the repo inside the WSL filesystem** (e.g. `~/swiftcache`), not
  under `/mnt/c/...` — the Windows-drive mount is noticeably slower for
  compiling.
- Point terminal at the WSL/Ubuntu profile before running any
  script here, not PowerShell or Git Bash.

### Running the Server Locally

Before starting the server for the first time, you must grant execution permissions to the startup script:

```bash
# 1. Make the script executable
chmod +x scripts/check_setup.sh
chmod +x scripts/build.sh
chmod +x scripts/run_local.sh
```
 chmod stands for "change mode" (file permissions), and +x means "add executable permission". Earlier we talked about how Linux doesn't care if a file ends in .exe or .sh. Linux only allows a file to run as a program if its hidden "executable switch" is flipped ON. Running chmod +x scripts/run_local.sh literally just flips that switch on for that specific file.
# 2. Start the local server [After building as shown below]
./scripts/run_local.sh
```

## Build & Run

```bash
./scripts/check_setup.sh    # verifies build-essential/cmake/git are present
./scripts/build.sh          # builds with AddressSanitizer on by default
./scripts/run_local.sh      # starts the server on Config::port
```

## client/user command to send the request:
Test manually in terminal: `nc localhost 9000`, then type a raw command by hand 
For Example:
```
nc localhost 9000
SET testkey1 value1 10
GET testkey1
DEL testkey1
```

## Benchmark Results

_(Fill in after Phase 5 — record Config values used, QPS, p50/p95/p99, and the before/after numbers from any tuning pass.)_
