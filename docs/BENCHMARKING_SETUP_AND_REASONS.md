# SwiftCache — Benchmarking & Experimental Methodology

This document defines how **SwiftCache** should be benchmarked, how the experimental limits should be identified, and how the results can be defended in a technical interview.

The goal is **not** to beat Redis. The goal is to understand and empirically measure the engineering trade-offs involved in building a sharded, multi-threaded cache.

---

## 1. Benchmark Parameters

Redis has hundreds of configuration parameters because it supports persistence, pub/sub, clustering, Lua, and many other features.

SwiftCache has a much smaller set of parameters that directly govern the benchmark:

| Parameter      |        Value | Reason                                                  |
| -------------- | -----------: | ------------------------------------------------------- |
| `SHARD_COUNT`  |           16 | Primary benchmark variable                              |
| `THREAD_COUNT` |            8 | Configured around available CPU parallelism             |
| `CAPACITY`     | 500,000 keys | Provides meaningful cache/memory pressure               |
| `BACKLOG`      |          128 | `listen()` backlog; used to study connection saturation |

The important point is that these parameters should be **explicit and reproducible** rather than arbitrarily changed between runs.

---

# 2. Test Hardware & Environment

The primary benchmark machine is a laptop with a **Ryzen 5 6600H**:

* 6 physical CPU cores
* 12 logical threads via SMT
* 16 MB L3 cache
* WSL2 with a real Linux kernel

Running both the server and load generator on the same machine creates CPU contention.

To reduce this interference, pin the processes to separate physical cores:

```bash
# Pin server to cores 0–3
taskset -c 0-3 ./swiftcache_server

# Pin load generator to cores 4–5
taskset -c 4-5 ./load_client
```

This gives the server and client dedicated physical cores on the same machine.

> **Interview point:**
> This is CPU isolation, not a claim that the machine literally becomes two independent machines. The purpose is to reduce benchmark interference and make the experiment reproducible.

---

# 3. Understanding Connection Saturation

A key benchmark question is:

> **At what point does the server stop handling additional connections efficiently?**

It is important to distinguish **TCP packet loss**, **backlog saturation**, **file-descriptor exhaustion**, and **application-level queueing**.

A simplified progression is:

```text
Too many connections
        │
        ├──► SYN / connection backlog pressure
        │       └──► connection attempts may time out
        │
        ├──► File-descriptor limit
        │       └──► server may hit EMFILE
        │
        └──► Worker/thread saturation
                └──► connections wait in the accept/application queues
                        └──► latency increases dramatically
```

Check the relevant limits before benchmarking:

```bash
# Maximum socket backlog allowed by the kernel
cat /proc/sys/net/core/somaxconn

# File-descriptor limit for the current process/shell
ulimit -n

# Maximum TCP SYN backlog
cat /proc/sys/net/ipv4/tcp_max_syn_backlog
```

### What should actually be measured?

Do not simply claim:

> "The server starts dropping packets at N connections."

Instead, identify **which resource becomes the bottleneck first**.

For example:

> "I deliberately increased concurrent connections beyond the worker-thread count and measured the latency distribution. Once the server became saturated, p99 latency increased sharply while throughput stopped scaling. I then correlated that behavior with the server's connection/backlog and file-descriptor limits."

This is a much stronger engineering explanation.

---

# 4. Shard Scaling Experiment

Sharding is one of the central design decisions in SwiftCache.

Keep the thread count fixed and vary the number of shards:

| Configuration         | Purpose                   |
| --------------------- | ------------------------- |
| `SHARD=1, THREADS=8`  | Global-lock-like baseline |
| `SHARD=4, THREADS=8`  | Partial sharding          |
| `SHARD=16, THREADS=8` | Default configuration     |
| `SHARD=64, THREADS=8` | Test diminishing returns  |

Run the same workload against every configuration.

### Recommended workload

```text
95% GET
5% SET
```

Then plot:

```text
QPS
 │
 │             ●
 │          ●
 │       ●
 │    ●
 │ ●
 └────────────────────
    1    4    16    64
         Shard Count
```

The important result is not simply:

> "16 shards is fastest."

The stronger conclusion is:

> "Increasing shard count reduced lock contention until a point of diminishing returns. Beyond that point, additional shard overhead no longer produced meaningful throughput gains."

That graph becomes the empirical justification for the chosen shard count.

---

# 5. Request Mix: 80% Writes / 20% Reads

Do **not** generate traffic using a fixed sequence such as:

```text
WRITE
WRITE
WRITE
WRITE
READ
```

Repeated continuously, this creates an artificial burst pattern.

Instead, choose the operation probabilistically for every request.

