<div align="center">
  <h1>⚡ SwiftCache</h1>
  <p><b>A thread-safe, sharded, concurrent in-memory LRU cache server in C++</b></p>

  [![C++17](https://img.shields.io/badge/C%2B%2B-17-blue.svg)](https://en.cppreference.com/w/cpp/17) [![Linux](https://img.shields.io/badge/Platform-Linux%20%2F%20WSL2-orange)](https://ubuntu.com/) [![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](#) [![Build: CMake](https://img.shields.io/badge/Build-CMake-red)](https://cmake.org/)
</div>

> [!NOTE] 
> SwiftCache speaks a custom TCP protocol. It's essentially a small, understandable Redis—**not** just another REST wrapper around a dictionary. Every design decision here is a documented, defensible systems engineering trade-off.

---

## 🚀 Overview

SwiftCache holds key-value pairs in memory, bounded by a capacity limit. It gracefully evicts the **least-recently-used (LRU)** entry when full, and features optional **per-key TTL expiration**. 

Clients connect over raw TCP and issue commands as persistent, multiplexed connections rather than one-shot HTTP requests. 

**Commands:**
```text
SET key value [ttl_seconds]   →  +OK\r\n
GET key                       →  $value\r\n   or  (nil)\r\n
DEL key                       →  +OK\r\n
```

---

## 🔄 Request Flow — From Client to Cache

This system handles thousands of concurrent requests by sharding the cache. Threads touching different shards **never contend** for locks.

```mermaid
sequenceDiagram
    participant C1 as Client 1
    participant TCP as Linux TCP Stack
    participant MT as Main Thread (accept loop)
    participant W1 as Worker Thread
    participant SC as ShardedCache (16 shards)
    participant S1 as Shard 1 (mutex + LRU)
    participant RP as TTL Reaper (background)

    C1->>TCP: TCP Connect
    TCP->>MT: accept() fd=5
    MT->>W1: push to Shared FD Queue

    C1->>W1: "SET foo bar 10\r\n"
    Note over W1: Stateful parser handles split TCP reads
    W1->>W1: Parse to Command{SET, "foo", "bar", 10}

    W1->>SC: put("foo", "bar", ttl=10s)
    SC->>S1: hash("foo") % 16 == 1, lock shard 1
    S1->>S1: LRU put + set expiry timestamp
    S1-->>W1: +OK
    W1-->>C1: "+OK\r\n"

    Note over RP: Every 1000ms...
    RP->>SC: sweep_expired()
    SC->>S1: lock shard 1, walk list, delete expired
```

---

## ⏱️ Where Does Time Go? (Single Request Breakdown)

For a systems project, we need to know exactly where the latency comes from. Here is the breakdown for a single request:

| Stage | Time | Notes |
|-------|------|-------|
| Hashmap lookup (L1/L2 hit) | 5–15 ns | |
| LRU list reorder (splice) | 10–20 ns | |
| Mutex lock/unlock (uncontended) | 20–30 ns | |
| Memory alloc (new Node) | 50–100 ns | |
| **Total C++ LRU logic** | **~0.1–0.3 µs** | Almost never the bottleneck |
| Syscall overhead (read/write) | 200–300 ns | Kernel mode switch |
| Context switch | 1.5–3.0 µs | OS pausing one thread |
| Thread blocking (lock contention) | 3–5 µs | Waiting for held shard lock |
| **TCP loopback RTT** | **20–50 µs** | Full Linux TCP stack traversal |
| **p50 measured latency** | **~0.4 ms** | 99%+ is kernel/network, not LRU |

> [!TIP]
> **The takeaway:** The LRU C++ logic is < 0.5 µs. Over 99% of measured loopback latency is the Linux TCP stack. This is why nanosecond-range lock optimization matters at scale — it keeps the server-side overhead near zero so the network is the only bottleneck.

---

## 🧠 Architecture Decisions & Tradeoffs

Each row represents a real fork in the road, what we picked, why it wins for this project's goals, and what would have to change to pick differently.

| Decision | Chosen | Why it wins here | Alternative |
|---|---|---|---|
| **Core data structure** | `unordered_map` + intrusive list | O(1) lookup, move-to-front, and evict without extra allocation per list node. | Hand-rolled hashmap (adds bugs for zero gain). |
| **Concurrency model** | Sharded locks (`ShardedCache`) | Real parallelism across cores. Threads touching different shards run simultaneously. | `GlobalLockCache` (wins for *correctness-first bring-up*). |
| **LRU exactness** | Approximate global LRU | Deliberate tradeoff—a global list forces a global lock, defeating sharding. | Exact global LRU (only matters for strict fairness guarantees). |
| **I/O model** | Thread pool, blocking sockets | Simple to reason about and get *correct* under a fast build constraint. | `epoll` (wins once connections scale past thousands). |
| **TTL strategy** | Lazy expiration **+** active reaper | Lazy leaks memory for untouched keys; Active wastes CPU if TTLs are rare. Both together = real systems! | N/A — this is the correct answer for any TTL system. |
| **Wire protocol** | Custom TCP text protocol | Persistent connections, no HTTP overhead, direct control over framing. | REST/HTTP (connection-per-request cost, header overhead). |

<details>
<summary><b>🔍 A note on thread count (Click to expand)</b></summary>
With blocking sockets, a thread waiting on <code>read()</code> isn't executing. By Little's Law, the right thread count is usually a multiple of core count, not equal to it. This constraint disappears entirely under epoll.
</details>

---

## 📂 Directory Structure

Here is how the project is organized. Every layer only depends on the interfaces of the layer below it, never on a concrete class.

```text
swiftcache/
├── config/config.h          — THE DECISIONS BLOCK. Flip one value here to change architecture.
├── src/
│   ├── core/                — Cache engine (LRU logic, Node structure).
│   ├── concurrency/         — Thread-safety wrappers (ShardedCache).
│   ├── ttl/                 — Background expiry sweep thread.
│   ├── protocol/            — Wire format, decoupled from cache and transport.
│   ├── io/                  — Transport layer (ThreadPoolServer, EpollServer).
│   └── main.cpp             — Composition root: wires the concrete implementations.
├── tools/benchmark/         — Standalone load generator.
├── tests/                   — Unit + concurrency tests, one file per layer.
├── scripts/                 — Build, run, and benchmark automation.
└── docs/                    — Extensive documentation, architecture deep dives, and guides.
```

> [!IMPORTANT]
> `main.cpp` is the single place that "plugs in" concrete choices. This dependency inversion makes the plug-in model actually work!

---

## 🛠️ Prerequisites & Build

This project uses POSIX sockets and (later) epoll — Linux-only APIs with no native Windows equivalent.

> [!WARNING]
> On Windows, everything below must run inside **WSL2**, not in PowerShell, Git Bash, or plain Windows gcc. Keep the repo inside the WSL filesystem (e.g. `~/swiftcache`), not under `/mnt/c/...` which is much slower.

### Language versions
| Language | Version | Why |
|----------|---------|-----|
| **C++** | **C++17** | `if constexpr`, structured bindings, `std::optional`. Set in `CMakeLists.txt` via `CMAKE_CXX_STANDARD=17`. |
| **Python** | **3.8+** | f-strings, `typing`, used **only** for benchmark graph generation (`results/graphs/plot_results.py`). Not needed to build or run the cache server. |

### 1. Install Required Packages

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

### 2. Build the Project
```bash
chmod +x scripts/*.sh
./scripts/check_setup.sh
./scripts/build.sh          # builds with AddressSanitizer on by default (for dev/testing)
```

### 3. Start the Server
```bash
./scripts/run_local.sh      # starts the server on port 9000
```

---

## 🎮 Quick Test — Talk to It Manually

Test manually in the terminal using `nc` (netcat), then type raw commands:

```bash
# 1. Open a connection to the server (with -C for proper \r\n line endings)
nc -C localhost 9000

# 2. Type your commands directly into the terminal!
SET session:user42 "{\"name\":\"Aditya\"}" 30
GET session:user42
DEL session:user42
```

---

## 📊 Benchmark Suite

The full benchmark suite runs 5 phases (see [docs/benchmarking/guide.md](docs/benchmarking/guide.md)):

| Phase | What it measures |
|-------|-----------------|
| **A** | Steady-state baseline (16 shards, 64 conn, 95% GET) |
| **B** | Shard scaling (1 → 4 → 16 → 64 shards) — finds optimal shard count |
| **C** | Saturation curve (16 → 512 connections) — finds server capacity limit |
| **D** | Workload patterns (write-heavy, TTL storm) at optimal config |
| **E** | Headline numbers at optimal config + 95% GET |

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
```text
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

**Key methodology principles:**
- Report **p50/p95/p99**, never averages (averages hide tail latency).
- **Zipfian key distribution** (top 10% keys get 80% of traffic — matches real workloads).
- **Closed-loop load generator** (server is always the bottleneck, not the client).
- **Median of 3 runs** (robust against OS interference from a single noisy run).

---

## 📚 Documentation

The `docs/` folder contains extensive reading material for anyone looking to deeply understand the architecture, trade-offs, and benchmarking methodology:

- [**SwiftCache Deep Dive**](docs/swiftcache_deep_dive.md) — High-level architecture and how the components interact.
- [**Architecture: Epoll vs Thread Pool**](docs/ARCHITECTURE_EPOLL.md) — Detailed look at the I/O layer and future plans for event loops.
- [**Benchmarking Guide**](docs/benchmarking/guide.md) — How the 5-phase benchmark suite works.
- [**Benchmarking Strategy**](docs/benchmarking/strategy.md) — Explanation of the different load profiles (Steady State, Write Storm, TTL Storm).
- [**Benchmarking Setup & Reasons**](docs/benchmarking/setup_and_methodology.md) — Hardware environment, parameters, and methodology.
- [**Benchmarking Q&A**](docs/benchmarking/qna.md) — Anticipated questions about our design choices and benchmark validity.

---

## 🔮 Future Scope

These are deliberately deferred, not forgotten. Each has a clear plug-in point built into the interfaces above!

- **epoll event loop**: Replaces thread-per-connection with a single event-loop thread. Swap point: flip `Config::io_mode` to `EPOLL`.
- **Persistence**: Periodic snapshot to disk, reload on restart (closest analog to Redis RDB).
- **Replication**: Primary syncs writes to a replica node.
- **Consistent hashing**: The natural next step after in-process sharding.
- **MVCC-lite**: Version keys instead of locking, so reads never block writes.
- **Adjusting shard size by monitoring**: We would monitor the traffic on different shard and will get to know the appropriate size for the shard for improving performance.