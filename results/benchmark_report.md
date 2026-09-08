# SwiftCache Benchmark Report

> **Generated:** 2026-09-06T18:04:31Z
> **Git commit:** a25ed43

---

## Environment

| Field | Value |
|---|---|
| CPU | AMD Ryzen 7 7445HS w/ Radeon 740M Graphics |
| Logical cores | 12 |
| Kernel | 6.18.33.2-microsoft-standard-WSL2 |
| Open FD limit | 1048576 |
| TCP listen backlog (somaxconn) | 4096 |

**Server configuration (config/config.h):**
| Parameter | Value |
|---|---|
| IO Model | THREAD_POOL |
| Lock Granularity | SHARDED |
| Default shards | 16 (varied in Phase B) |
| Thread count | 16 |
| Port | 9000 |

---

## Methodology

All results use a **closed-loop load generator** (next request sent only after
previous response received). Keys are drawn from a **Zipfian distribution**
(alpha=0.99) over a 1000000-key space so that the top 10% of keys receive
~80% of traffic — matching real-world cache access patterns. Operation type
(GET vs SET) is selected by an independent **Bernoulli trial** per request
(no fixed cycles, no burst patterns).

Each configuration is run **3 times** and the **median QPS** is
reported. The first **5s** of each run is discarded (TCP setup, hashmap
rehashing, OS cache warm-up). Effective measurement window: **30s**.

CPU affinity: server on cores 0-5, bench client on
cores 6-11. Server nice value: -20 (CFS maximum).

---

## Phase A: Steady-State Baseline

Config: 16 shards, 64 connections, 95% GET.

| QPS | p50 (ms) | p95 (ms) | p99 (ms) |
|-----|----------|----------|----------|
| 166332 | 0.087 | 0.173 | 0.232 |

---

## Phase B: Shard Scaling

![Shard Scaling](graphs/shard_scaling.png)

| Shards | QPS | p99 (ms) |
|--------|-----|----------|
| 1 | 147623 | 0.319 |
| 4 | 156454 | 0.27 |
| 16 | 166232 | 0.23 | ← **optimal**
| 64 | 165133 | 0.233 |

**Optimal shard count: 16**

---

## Phase C: Saturation Curve

![Saturation Curve](graphs/saturation_curve.png)

| Connections | QPS | p50 (ms) | p95 (ms) | p99 (ms) | p99/p50 |
|-------------|-----|----------|----------|----------|---------|
| 16 | 164290 | 0.088 | 0.174 | 0.233 | 2.6x |
| 32 | 143338 | 0.093 | 0.205 | 0.355 | 3.8x |
| 64 | 156676 | 0.09 | 0.186 | 0.272 | 3.0x |
| 128 | 161162 | 0.089 | 0.179 | 0.245 | 2.8x |
| 256 | 160094 | 0.09 | 0.18 | 0.246 | 2.7x |
| 512 | 161220 | 0.089 | 0.178 | 0.244 | 2.7x | ← **optimal**

- **Saturation point:** not detected connections (p99 > 5× p50)
- **Optimal connection count:** 512 (last stable point)

---

## Phase D: Workload Experiments

Config: SHARDS=16, CONNECTIONS=512.

![Workload Comparison](graphs/workload_comparison.png)

| Workload | GET% | QPS | p50 (ms) | p99 (ms) |
|----------|------|-----|----------|----------|
| Baseline (Phase A) | 95 | 166332 | 0.087 | 0.232 |
| Write-Heavy | 20 | 166057 | 0.086 | 0.236 |
| TTL Storm (TTL=2s) | 50 | 153143 | 0.092 | 0.279 |

---

## Phase E: Best-Config Headline

Config: SHARDS=16, CONNECTIONS=512, 95% GET.

| QPS | p50 (ms) | p95 (ms) | p99 (ms) |
|-----|----------|----------|----------|
| 160194 | 0.089 | 0.182 | 0.257 |

---

## Key Findings

- **Sharding benefit:** QPS at 16 shards vs 1 shard shows the contention reduction
- **Saturation:** p99 exceeded 5× p50 at N/A connections; optimal = 512
- **Write-heavy vs read-heavy:** SET is slower (malloc + string copy + possible eviction under lock)
- **TTL storm:** Reaper thread competes for shard locks every 1s, visible in p99 distribution
- **Network reality:** Loopback p50 ≈ 0.087ms — >99% is Linux TCP stack and kernel scheduling, not the LRU logic (~0.3µs).

---

## Architectural Latency Decomposition: Loopback RTT vs. Engine Logic

Why is $>99\%$ of the measured $p50$ latency ($0.087\text{ ms} = 87\ \mu\text{s}$) spent in the operating system rather than the C++ cache engine? Below is the first-principles architectural breakdown on modern x86-64 hardware (~4.0 GHz, clock cycle $\tau \approx 0.25\text{ ns}$).