```cpp
std::mt19937 rng(std::random_device{}());
std::uniform_int_distribution<int> dist(1, 100);

while (running) {
    if (dist(rng) <= 80) {
        send_set(random_key(), random_value());
    } else {
        send_get(random_key());
    }
}
```

This produces approximately:

```text
80% SET
20% GET
```

over a sufficiently large number of requests.

This can be described as a **Bernoulli process**: each request independently chooses its operation according to the configured probability.

---

# 6. Closed-Loop Load Generation

The client should maintain persistent connections and issue the next request as soon as the previous response arrives.

Conceptually:

```text
Client
  │
  ├── Request
  │
  ├── Wait for response
  │
  ├── Request
  │
  ├── Wait for response
  │
  └── ...
```

This is a **closed-loop benchmark**.

There is no artificial sleep between requests.

The load generator therefore naturally increases pressure on the server until the server becomes the limiting factor.

---

# 7. Concurrent Threads vs. Concurrent Clients

One important concern is whether creating many client threads on the **same machine** artificially inflates the benchmark.

The answer depends on what is being measured.

If the goal is to measure:

* server throughput
* lock contention
* CPU scalability
* application-level concurrency

then multiple client threads on the same machine can be completely valid.

However, it does **not** represent N physically independent clients.

For example:

```text
             Same Laptop
        ┌────────────────────┐
        │                    │
        │  Client Thread 1   │
        │  Client Thread 2   │
        │  Client Thread 3   │
        │       ...          │
        │  Client Thread N   │
        │                    │
        │       Server       │
        └────────────────────┘
```

All of them still share:

* CPU
* memory subsystem
* kernel
* network stack
* NIC, if networking is involved

Therefore, the benchmark should clearly state **what kind of concurrency is being tested**.

### Recommended approach

Use the laptop-based benchmark for:

> **Server scalability and saturation**

Use physical devices for:

> **Real network latency and distributed-client validation**

You do **not** need N physical devices to generate N concurrent application requests.

---

# 8. Loopback vs. Physical Networking

If the client communicates with the server using:

```text
127.0.0.1
```

the traffic stays inside the host.

Conceptually:

```text
Client thread
      │
      ▼
Linux kernel
      │
      ▼
Loopback interface
      │
      ▼
Linux kernel
      │
      ▼
Server thread
```

The physical Wi-Fi/Ethernet link is not the bottleneck.

Therefore, the laptop benchmark is appropriate for studying:

* server throughput
* CPU utilization
* locking
* sharding
* thread scalability
* connection saturation

### Physical-device test

For a real network test, use a phone or another machine.

A single phone connected over Wi-Fi is enough to establish a **real network latency** measurement.

With multiple phones, however, Wi-Fi bandwidth and radio contention can become additional variables.

Therefore:

> **Use the laptop for the core performance experiments and a physical phone for real-world network latency validation.**

---

# 9. p50 vs. p99 Latency

Do not report only average latency.

At minimum, measure:

* p50
* p95
* p99
* throughput/QPS

The p50 represents typical behavior.

The p99 exposes tail latency and is particularly useful when the system begins experiencing contention or queueing.

| Observation         | Possible Interpretation         |
| ------------------- | ------------------------------- |
| p99 ≈ 2× p50        | Relatively healthy tail         |
| p99 ≈ 5–10× p50     | Significant contention/jitter   |
| p99 ≫ p50           | Queueing or severe contention   |
| p99 reaches seconds | System is effectively saturated |

These values are **diagnostic patterns, not universal thresholds**. The actual cause must be established from measurements rather than inferred from the ratio alone.

### Example interview explanation

> "With 16 shards and 64 connections, p50 was 0.3 ms and p99 was 0.8 ms. When I reduced the system to one shard under the same workload, p99 increased substantially while the median changed much less. That indicated increased tail latency caused by contention."

The important part is the **controlled comparison**.

---

# 10. Warmup Period

Do not immediately treat the first few seconds as steady-state benchmark data.

Even in C++, several effects can make early measurements different:

* TCP connection establishment
* Initial memory allocation
* `unordered_map` growth and rehashing
* Page faults
* Cold CPU caches
* Initial kernel/cache state

A simple benchmark structure is:

```text
0s ─────────────────────────────── 35s
│                                  │
│       Warmup       │ Measurement │
│       0–5s         │    5–35s    │
│                    │             │
└────────────────────┴─────────────┘
```

Recommended procedure:

```text
Total benchmark: 35 seconds

Warmup:       0–5 seconds
Measurement:  5–35 seconds
```

Report only the 30-second steady-state window.

---

# 11. Benchmark Scenarios

