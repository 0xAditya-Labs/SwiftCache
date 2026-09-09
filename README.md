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
└── docs/                    — Extensive documentation, architecture deep dives, and benchmarking guides.
```

> [!IMPORTANT]
> `main.cpp` is the single place that "plugs in" concrete choices. This dependency inversion makes the plug-in model actually work!

---

## 📚 Documentation

The `docs/` folder contains extensive reading material for anyone looking to deeply understand the architecture, trade-offs, and benchmarking methodology:

- [**SwiftCache Deep Dive**](docs/swiftcache_deep_dive.md) — High-level architecture and how the components interact.
- [**Architecture: Epoll vs Thread Pool**](docs/ARCHITECTURE_EPOLL.md) — Detailed look at the I/O layer and future plans for event loops.
- [**Benchmarking Guide**](docs/BENCHMARKING_COMPLETE_GUIDE.md) — How the 5-phase benchmark suite works.
- [**Benchmarking Strategy**](docs/BENCHMARKING_STRATEGY.md) — Explanation of the different load profiles (Steady State, Write Storm, TTL Storm).
- [**Benchmarking Setup & Reasons**](docs/BENCHMARKING_SETUP_AND_REASONS.md) — Hardware environment, parameters, and methodology.
- [**Benchmarking Q&A**](docs/BENCHMARKING_QNA.md) — Anticipated questions about our design choices and benchmark validity.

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

### Language versions
| Language | Version | Why |
|----------|---------|-----|
| **C++** | **C++17** | `if constexpr`, structured bindings, `std::optional`. Set in `CMakeLists.txt` via `CMAKE_CXX_STANDARD=17`. |
| **Python** | **3.8+** | f-strings, `typing`, used **only** for benchmark graph generation (`results/graphs/plot_results.py`). Not needed to build or run the cache server. |

### Required packages

**C++ build (required for the cache server):**
```bash
sudo apt install build-essential cmake git
```

**Python (required only for benchmark graphs — NOT for the cache server):**
```bash
sudo apt install python3 python3-pip python3-venv
```

> [!NOTE]
> On a fresh Ubuntu install, **`pip` is NOT bundled with `python3`** — it is a separate package (`python3-pip`) and must be installed explicitly. Same for `python3-venv`. The `scripts/check_setup.sh` will detect and tell you exactly what is missing.

**One-command install for a fresh Ubuntu / WSL2 machine:**
```bash
sudo apt update && sudo apt install -y \
  build-essential cmake git \
  python3 python3-pip python3-venv \
  util-linux    # provides taskset (optional, used for benchmark CPU pinning)
```

**Optional:**
- `taskset` (from `util-linux`) — pins server and benchmark client to separate CPU cores during benchmarking to reduce noise. The benchmark script runs without it but will warn you.

---

## ⚙️ Build & Run

### 1. Grant Execution Permissions (First time only)
```bash
chmod +x scripts/check_setup.sh
chmod +x scripts/build.sh
chmod +x scripts/run_local.sh
chmod +x scripts/end_to_end_benchmark.sh
```

### 2. Verify your environment
```bash
./scripts/check_setup.sh
# Checks: g++, cmake, git, python3 (>=3.8), pip3, python3-venv, taskset
# Prints a clear MISSING/OK status for each tool with install commands.
```

### 3. Build the Project
```bash
./scripts/build.sh          # builds with AddressSanitizer on by default (for dev/testing)
```

### 4. Start the Server
```bash
./scripts/run_local.sh      # starts the server on Config::port (default: 9000)
```

---

## 🎮 Test Manually

Test manually in the terminal using `nc` (netcat), then type raw commands:

```bash
# 1. Open a connection to the server (with -C for CRLF line endings)
nc -C localhost 9000

# 2. Type your commands directly into the terminal!
SET testkey1 value1 10
GET testkey1
DEL testkey1
```

What -C does in above command:
  -C tells nc: "Whenever the user presses Enter, automatically send \r\n instead of just \n."

---

## 📊 Benchmark

The full benchmark suite runs 5 phases (see [`docs/BENCHMARKING_COMPLETE_GUIDE.md`](docs/BENCHMARKING_COMPLETE_GUIDE.md)):

| Phase | What it measures |
|-------|-----------------|
| A | Steady-state baseline (16 shards, 64 conn, 95% GET) |
| B | Shard scaling (1 → 4 → 16 → 64 shards) — finds optimal shard count |
| C | Saturation curve (16 → 512 connections) — finds server capacity limit |
| D | Workload patterns (write-heavy, TTL storm) at optimal config |
| E | Headline numbers at optimal config + 95% GET |

**Run the full benchmark:**
```bash
./scripts/end_to_end_benchmark.sh
```

The script will automatically:
1. Create a Python virtual environment at `.venv/` (first run only)
2. Install `matplotlib` and `numpy` from `requirements.txt` into `.venv/`
3. Build the server and bench client (ASan OFF for accurate QPS numbers)
4. Run all 5 phases (each config × 3 runs, median taken)
5. Generate 3 charts (PNG) and a full markdown report

**Outputs:**
```
results/raw_results.json         — all raw numbers (machine-readable)
results/graphs/shard_scaling.png
results/graphs/saturation_curve.png
results/graphs/workload_comparison.png
results/benchmark_report.md      — auto-generated human-readable report
```

> [!NOTE]
> The `results/` directory and `.venv/` are gitignored — they are generated output and machine-specific. Run the script on your machine to reproduce.

### Benchmark Results

*(Run `./scripts/end_to_end_benchmark.sh` to populate. Results will appear in `results/benchmark_report.md`.)*

---