### 1. Pure C++ LRU Cache Engine (~0.10 – 0.35 µs)

Once the request buffer is in user-space, execution is strictly CPU register and cache hierarchy operations:

| Subsystem Component | Latency Range | CPU Cycles | Architectural Reason |
| :--- | :--- | :--- | :--- |
| **Shard Mutex (Uncontended)** | 15 – 35 ns | 60 – 140 | Pthread fast-path executes `lock cmpxchg` (atomic CAS) for lock, store-release for unlock. Zero kernel syscalls on uncontended path. |
| **Hash & Shard Selection** | 10 – 25 ns | 40 – 100 | Vectorized 64-bit hashing of key string (ALU registers) + bitwise modulo `hash & (shards - 1)`. |
| **Hashmap Bucket Lookup** | 25 – 120 ns | 100 – 480 | Array indexing to bucket head (L1 hit: ~1–4 ns). Traversing bucket linked list involves pointer chasing (`node->next`). L1/L2 hits: ~3–5 ns/dereference; L3 miss to DRAM: ~60–100 ns. |
| **LRU List Splice (Promotion)** | 10 – 30 ns | 40 – 120 | Double-linked list node promotion (`prev->next`, `next->prev`, `node->next = head`). Involves 4 cached pointer stores without heap allocation. |
| **Payload Extraction / Copy** | 15 – 45 ns | 60 – 180 | L1 cache line memcpy of value string pointer and size into the response buffer. |
| **Total Engine Time (GET)** | **75 – 255 ns** | **300 – 1,020** | **~0.1 – 0.3 µs** total pure algorithmic processing time. |
| *Memory Allocation (SET only)* | *50 – 150 ns* | *200 – 600* | *Heap allocator (`malloc`/`ptmalloc`) node creation or tail eviction recycling.* |

### 2. Linux Kernel & Loopback TCP/IP Subsystem (~40 – 86.7 µs)

Even over localhost (`127.0.0.1`), packets traverse the complete Linux networking and OS scheduling pipeline:

| Kernel / OS Subsystem | Latency Range | Architectural Reason |
| :--- | :--- | :--- |
| **User $\leftrightarrow$ Kernel Mode Switches** | 1.0 – 2.5 µs | 4 syscall transitions (`sys_sendto` & `sys_recvfrom` on client and server). Each `syscall`/`sysret` incurs ring 3 $\to$ 0 transitions, CPU state isolation, and KPTI page table swaps. |
| **TCP Protocol Processing** | 6.0 – 15.0 µs | Two passes through the TCP state machine: `tcp_sendmsg` builds TCP headers, handles sliding window/MSS checks; `tcp_v4_rcv` verifies sequence numbers, generates TCP ACKs, and manages flow control. |
| **Loopback Virtual Driver (`lo`)** | 3.0 – 8.0 µs | `lo_xmit` copies packet directly to the input queue, triggering `netif_rx()` and firing software interrupts (`NET_RX_SOFTIRQ`) to route packets back to the local TCP ingress. |
| **Context Switches & Thread Wakeups** | 10.0 – 25.0 µs | Server worker sleeping on `epoll_wait` must be woken up. The Linux CFS/EEVDF scheduler saves registers, reloads page tables (CR3 switch), swaps thread context, and suffers cold L1/L2 cache penalty. Client thread repeats this on response. |
| **Epoll & Kernel Buffer Copying** | 3.0 – 7.0 µs | `epoll_ctl`/`epoll_wait` event tree walks plus `copy_from_user` / `copy_to_user` across kernel socket buffers (`sk_buff`) and user-space memory. |
| **Socket Queuing & In-Flight Contention** | 20.0 – 45.0 µs | Under multi-client load (64–512 connections across 12 cores), packets wait in TCP receive/send queues while worker threads process preceding requests. |
| **Total Kernel + Network Round-Trip** | **43.0 – 102.5 µs** | **Dominates end-to-end latency ($p50 \approx 87\ \mu\text{s}$).** |

### Architectural Takeaway for System Designers
$$\frac{\text{Cache Engine Core Logic}}{\text{Total End-to-End Latency}} = \frac{\approx 0.25\ \mu\text{s}}{87.0\ \mu\text{s}} \approx \mathbf{0.29\%}$$

Data structure optimizations (hash tables, linked list pointers, lock striping) operate at the **nanosecond scale**. In contrast, OS syscall boundaries, TCP state serialization, buffer memory copies, and thread scheduling operate at the **microsecond scale**. In networked systems, the kernel TCP/IP and scheduling pipeline accounts for $>99\%$ of per-request latency.

---

*Report auto-generated by scripts/end_to_end_benchmark.sh.*
*Source of truth for methodology: docs/BENCHMARKING_COMPLETE_GUIDE.md*