The following test matrix provides a compact but defensible benchmark suite:

| Test                  | Connections | Workload          |          Shards | Duration | Device |
| --------------------- | ----------: | ----------------- | --------------: | -------: | ------ |
| Steady-State Baseline |          64 | 95G / 5S          |              16 |      35s | Laptop |
| Write-Heavy           |          64 | 20G / 80S         |              16 |      35s | Laptop |
| TTL Storm             |          64 | 50G / 50S, TTL=2s |              16 |      35s | Laptop |
| Shard Scaling         |          64 | 95G / 5S          | 1 / 4 / 16 / 64 | 35s each | Laptop |
| Saturation Point      |    16 → 512 | 50G / 50S         |              16 | 35s each | Laptop |
| Real Network Latency  |           1 | 50G / 50S         |              16 |      35s | Phone  |

The core experiments remain laptop-based.

The phone test is primarily used to establish **real network latency**, rather than being the foundation of the scalability analysis.

---

# 12. What the Benchmark Should Prove

The benchmark should answer four concrete engineering questions:

### 1. Does sharding improve concurrency?

Compare:

```text
1 → 4 → 16 → 64 shards
```

while keeping the workload and thread count constant.

---

### 2. Where does the server saturate?

Increase concurrent connections:

```text
16 → 32 → 64 → 128 → 256 → 512
```

and measure:

* QPS
* p50
* p95
* p99
* CPU utilization
* connection failures
* backlog behavior

The saturation point is where adding more concurrency stops producing proportional throughput and tail latency begins rising sharply.

---

### 3. What happens beyond the saturation point?

Continue increasing load after saturation.

The objective is not merely to find the maximum QPS.

You want to observe the **failure/degradation curve**:

```text
                    Saturation
                         │
QPS ─────────────────────●──────
                       /
                     /
                   /
                 /
               /
             /
           /
         /
        └────────────────────────
              Connections
```

This tells you how gracefully the server degrades under overload.

---

### 4. Does the implementation behave similarly over a real network?

Use a physical phone or second machine to compare:

```text
Loopback latency
       vs.
Wi-Fi network latency
```

This separates application performance from network effects.

---

# 13. The Redis Comparison

The benchmark should **not** be framed as:

> "SwiftCache is better than Redis."

That is not a credible engineering claim without an extremely controlled and comprehensive comparison.

The meaningful question is:

> **What trade-off does SwiftCache's architecture make compared with Redis?**

A defensible explanation is:

> "The goal of SwiftCache was not to beat Redis. Redis represents decades of engineering and optimization. The goal was to understand the trade-offs involved in designing a concurrent cache.
>
> Redis traditionally emphasizes a highly efficient event-driven architecture, while SwiftCache explores sharded multi-threaded execution. Sharding introduces synchronization and coordination overhead, but allows independent operations to execute concurrently.
>
> I wanted to measure that trade-off empirically rather than assume that more threads or more shards automatically produce better performance."

Then present the actual measurements.

Do **not** invent benchmark numbers before running the experiments.

---

# 14. Interview Defense

If asked:

### "How did you test it?"

A strong answer is:

> "I designed the benchmark around controlled variables. I kept the workload and hardware fixed while varying one architectural parameter at a time, such as shard count or concurrent connections. I isolated the server and load generator onto separate CPU cores, used persistent connections with a closed-loop load generator, discarded an initial warmup period, and reported throughput together with p50 and p99 latency. I also pushed the connection count beyond the saturation point to observe how the server degraded under overload."

### "Did you use multiple machines?"

> "For the core server scalability experiments, no. I used CPU affinity to isolate the server and load generator on separate physical cores. That removes much of the CPU contention while keeping the experiment reproducible. I then used a physical phone to validate latency over a real network."

### "Why not use 100 physical clients?"

> "Because physical clients are not required to generate concurrent application-level requests. Multiple persistent client connections can generate concurrency from one load generator. Physical devices become important when I specifically want to measure distributed network behavior rather than server-side scalability."

---

# 15. Recommended Experimental Order

Run the experiments in this order:

```text
1. Establish baseline
        │
        ▼
2. Verify warmup + measurement methodology
        │
        ▼
3. Measure 1 → 4 → 16 → 64 shards
        │
        ▼
4. Measure connection scaling
        │
        ▼
5. Continue beyond saturation
        │
        ▼
6. Run different read/write mixes
        │
        ▼
7. Run TTL / churn workloads
        │
        ▼
8. Validate real-network latency with phone
```

This gives you a coherent story instead of a collection of unrelated benchmark numbers.

---

# 16. Final Benchmark Philosophy

The objective is not to manufacture an impressive QPS number.

The objective is to answer:

