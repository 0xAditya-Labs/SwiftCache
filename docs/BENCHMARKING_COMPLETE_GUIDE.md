# SwiftCache — Complete Benchmarking Guide

> **Who this is for:** Anyone (junior or senior engineer) who wants to understand exactly how SwiftCache is benchmarked, why each decision was made, and how to reproduce or extend the results. Read top to bottom — sections build on each other.

---

## Table of Contents

1. [Philosophy: What Are We Actually Measuring?](#1-philosophy-what-are-we-actually-measuring)
2. [Hardware and Environment](#2-hardware-and-environment)
3. [What We Built: The Two-Binary Architecture](#3-what-we-built-the-two-binary-architecture)
4. [How Requests Are Generated: Zipfian + Bernoulli](#4-how-requests-are-generated-zipfian--bernoulli)
5. [Warmup and Measurement Window](#5-warmup-and-measurement-window)
6. [Process Isolation and CPU Priority](#6-process-isolation-and-cpu-priority)
7. [The Experiment Sequence (Chronological)](#7-the-experiment-sequence-chronological)
8. [Auto-Detecting the Optimal Configuration](#8-auto-detecting-the-optimal-configuration)
9. [Graph Generation](#9-graph-generation)
10. [Final Report Structure](#10-final-report-structure)
11. [Assumptions](#11-assumptions)
12. [Limitations](#12-limitations)
13. [Out of Scope](#13-out-of-scope)
14. [Command Reference](#14-command-reference)

---

## 1. Philosophy: What Are We Actually Measuring?

### What we are NOT trying to do

> "SwiftCache is faster than Redis."

That statement is not defensible. Redis represents decades of engineering, has an optimized event-driven architecture, and has been production-hardened by millions of deployments. Making that claim without an extremely controlled comparison across identical hardware, OS versions, kernel parameters, and workloads is meaningless.

### What we ARE trying to do

Answer four concrete engineering questions with empirical evidence:

1. **Does sharding reduce lock contention and improve throughput?** And where does it stop helping?
2. **At what connection count does the server saturate?** What does saturation look like in the data?
3. **How does the server degrade under overload?** Graceful slowdown or cliff?
4. **How do different workload patterns affect performance?** Read-heavy vs write-heavy vs TTL churn?

Every decision in this benchmarking setup exists to answer these questions as cleanly as possible.

---

## 2. Hardware and Environment

### Test Machine

| Field | Value |
|---|---|
| CPU | AMD Ryzen 5 6600H |
| Physical cores | 6 |
| Logical threads | 12 (SMT / Hyper-Threading) |
| L3 Cache | 16 MB |
| OS | WSL2 (Ubuntu 22.04) on Windows |
| Kernel | Real Linux kernel via Hyper-V |

### Server Configuration (`config/config.h`)

| Parameter | Value | Reason |
|---|---|---|
| `IO_MODEL` | `THREAD_POOL` | Simpler to reason about; easier to profile |
| `LOCK_GRANULARITY` | `SHARDED` | Primary design under test |
| `NUM_SHARDS` | 16 (default, varied in Phase B) | Central benchmark variable |
| `THREAD_COUNT` | 4x CPU cores | Matches thread pool to hardware parallelism |
| `CAPACITY` | 500,000 keys | Large enough for real memory pressure and LRU evictions |

### Why WSL2 is acceptable for this benchmark

WSL2 runs a real Linux kernel through Microsoft's Hyper-V hypervisor. The TCP stack, threading primitives (`pthread`), and scheduler are genuine Linux — not emulated.

The loopback interface (`127.0.0.1`) never touches physical hardware, so Wi-Fi or NIC bottlenecks do not affect results. This benchmark measures **server-side CPU behavior, locking, and sharding** — for that purpose, WSL2 is perfectly valid.

The important caveat: absolute QPS numbers would be higher on bare-metal Linux. However, the **relative comparisons** (e.g., 1 shard vs 16 shards) remain valid because the same overhead applies to all configurations equally.

---

## 3. What We Built: The Two-Binary Architecture

The benchmark consists of two completely independent processes:

```
+------------------------------------------------------------------+
|  Same laptop                                                      |
|                                                                   |
|  +--------------------------+   TCP    +----------------------+   |
|  |  swiftcache_server       |<-------->|  swiftcache_bench    |   |
|  |  Cores 0-3               | loopback |  Cores 4-5           |   |
|  |  Priority: renice -20    |          |  Priority: normal    |   |
|  +--------------------------+          +----------------------+   |
+------------------------------------------------------------------+
```

**Why separate processes?**
If the load generator and server share the same process, they share the same thread pool and memory allocator. You cannot tell whether a slowdown is in the server or the generator. Separate processes with separate core pinning give clean attribution.

**Why does `swiftcache_bench` not include any server headers?**
Because a real client in production has no knowledge of server internals. The benchmark is a pure TCP client that only speaks the wire protocol. This is exactly how an interviewer or production user would assume the client works.

**Why does the server get higher CPU priority?**
We want to measure the server under maximum favorable conditions. If the OS preempts the server mid-lock-hold, we get noise, not signal. See Section 6 for the full explanation.

---

## 4. How Requests Are Generated: Zipfian + Bernoulli

Every request requires two independent decisions: which operation to perform, and which key to use.

### Decision 1 — Which operation? (Bernoulli Process)

A single random draw per request determines whether it is a GET or SET:

```cpp
std::mt19937 rng(std::random_device{}());
std::bernoulli_distribution is_get(get_ratio / 100.0);

// Per request:
if (is_get(rng)) {
    send_get(key);
} else {
    send_set(key, random_value());
}
```

**Why Bernoulli and not a fixed cycle like `[GET, GET, GET, SET]`?**

A fixed cycle creates artificial burst patterns. With a 4:1 GET:SET cycle, every 5th request is a SET — creating a periodic write spike that repeats indefinitely. With Bernoulli, each request is statistically independent. Over a large number of requests, it converges to the configured ratio, but without any periodicity. This is called a **memoryless process** — the next request does not depend on the last.

### Decision 2 — Which key? (Zipfian Distribution)

We have a key space of K keys (default: 1,000,000). The probability of accessing key `k` (ranked by popularity, 1 = most popular) follows a **power law**:

```
P(k) = (1 / k^alpha) / sum(1 / i^alpha for i in 1..K)
where alpha = 0.99
```

In plain English: the most popular key is accessed ~99x more often than the 100th most popular key. The top 10% of keys receive approximately 80% of all traffic.

**Why Zipfian and not uniform or normal distribution?**

| Distribution | What it models | The problem |
|---|---|---|
| Uniform | Every key equally likely | No hot keys — unrealistically good for caches. Inflates QPS. Hides real eviction and contention patterns. |
| Normal (bell curve) | Keys cluster around a mean | Better than uniform, but real cache access counts follow a power law, not a bell curve. |
| **Zipfian (power law)** | A small % of keys get most traffic | **This is what real systems see.** Redis, Memcached, and all major production cache benchmarks use Zipfian. |

**Implementation note:** `ZipfSampler` generates a cumulative probability lookup table at construction time (O(K) once). Each `next()` call is O(log K) via binary search — cheap enough to not meaningfully affect benchmark latency measurements.

### The combined flow per request

```
Step 1: Bernoulli draw          => GET or SET (e.g., 95% chance of GET)
Step 2: ZipfSampler.next()      => key index from power-law distribution (e.g., 4271)
Step 3: Format key string       => "key_4271"
Step 4: If SET, generate value  => random 32-char alphanumeric string
Step 5: Record start time       => steady_clock::now()
Step 6: Write to TCP socket     => "GET key_4271\r\n"
Step 7: Read response           => "$some_value\r\n" or "(nil)\r\n"
Step 8: Record end time         => steady_clock::now()
Step 9: Save latency            => (end - start) in microseconds
```

---

## 5. Warmup and Measurement Window

### Why discard the first few seconds?

Even in compiled C++, the first few seconds of a benchmark are not representative of steady-state performance. Several effects cause early measurements to be artificially slow:

| Effect | What happens |
|---|---|
| TCP connection establishment | SYN/SYN-ACK/ACK handshakes for all N connections |
| `unordered_map` rehashing | As the cache fills, the map reallocates and rehashes internally |
| Page faults | Physical memory pages are mapped lazily by the OS on first access |
| Cold CPU caches | L1/L2 caches are empty; first accesses go all the way to RAM |
| OS scheduling settling | The scheduler takes a moment to stabilize onto assigned cores |

If you include this warm-up period in your statistics, your p99 latency will be artificially inflated and your QPS will appear lower than steady state. Discarding it gives cleaner, more representative numbers.

### Configuration

```
Total benchmark duration: 35 seconds
+----------------------------------------------------------+
| 0s ------5s | 5s ----------------------------------------35s |
|   WARMUP    |              MEASUREMENT                        |
|  (discarded)|          (30 seconds, reported)                 |
+----------------------------------------------------------+
```

### Three runs, take the median

Each experiment configuration is run **3 times**. The script takes the **median QPS** across the 3 runs. This protects against:

- One-off Windows/WSL2 background tasks spiking the CPU mid-run
- Antivirus scans, Windows Update activity, or other OS interruptions
- Random kernel scheduler interference

The median is more robust than the mean for this purpose — one very bad run (e.g., QPS=20,000 when normal is 45,000) does not skew the reported result.

---

## 6. Process Isolation and CPU Priority

This section is critical for understanding why the benchmark numbers are trustworthy.

### Core pinning with `taskset`

```bash
# Server gets dedicated physical cores 0, 1, 2, 3
taskset -c 0-3 ./build/swiftcache_server

# Benchmark client gets dedicated physical cores 4, 5
taskset -c 4-5 ./build/swiftcache_bench [args]
```

**What `taskset -c 0-3` does:** It sets the CPU affinity mask for the process in the Linux kernel. The process will only ever be scheduled on cores 0, 1, 2, and 3 for its entire lifetime. It will never migrate to cores 4 or 5, and vice versa.

**Is this the same as two independent machines?** No. Server and client still share:
- The memory bus (both access RAM through the same controller)
- L3 cache (partially — different physical cores, but same L3 slice on Ryzen)
- The kernel (same Linux instance handles both)
- The WSL2 Hyper-V hypervisor layer

However, for measuring server-side CPU behavior — lock contention, thread scaling, scheduler pressure — this level of isolation is sufficient and makes results reproducible. The important thing is that the client cannot steal CPU cycles from the server's assigned cores.

### Process priority with `renice` — NOT round-robin, NOT real-time

```bash
sudo renice -n -20 -p $SERVER_PID
```

**What this does:** Changes the server process's `nice` value from 0 (system default) to -20 (maximum within the CFS scheduler). Understanding what this actually means requires understanding Linux scheduling:

**Linux uses CFS (Completely Fair Scheduler)**, not round-robin and not real-time preemption.

CFS assigns each process a **weight** based on its nice value using this formula:
```
weight = 1024 / (1.25 ^ nice_value)
```

With `renice -20` on the server and all other processes at nice 0:

| Process | Nice value | Weight | CPU share |
|---|---|---|---|
| `swiftcache_server` | -20 | ~88,761 | 88,761 / 89,785 = **~98.9%** |
| Everything else combined | ~0 | ~1,024 | 1,024 / 89,785 = **~1.1%** |

**Key point: the server gets ~99% of CPU time on its assigned cores, but NOT 100%.** The kernel, interrupt handlers, and your shell still get their small slice. The system remains stable and fully recoverable at all times.

**Concrete example with three processes:**

Suppose cores 0-3 have: server (nice -20), kernel interrupt handler (effectively highest), and one background system process (nice 0).

```
Time slice allocation on core 0 (1 second total):
  Server (nice -20, weight 88761):     ~0.989 seconds
  System process (nice 0, weight 1024): ~0.011 seconds
  Kernel interrupts:                   microseconds, preempts everything briefly
```

The server runs almost continuously, but the system doesn't lock up.

**What about round-robin?**
Round-robin gives *equal* time slices to all processes *at the same priority level*. CFS is different — it gives proportionally more time to higher-weight processes. Within the same nice value, CFS does approximate fair sharing (which looks like round-robin with equal slice sizes), but across different nice values it scales by weight.

**What if we used `chrt -f 99` instead (real-time)?**
`chrt -f 99` sets `SCHED_FIFO` scheduling class. A SCHED_FIFO process preempts ALL normal CFS processes and only yields for hardware interrupts. If the process goes into an infinite loop, it will lock your system. We deliberately do NOT use this — `renice -20` within CFS is the safe option that achieves ~99% CPU without any risk.

### Safe cleanup with `trap`

```bash
trap "kill $SERVER_PID 2>/dev/null; echo 'Cleanup complete, priority restored.'" EXIT
```

**What `trap ... EXIT` does:** Registers a shell function that runs automatically when the script exits — for *any* reason. This includes:
- Normal script completion
- Ctrl+C (SIGINT)
- `kill` from another terminal (SIGTERM)
- A command failing and the script erroring out

This guarantees no orphaned server processes and that CPU priority returns to normal even if you interrupt the benchmark midway.

---

## 7. The Experiment Sequence (Chronological)

The order follows a deliberate progression: **establish a reference** => **understand the architecture** => **find the limits** => **understand workload patterns**.

This order matters because each phase informs the next. You cannot meaningfully compare workloads (Phase D) until you know the optimal configuration (Phases B and C).

---

### Phase A — Establish Baseline (Reference Point)

**Objective:** Get a single, reproducible reference number for the default configuration. Everything else is measured relative to this.

```
Config: SHARDS=16, CONNECTIONS=64, GET_RATIO=95%, DURATION=35s
```

64 connections and 95% GET represents a typical "steady-state" cache workload (e.g., a web app serving cached user sessions). This is what you'd expect to see in production during normal hours.

---

### Phase B — Shard Scaling Experiment

**Objective:** Prove empirically that sharding reduces lock contention, and find where sharding stops helping.

**What we vary:** Only `NUM_SHARDS`. All other parameters are frozen.

```
CONNECTIONS=64, GET_RATIO=95%, DURATION=35s
SHARDS tested: 1 => 4 => 16 => 64
```

The script automatically patches `NUM_SHARDS` in `config/config.h` and rebuilds the server for each configuration. `config.h` is compile-time — there's no runtime flag, so a rebuild is required.

**What we expect to see:**

```
QPS
 |              * (plateau or slight drop)
 |           *
 |        *
 |     *
 |  *
 +----------------------------> Shard count
    1    4    16    64
```

QPS grows as shards increase (more threads can acquire different locks in parallel), then plateaus (other bottlenecks — context switching overhead, cache line contention on the hash — dominate). The shard count with the highest QPS is saved as `OPTIMAL_SHARDS`.

---

### Phase C — Saturation Curve

**Objective:** Find the point where adding more connections stops helping (saturation) and starts hurting (overload).

**What we vary:** Only connection count. Use `OPTIMAL_SHARDS` from Phase B.

```
SHARDS=OPTIMAL_SHARDS, GET_RATIO=50%, DURATION=35s
CONNECTIONS tested: 16 => 32 => 64 => 128 => 256 => 512
```

**Why 50% GET here?** A balanced 50/50 workload stresses both read and write paths equally, giving the most honest saturation point. A 95% GET workload would delay saturation because reads contend less (the lock is held for less time).

**What we expect to see:**

```
QPS           p99 latency
 |  * * *               |                 * *
 |*                     |             *
 |                      |          *
 |                      |       *
 |                      |    *
 |                      | *
 +--------> connections  +--------> connections
  16 32 64 128 256 512    16 32 64 128 256 512
```

QPS plateaus while p99 shoots upward — this is the saturation signature. We continue pushing to 512 even past saturation to observe the degradation curve: does the server fail gracefully (slow responses) or catastrophically (connection refused, crashes)?

The script detects the saturation point as the first connection count where `p99 > 5 * p50`. The connection count *just before* this threshold becomes `OPTIMAL_CONNECTIONS`.

---

### Phase D — Workload Mix Experiments (At Optimal Config)

**Objective:** Compare behavior across different real-world access patterns.

**Config:** `SHARDS=OPTIMAL_SHARDS, CONNECTIONS=OPTIMAL_CONNECTIONS`

**Why use the optimal config here?** This is the key insight. We want to compare workloads at the server's *best stable configuration*, not at arbitrary settings. If write-heavy workload shows lower QPS, it is because writes genuinely contend more under lock — not because we chose a suboptimal shard count. The comparison is meaningful only if the baseline config is fixed at its best.

| Test | GET% | Notes |
|---|---|---|
| Write-Heavy | 20 | 80% SET — stresses LRU eviction and lock contention |
| TTL Storm | 50 | All SETs have TTL=2s — stresses the reaper background thread |

**Write-Heavy:** The cache fills up almost immediately (500,000 capacity, but many unique keys). The LRU evicts on nearly every SET. Each eviction updates both the hash map and the doubly-linked list under the shard lock — this is the maximum contention scenario.

**TTL Storm:** The reaper background thread wakes every second and scans each shard for expired keys. While scanning under shard locks, the main request threads are also trying to acquire those same locks. This tests whether the reaper creates noticeable p99 spikes.

---

### Phase E — Best-Config Baseline (Headline Numbers)

**Objective:** Produce the headline performance number for the README, at the optimal configuration found by the experiments above.

```
Config: SHARDS=OPTIMAL_SHARDS, CONNECTIONS=OPTIMAL_CONNECTIONS, GET_RATIO=95%
```

This is what you put at the top of the README: "SwiftCache achieves X QPS at p99=Y ms under steady-state read-heavy workload on [hardware]." It is comparable to the Phase A baseline, but at the config the data told us is best.

---

### Phase F — Phone Test (Manual, Not Automated)

**Objective:** Validate latency numbers over a real physical network, separating server performance from network effects.

Not automated in the script. From a phone on the same Wi-Fi, run:
```bash
./swiftcache_bench --host <laptop-LAN-IP> --port 7379 --connections 1 --duration 30 --get-ratio 95
```

**Expected result:** Loopback p50 ~0.4ms vs Wi-Fi p50 ~3-8ms.

This dramatic jump is expected and proves a critical point: in production, network transport time (milliseconds) completely dominates server-side processing time (microseconds). Optimizing the LRU logic from 200ns to 100ns gives you almost nothing in real-world terms — the bottleneck is always the network.

---

## 8. Auto-Detecting the Optimal Configuration

The script does not hardcode any "winner." It reads its own JSON output to make data-driven decisions.

### Finding optimal shard count (after Phase B)

```python
# From raw_results.json, pick the shard count with the highest QPS
optimal_shards = max(phase_b_results, key=lambda r: r['qps'])['shards']
```

### Finding the saturation point and optimal connection count (after Phase C)

```python
# Scan results in order of increasing connections
for i, result in enumerate(phase_c_results):
    if result['p99_ms'] > 5.0 * result['p50_ms']:
        saturation_connections = result['connections']
        # Optimal = last stable point BEFORE saturation
        optimal_connections = phase_c_results[i - 1]['connections'] if i > 0 else result['connections']
        break
```

**Why the 5x ratio?** From the guidelines in `BENCHMARKING_SETUP_AND_REASONS.md` (Section 9):

| p99 / p50 ratio | Interpretation |
|---|---|
| < 2x | Relatively healthy tail — likely just noise |
| 2x - 5x | Mild contention or occasional queueing |
| **> 5x** | **Significant queueing has begun — saturation threshold** |
| >> 5x or seconds | System is effectively overloaded |

These are diagnostic patterns, not universal constants. The threshold is configurable via a flag to `end_to_end_benchmark.sh`.

---

## 9. Graph Generation

After all experiments complete, the script invokes:

```bash
python3 results/graphs/plot_results.py results/raw_results.json
```

This reads the JSON file written by the orchestrator and produces three PNG files using `matplotlib`.

### Graph 1: `shard_scaling.png`

Dual-axis chart:
- Left Y-axis (bars): QPS per shard configuration
- Right Y-axis (line): p99 latency per shard configuration
- X-axis: Shard count (1, 4, 16, 64)

Shows where QPS gains plateau and p99 stabilizes. A vertical dashed line marks `OPTIMAL_SHARDS`.

### Graph 2: `saturation_curve.png`

Dual-axis line chart:
- Left Y-axis: QPS vs connection count
- Right Y-axis: p99 latency (ms) vs connection count
- X-axis: Connection count (16, 32, 64, 128, 256, 512)

The saturation point is visually obvious — QPS flattens while p99 shoots upward. A vertical dashed line marks `OPTIMAL_CONNECTIONS`.

### Graph 3: `workload_comparison.png`

Grouped bar chart:
- X-axis: Workload type (Baseline, Write-Heavy, TTL Storm, Best-Config)
- Y-axis: Latency in ms
- Bar groups: p50, p95, p99 per workload

Shows how workload pattern affects the latency distribution. Write-heavy should show elevated p99; TTL storm may show periodic spikes in p99.

All three graphs are embedded into `benchmark_report.md` using markdown image syntax.

---

## 10. Final Report Structure

`results/benchmark_report.md` is entirely auto-generated by the script. Its structure:

```
# SwiftCache Benchmark Report
Generated: <ISO 8601 timestamp>
Git commit: <git rev-parse --short HEAD>

## Environment
  Hardware: Ryzen 5 6600H, 12 logical cores, 16GB RAM
  OS: WSL2 Ubuntu 22.04, Kernel: <uname -r>
  Server config: IO=THREAD_POOL, SHARDS=<default>, THREADS=8, CAPACITY=500000

## Methodology
  3 sentences covering: Zipfian key selection, Bernoulli op mix,
  closed-loop load generator, 35s total (5s warmup + 30s measurement),
  3-run median, taskset core isolation, renice -20 on server.

## Phase A: Steady-State Baseline (Reference)
  Table: Connections | Shards | QPS | p50 | p95 | p99

## Phase B: Shard Scaling
  ![Shard Scaling Chart](graphs/shard_scaling.png)
  Table: Shards | QPS | p99
  => Optimal shard count identified: X

## Phase C: Saturation Curve
  ![Saturation Curve](graphs/saturation_curve.png)
  Table: Connections | QPS | p50 | p95 | p99
  => Saturation point identified at: N connections (p99 exceeded 5x p50)
  => Optimal connection count: M

## Phase D: Workload Experiments (at SHARDS=X, CONNECTIONS=M)
  ![Workload Comparison](graphs/workload_comparison.png)
  Table: Workload | QPS | p50 | p95 | p99

## Phase E: Best-Config Headline Numbers
  Table: Configuration | QPS | p50 | p95 | p99

## Key Findings
  - Sharding improved QPS by X% (1 shard vs OPTIMAL_SHARDS shards)
  - Saturation hit at N connections; p99 went from X ms to Y ms
  - Write-heavy workload reduced QPS by Z% vs read-heavy (LRU lock contention)
  - TTL storm caused W ms increase in p99 (reaper thread competing for shard locks)
  - Loopback p50: ~0.4ms | Real network (Wi-Fi) p50: ~4-8ms [manual test]
```

---

## 11. Assumptions

These are things we assume to be true without explicitly testing. Every benchmark has assumptions — stating them is what separates engineering from guesswork.

1. **WSL2 kernel behaves like native Linux** for our measurement purposes. Hyper-V overhead is present but consistent across all runs, so relative comparisons are valid.

2. **Loopback TCP is the bottleneck-free path.** We are measuring server CPU behavior, not NIC throughput.

3. **Zipfian alpha=0.99 approximates real cache access patterns.** Different applications have different alphas (social media apps may be higher, uniform internal service caches may be lower). 0.99 is a commonly cited default in the literature.

4. **3 runs with median is sufficient.** This works for approximately 10% run-to-run variance. Highly variable or heavily loaded systems might need more runs.

5. **`p99 > 5x p50` is a useful saturation heuristic.** The threshold is configurable. The exact value matters less than consistently applying the same definition across all experiments.

6. **`sed`-and-rebuild correctly changes server behavior.** We assume `config/config.h` is the single compile-time source of truth for `NUM_SHARDS`.

7. **Key space of 1,000,000 with capacity 500,000 ensures evictions.** If key space were smaller than capacity, the cache would never evict, making write-heavy tests unrealistically easy.

---

## 12. Limitations

These are known constraints of the current setup. Stating limitations is not a weakness — it demonstrates that you understand the boundary conditions of your measurements.

1. **Single machine.** Server and client share a CPU, memory bus, and kernel. `taskset` reduces interference but does not eliminate it. A dedicated benchmark server would give cleaner numbers.

2. **WSL2 overhead.** Absolute QPS numbers would be higher on bare-metal Linux. Hyper-V adds ~5-15% overhead on CPU-intensive workloads. Relative comparisons remain valid.

3. **No persistent storage.** Results apply only to in-memory operations. Enabling `PERSISTENCE=SNAPSHOT` would significantly change the numbers.

4. **Single-node only.** SwiftCache is a single-machine cache by design. No distributed benchmarking is performed.

5. **Latency is end-to-end round-trip, not server processing time.** Every latency measurement includes kernel TCP overhead (~20-50µs), context switching, and socket buffering — not just the LRU logic (~0.1-0.3µs). This is intentional — it represents what a real client experiences.

6. **Fixed value size.** All SET commands use 32-character values. Larger values would stress the TCP stack differently and likely change both QPS and latency characteristics.

7. **`renice` requires `sudo`.** Without it, the server runs at normal priority. The script notes this in the report and continues — results are less isolated but still valid.

---

## 13. Out of Scope

The following are explicitly not covered by this benchmark suite:

- Persistence / snapshot performance (`PERSISTENCE=SNAPSHOT` mode)
- Authentication or TLS encryption overhead
- Multi-machine distributed load generation
- AOF / write-ahead log
- Pub/Sub messaging patterns
- Variable value sizes beyond 32-char strings
- Long-running soak testing (24+ hours)
- Memory fragmentation behavior over days
- Epoll I/O model (only ThreadPool is benchmarked; Epoll would require a separate Phase 3 swap)
- IPv6 networking

---

## 14. Command Reference

Every command used in the benchmark, explained precisely.

---

### Building the project

```bash
cmake --build build/ --target swiftcache_server swiftcache_bench
```

`cmake --build build/` runs the build system in the `build/` directory.
`--target swiftcache_server swiftcache_bench` compiles only these two targets, skipping test binaries (`test_lru_cache`, `test_concurrency`, etc.) to save time.

---

### Core pinning

```bash
taskset -c 0-3 ./build/swiftcache_server
taskset -c 4-5 ./build/swiftcache_bench [args]
```

`taskset -c <cpulist>` sets the CPU affinity mask for the launched process.
`0-3` means cores 0, 1, 2, and 3. The process is permanently restricted to these cores by the kernel — it will not migrate.

---

### Process priority

```bash
sudo renice -n -20 -p $SERVER_PID
```

`renice` changes the nice value of a running process.
`-n -20` sets the nice value to -20 (maximum within CFS; range is -20 to +19).
`-p $SERVER_PID` identifies the process by its PID.
Requires `sudo` because setting negative nice values is a privileged operation — only root can increase a process's scheduling priority.

---

### Safe cleanup

```bash
trap "kill $SERVER_PID 2>/dev/null; echo 'Cleanup done.'" EXIT
```

`trap [command] EXIT` registers a command that fires on any shell exit signal.
`kill $SERVER_PID` sends SIGTERM to the server.
`2>/dev/null` suppresses the "No such process" error if the server already died.
This ensures no orphaned high-priority processes survive a Ctrl+C or script error.

---

### Patching shard count in-place

```bash
sed -i "s/constexpr int NUM_SHARDS = [0-9]*/constexpr int NUM_SHARDS = $shard_count/" config/config.h
```

`sed -i` = stream editor with in-place file modification (no temp file needed).
`s/pattern/replacement/` = substitution command.
`[0-9]*` = regex matching zero or more digit characters (the current shard count).
The result: the shard count line in `config.h` is updated without opening an editor.

---

### System information (for the report header)

```bash
uname -r
# Output: "5.15.153.1-microsoft-standard-WSL2" (kernel version)

lscpu | grep "Model name"
# Output: "Model name: AMD Ryzen 5 6600H with Radeon Graphics"

nproc
# Output: "12" (logical processors available to this process)

ulimit -n
# Output: "1024" (max open file descriptors — this limits max connections!)

cat /proc/sys/net/core/somaxconn
# Output: "128" (max backlog for listen() — relevant to connection churn tests)

cat /proc/sys/net/ipv4/tcp_max_syn_backlog
# Output: "512" (max pending TCP SYN connections)
```

---

### Running the benchmark client

```bash
taskset -c 4-5 ./build/swiftcache_bench \
  --host 127.0.0.1          \  # Server address
  --port 7379               \  # Server port
  --connections 64          \  # Number of concurrent persistent TCP connections
  --duration 35             \  # Total seconds to run (including warmup)
  --warmup 5                \  # Seconds to discard from the start
  --get-ratio 95            \  # Percentage of requests that are GETs (rest are SETs)
  --key-space 1000000       \  # Total number of unique keys (Zipfian draws from this)
  --zipf-alpha 0.99            # Zipfian shape parameter (higher = more skewed)
```

Output is JSON to stdout:
```json
{
  "connections": 64,
  "duration_s": 30,
  "get_ratio": 95,
  "total_requests": 1284000,
  "qps": 42800.0,
  "p50_ms": 0.41,
  "p95_ms": 0.73,
  "p99_ms": 1.12
}
```

---

### Generating graphs

```bash
python3 results/graphs/plot_results.py results/raw_results.json
```

Reads the JSON data file written by `end_to_end_benchmark.sh` and produces three PNG files in `results/graphs/`. Requires `matplotlib` and `numpy` (`pip install matplotlib numpy`).

---

*This document is the single source of truth for SwiftCache benchmarking methodology. If a result in the README or report seems surprising, start here to understand exactly how it was produced.*