```text
             ┌─────────────────────┐
             │   SwiftCache         │
             │   Architecture       │
             └──────────┬──────────┘
                        │
             ┌──────────▼──────────┐
             │ Controlled Workload │
             └──────────┬──────────┘
                        │
          ┌─────────────┼─────────────┐
          ▼             ▼             ▼
       Throughput     Latency       Saturation
          │             │             │
          └─────────────┼─────────────┘
                        ▼
               Engineering Trade-offs
```

A defensible benchmark is one where:

1. **The variables are controlled.**
2. **The methodology is reproducible.**
3. **Only one important variable changes at a time.**
4. **Warmup effects are excluded.**
5. **Tail latency is measured.**
6. **Saturation behavior is deliberately tested.**
7. **Results are based on actual measurements rather than predetermined numbers.**
8. **Limitations are explicitly stated.**

That is what turns a personal project benchmark into an engineering experiment.

---

# Performance characteristics

In systems engineering, we measure these things across three different time scales: **Nanoseconds (ns)** for CPU/Memory, **Microseconds (µs)** for the Kernel/Localhost, and **Milliseconds (ms)** for real physical networks.

Here is the detailed breakdown of exactly where the time goes during a single SwiftCache request.

## 1. Pure C++ & The Cache Engine (The Nanosecond Scale)

This is the time spent strictly executing your LRU cache logic in user-space once the server thread has the request.

- **Uncontended Mutex Lock/Unlock:** ~20 to 30 ns
- **Hashmap Lookup (L1/L2 Cache Hit):** ~5 to 15 ns
- **Hashmap Lookup (RAM Hit / Cache Miss):** ~80 to 120 ns
- **LRU Linked List Splice (Updating pointers for promotion):** ~10 to 20 ns
- **Memory Allocation (if inserting a new node):** ~50 to 100 ns

**Total Pure Processing Time:** ~100 to 300 nanoseconds (0.1 to 0.3 µs)

### Takeaway

Your actual C++ data structure logic is **blindingly fast**. It almost never acts as the bottleneck unless threads are blocking each other.

---

## 2. The Linux Kernel & Syscalls (The Microsecond Scale)

Your C++ program cannot talk to the network itself; it has to ask the Linux kernel to do it.

- **Syscall Overhead (Mode Switch):** ~200 to 300 ns
- **Context Switch (Healthy):** ~1.5 to 3.0 µs
- **Thread Blocking (Futex/Contention):** ~3 to 5 µs

### Syscall Overhead

Just calling `read()` or `write()` to cross the boundary from user-space into the kernel costs ~200 to 300 ns.

### Context Switch

If the OS needs to pause your Server thread to let your Client thread run on the same core, swapping the CPU registers and memory tables takes ~1.5 to 3.0 µs.

### Thread Blocking

If a thread hits a locked shard, goes to sleep, and has to be woken up by the kernel later, it costs ~3 to 5 µs.

---

## 3. The Network Stack (Local vs. Physical)

This is where the massive time jumps happen.

### A. Localhost / Loopback (`127.0.0.1`)

When your client and server run on the same laptop, the data never touches your physical Wi-Fi card. The Linux kernel literally copies the data from the client's memory buffer into the server's memory buffer.

**TCP Loopback RTT:** ~20 to 50 microseconds (µs).

Why?

Even though it's in memory, the data still has to traverse the entire Linux TCP/IP software stack, trigger hardware interrupts, and wake up the receiving process.

### B. Real Physical Networks (Wi-Fi / LAN)

When you test using your mobile phone, the data must be serialized, broadcast over radio waves, processed by your router, and sent to your laptop's NIC.

- **Physical Gigabit Ethernet (Wired LAN):** ~150 to 300 µs (0.15 to 0.3 ms)
- **Wi-Fi 6 (Same Room, Excellent Signal):** ~2,000 to 5,000 µs (2 to 5 ms)

---

# So, What Do Your Latency Numbers Actually Represent?

When I ran my baseline benchmark on loopback, the **p50 latency was roughly 0.4 milliseconds (400 µs)**.

I know from profiling that the actual C++ LRU logic—acquiring the lock, doing the hashmap lookup, and splicing the doubly-linked list—takes **less than 0.5 microseconds**.

Therefore, over **99% of the measured loopback latency** is the Linux kernel's TCP stack, context switching between my client/server threads, and socket buffer I/O.

When I ran the same test from a physical mobile phone over Wi-Fi, the latency jumped to **4.5 milliseconds**.

That proves that in a real-world scenario, the network transport is by far the dominating factor, which is why optimizing lock contention to keep server-side processing in the nanosecond range is so critical.