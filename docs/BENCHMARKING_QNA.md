# SwiftCache — Benchmarking Q&A

> All questions from the design process, plus additional deep technical questions any engineer starting with this codebase should be able to answer. Organized from foundational to advanced.

---

## Section 1: Purpose and Philosophy

---

**Q: What is the goal of this benchmark? Are we trying to beat Redis?**

No. The goal is to empirically understand the engineering trade-offs in SwiftCache's architecture — specifically, how sharding and thread-pool concurrency affect throughput and tail latency. Redis represents decades of production engineering. A meaningful comparison would require identical hardware, OS, kernel parameters, and years of tuning. The meaningful question instead is: "Does sharding help? At what point does the server saturate? How does write-heavy workload differ from read-heavy?" These are questions we can answer rigorously.

---

**Q: Is this the same benchmarking approach a real production team uses?**

Structurally, yes. The methodology — controlled variables, warmup periods, tail latency (p99), saturation testing, one-variable-at-a-time experiments — is exactly what production teams do. The differences are scale:

| What we do | What a real team does |
|---|---|
| `end_to_end_benchmark.sh` | CI performance pipeline (runs on every PR) |
| `swiftcache_bench` binary | Load generators like wrk2, hey, k6, or custom tools |
| Shard scaling experiment | Capacity planning / scalability study |
| Saturation point test | SLO validation — find the breaking point before prod does |
| p50/p95/p99 report | SLA metrics (Service Level Agreements are defined in percentiles) |
| Controlled variables | A/B performance testing |

A real team would run on a dedicated benchmark server (not a laptop), run for hours not seconds, and track results over time in a dashboard (Grafana/Prometheus). But the methodology is identical.

---

**Q: Is benchmarking independent of the server serving live users? Does it work in real systems?**

Yes, this is exactly how production systems are benchmarked. You do NOT benchmark a live production server — you:

1. Set up an identical staging or benchmark environment (same hardware, same OS, same binary)
2. Start the server fresh, run the load tests, collect data, shut it down
3. Report the results

In production, this is called a **benchmark environment** or **staging load test**. No user traffic touches it. The server is started, hammered with synthetic load, and stopped. This is completely standard practice and is how Redis, Memcached, Nginx, and every other major server project publishes their performance numbers.

---

## Section 2: Measurement Methodology

---

**Q: Why do we measure p50, p95, p99 instead of just average latency?**

Average latency hides the tail. Consider this example:

```
99 requests complete in 0.4ms
1 request completes in 100ms
Average = (99 * 0.4 + 1 * 100) / 100 = 1.396ms
```

The average says "1.4ms" but 99% of users see 0.4ms and 1% of users see 100ms — which is a terrible user experience that the average completely conceals.

Percentiles tell you exactly what fraction of users experience what latency:
- p50: the median user's experience (50% of requests are faster than this)
- p95: 95% of requests are faster than this (5% of users see worse)
- p99: 99% of requests are faster than this (1 in 100 sees worse)
- p999: 99.9% of requests are faster (1 in 1000 sees worse)

In production, SLAs are almost always defined in percentiles, not averages. "p99 < 10ms" is a meaningful, user-visible guarantee. "Average < 10ms" is not.

---

**Q: Is 35 seconds a healthy measurement duration?**

Yes, for a laptop benchmark. The 30-second measurement window (after 5s warmup) is appropriate because:

- QPS stabilizes within seconds once the warmup effects clear
- Longer runs (60-300s) would give statistically tighter numbers but the median across 3 runs already handles one-off OS interference
- For identifying the saturation point, 30 seconds is more than enough — the cliff is obvious

Real teams run for much longer (10-60 minutes or hours) when publishing official numbers. For a personal project demonstrating architecture trade-offs, 30 seconds is entirely defensible.

The additional protection: each experiment runs 3 times and takes the **median QPS**, not a single run. This is statistically more robust than running once for 90 seconds.

---

**Q: Why do we take the median across 3 runs rather than the mean or running longer?**

The median is robust to outliers. If one of the three runs gets a Windows Update check or antivirus scan mid-run that spikes CPU usage, the median discards that bad run entirely. The mean would drag it down. A single long run gives you no way to detect or discard such interference.

---

**Q: We calculate p99, p95, etc. at max QPS — is that correct?**

Partially. We calculate p99/p95 at *every* configuration point in the experiment, not only at maximum QPS. The reason: the most interesting thing to observe is *how p99 changes as we approach and exceed max QPS*.

- At low connection counts: p99 is close to p50 (healthy system)
- As we approach max QPS: p99 starts separating from p50
- At saturation: p99 diverges sharply while QPS plateaus

That divergence is the saturation signal. Measuring p99 only at the peak would miss this pattern entirely.

---

## Section 3: Key and Operation Generation

---

**Q: How do we decide which key to access in each request? Why not uniform random?**

We use **Zipfian distribution**, not uniform. Uniform distribution assigns equal probability to every key — this means no "hot" keys, which is unrealistic for any real cache. In a real system (social media, web APIs, CDNs), a small fraction of keys get the vast majority of traffic.

Zipfian distribution follows a power law: the k-th most popular key gets probability proportional to `1 / k^alpha`. With alpha=0.99, the top 10% of keys receive ~80% of traffic. This matches empirical measurements of real-world cache access patterns.

Using uniform distribution inflates QPS (no cache pressure on hot keys) and hides real eviction behavior. Zipfian gives a more honest measurement.

---

**Q: Should we use normal distribution for key selection?**

No. Normal distribution creates a bell curve of key popularity — keys near the "center" of the key space are accessed most often, falling off symmetrically. This is more realistic than uniform, but still artificial. Real access patterns are not symmetric bell curves. They follow power laws (a small number of things get most of the traffic) — this is why Zipfian is the standard choice in cache and database benchmarks.

---

**Q: How does the Bernoulli process work for operation selection?**

For each request, we perform one independent Bernoulli trial: flip a weighted coin with probability `p` (the GET ratio, e.g., 0.95) of landing on GET. If it lands GET, we send a GET. If it lands tails (probability 1-p), we send a SET.

This is "memoryless" — the outcome of one trial has no effect on the next. Over many requests, the fraction of GETs converges to p, but there is no repeating pattern.

Contrast with a fixed cycle like `[GET, GET, GET, GET, SET]` repeated — this creates a periodic pattern where every 5th request is a SET. With Bernoulli, you might get 3 SETs in a row or 20 GETs in a row — just like real traffic.

---

## Section 4: Process Isolation and Priority

---

**Q: With `renice -20`, will the server take 100% of the CPU in a round-robin fashion?**

No. Two clarifications needed:

**Not round-robin:** Round-robin scheduling gives *equal* time slices to processes at the *same priority*. Linux CFS (Completely Fair Scheduler) is not round-robin — it gives *proportionally weighted* time based on nice values. With the server at nice -20 and everything else near nice 0, the server gets ~98.9% of CPU time, but other processes still run.

**Not 100%:** The server gets ~99% of CPU time on its assigned cores, not 100%. The kernel itself (interrupts, context switching) always gets some time. The system remains stable and recoverable.

Think of it as: the server gets a very large share of a fairly divided pie, not the entire pie.

---

**Q: What is the difference between `renice`, round-robin, and real-time scheduling?**

| Scheduling method | Mechanism | Risk |
|---|---|---|
| `renice -20` (CFS) | Increases weight in CFS scheduler. Gets ~99% CPU. Other processes still run. | Safe — system remains responsive |
| Round-robin | Equal time slices for equal-priority processes. No nice adjustment. | Normal system behavior — no intervention needed |
| `chrt -f 99` (SCHED_FIFO) | Preempts ALL normal processes. Only yields for hardware interrupts. | Dangerous — an infinite loop locks the system |

We use `renice -20` for the server because it gets us near-maximum CPU time without the system risk of real-time scheduling.

---

**Q: Is the benchmark environment recoverable if something goes wrong?**

Yes. Two mechanisms ensure this:

1. `renice -20` is process-scoped, not kernel-wide. Killing the server process (`kill $SERVER_PID`) immediately removes the high-priority process. Normal OS scheduling resumes within milliseconds.

2. The `trap "kill $SERVER_PID" EXIT` in the script ensures the cleanup command runs even if you press Ctrl+C or the script errors out mid-run.

---

**Q: What is `taskset` and why do we use it?**

`taskset` sets a process's CPU affinity — the set of cores it is allowed to run on. We assign the server to cores 0-3 and the benchmark client to cores 4-5. This prevents them from competing for the same physical cores.

Without taskset, the OS scheduler might run both the server and the client on the same core, causing them to time-share. This inflates latency measurements (the server is paused while the client runs) and makes results less reproducible across different machines.

---

## Section 5: Experiment Design

---

**Q: Why does the shard scaling experiment use 64 connections and 95% GET?**

64 connections provides enough concurrency to expose lock contention (too few connections and one shard handles all traffic; too many and we're measuring saturation, not sharding). 95% GET represents a read-heavy steady-state workload — this is where sharding most visibly helps (multiple threads can hold different shard locks simultaneously and serve GETs in parallel).

---

**Q: Why does the saturation experiment use 50% GET instead of 95% GET?**

The saturation point is where the server runs out of resources (threads, connections, lock capacity). A 95% GET workload delays saturation because reads acquire shard locks briefly and release quickly. 50/50 (balanced) stresses both read and write paths equally, giving a more honest and earlier saturation point — it represents a higher server load per connection.

---

**Q: Why do we run the workload experiments (Write-Heavy, TTL Storm) at the optimal config rather than the default config?**

The optimal config (found by Phases B and C) is the best stable operating point for the server — the shard count with peak QPS and the connection count just before saturation. Running workload experiments at this config ensures:

1. We compare workloads at the server's best, not arbitrary settings
2. If Write-Heavy shows lower QPS, it's because writes genuinely contend more — not because we chose a bad shard count
3. The comparison is meaningful and defensible

This makes the server "all stats optimized for stable connection orientation" — exactly as intended.

---

**Q: Why do we continue the saturation test past the saturation point (up to 512 connections)?**

To observe the degradation curve — how the server *fails* under overload, not just where it starts failing.

A system that plateaus and then gradually increases latency (graceful degradation) is far better than a system that plateaus and then starts refusing connections or crashing (cliff failure). Continuing past saturation gives you the data to tell that story.

In a production SLO review, the question is: "If traffic doubles unexpectedly, does the server stay up but slow down, or does it crash?" This test answers that question.

---

**Q: Fix shards at 16, fix workload at 50% GET. We scale connections to find the best — then re-run for the choke point at the best config with 95% GET. Is this correct?**

Yes, exactly right. The logic:

1. **Phase B** (Shard scaling): Find `OPTIMAL_SHARDS` — the shard count with peak QPS
2. **Phase C** (Saturation): At `OPTIMAL_SHARDS`, scale connections to find the saturation point. `OPTIMAL_CONNECTIONS` = last stable connection count before p99 diverges
3. **Phase D** (Workloads): Run Write-Heavy and TTL Storm at `[OPTIMAL_SHARDS, OPTIMAL_CONNECTIONS]`
4. **Phase E** (Best-config baseline): Re-run 95% GET at `[OPTIMAL_SHARDS, OPTIMAL_CONNECTIONS]` to get the headline "best performance" number

This sequence means: "We empirically found the best architecture configuration, then measured all workloads at that configuration." It makes the server stats reflect the best stable, optimal connection-oriented behavior — exactly the right interpretation.

---

## Section 6: Deep Technical Questions

---

**Q: Where does time actually go in a single SwiftCache request? What do the latency numbers represent?**

A single request goes through these stages:

| Stage | Time range | Notes |
|---|---|---|
| LRU logic (lock, hashmap lookup, list splice) | 100-300 ns | Blindingly fast — almost never the bottleneck |
| Uncontended mutex lock/unlock | 20-30 ns | Part of LRU logic |
| Hashmap lookup (L1/L2 cache hit) | 5-15 ns | Part of LRU logic |
| Hashmap lookup (RAM, cache miss) | 80-120 ns | Part of LRU logic |
| Syscall overhead (read/write) | 200-300 ns | User-kernel boundary crossing |
| Context switch (healthy) | 1.5-3.0 µs | OS pausing one thread for another |
| Thread blocking (futex, contention) | 3-5 µs | Waiting for a held shard lock |
| TCP loopback RTT | 20-50 µs | Kernel copies buffer; triggers interrupt; wakes receiver |

The p50 loopback latency of ~0.4ms is almost entirely Linux TCP stack overhead. The actual LRU logic is <0.5µs — less than 0.1% of measured latency.

---

**Q: If the LRU logic is so fast (0.3µs), why does TCP loopback add 20-50µs?**

Even though the loopback interface never touches a physical NIC, the data still traverses the full Linux TCP/IP software stack:

1. Client calls `write()` → kernel copies data to socket send buffer
2. Kernel delivers packet through the loopback device (software driver)
3. Kernel places data in server's socket receive buffer
4. Kernel sends signal to wake the server thread
5. Server thread is scheduled, calls `read()` → kernel copies data from buffer to user space

Each of these steps involves kernel mode switches (~200-300ns each), and the thread wake-up often involves a futex (~3-5µs). This adds up to 20-50µs total even with no physical network involved.

---

**Q: What changes when we go from loopback to physical Wi-Fi?**

Physical Wi-Fi adds the radio propagation path:

1. Data travels through the Linux TCP/IP stack as before
2. Data is handed to the Wi-Fi driver
3. Driver serializes data into Wi-Fi frames (802.11)
4. Frame is transmitted over the radio channel
5. Router receives frame, forwards to destination
6. Destination NIC receives frame, raises hardware interrupt
7. Kernel processes interrupt, places data in receive buffer

Wi-Fi 6 in the same room: ~2-5ms round-trip.

This is why: at loopback, p50 ≈ 0.4ms. At Wi-Fi, p50 ≈ 4-8ms. A 10-20x increase. The server-side LRU logic (0.3µs) is completely irrelevant at this scale — the bottleneck is always the network.

---

**Q: What does contention look like in the p99 numbers?**

Under low contention: `p99 / p50 ≈ 1.5-2x`
Most requests complete quickly; p99 is slightly elevated by occasional context switches.

Under moderate contention: `p99 / p50 ≈ 5x`
Some requests occasionally wait for a shard lock held by another thread.

Under heavy contention (saturated): `p99 / p50 ≈ 10-50x or more`
Many requests are queuing, some waiting through multiple lock acquisition cycles.

This is why we use p99/p50 ratio as our saturation detection heuristic (threshold at 5x).

---

**Q: Why does the TTL Storm test stress the reaper thread specifically?**

The background reaper thread wakes every 1 second and scans expired keys. To scan a shard, it must acquire that shard's mutex. While it holds the mutex, no client thread can access that shard — every request to that shard is blocked, waiting.

With a TTL of 2 seconds and heavy SET traffic, the reaper has many expired keys to delete every second. The longer it holds each shard's lock (more keys to delete), the more client requests queue up behind it. This appears as p99 spikes — most requests are fine, but the few that arrive while the reaper holds their shard's lock experience elevated latency.

---

**Q: What is the `listen()` backlog and when does it matter?**

When a server calls `listen(fd, backlog)`, the kernel maintains a queue of fully-established TCP connections waiting to be `accept()`ed. The `backlog` parameter limits this queue.

If connections arrive faster than the server calls `accept()`, the queue fills up. New connection attempts then receive either:
- A delayed response (kernel holds the SYN in a separate syn backlog)
- RST (connection refused) once even the SYN backlog fills

In SwiftCache, the backlog is set to 128 (via `config.h`). This matters for the saturation test — if we push to 512 connections simultaneously, some connections may fail at the TCP handshake level, not the application level. We check `ulimit -n` and `/proc/sys/net/core/somaxconn` before the benchmark to understand these limits.

---

**Q: What is a "closed-loop" load generator and why do we use it instead of open-loop?**

**Open-loop:** The client sends requests at a fixed rate regardless of server response time. If the server slows down, requests pile up in the client's send queue. Used when testing a specific target QPS.

**Closed-loop:** The client sends the next request immediately after receiving the previous response. If the server slows down, the effective QPS naturally drops to match the server's throughput. Used to measure the server's maximum stable capacity.

We use closed-loop because we want the server to be the limiting factor. Open-loop would let us push QPS higher than the server can sustain, causing unbounded queue growth in the client and artificially elevated latency numbers.

---

**Q: Why does write-heavy workload produce lower QPS than read-heavy?**

Several compounding reasons:

1. **Lock held longer**: SET involves updating both the hashmap AND the LRU linked list (two pointer updates). GET only needs to check the hashmap and move one node. The shard lock is held longer per SET.

2. **LRU eviction**: When the cache is full (which happens quickly at 80% SET), every SET must first evict the LRU node — additional pointer surgery under the lock.

3. **Memory allocation**: New values require heap allocation (`new Node()`). Allocator contention under heavy concurrent SET traffic adds latency.

4. **Higher contention**: More threads contending for the same shard lock (because SETs take longer) means more threads blocking and context switching.

All four effects compound. In a sharded cache, the impact is reduced (16 shards = 16 independent lock domains) but not eliminated.

---

## Section 7: CPU Cores, Threads, and OS Scheduling

---

**Q: If the server has 3 CPU cores, does each core handle a dedicated shard — e.g. core 0 handles shards 0–5, core 1 handles shards 6–10?**

No. Cores and shards are completely independent dimensions. There is no mapping between them.

Workers are assigned to **connections** (client sockets), not to shards. When a worker processes a command, it routes to whichever shard the key hashes to — that could be any shard. One worker thread touches many different shards over its lifetime.

Parallelism happens when two worker threads happen to route to **different shards** at the same time — they hold different mutexes and run truly in parallel on different cores. If they hit the same shard, one blocks.

The core assignment of threads is entirely the OS kernel's job. SwiftCache has no say in it.

---

**Q: On a 3-core server, which core wakes the reaper thread, the main thread, and the worker threads?**

SwiftCache does not control this. The Linux CFS (Completely Fair Scheduler) decides which thread runs on which core dynamically, every few milliseconds.

When a thread wakes up (e.g. reaper's `cv_.wait_for()` timer fires, or `accept()` returns, or a client sends data and unblocks `read()`), the OS picks whichever core has available capacity at that instant and schedules the thread there. The same thread may run on Core 0 this millisecond and Core 2 the next.

The key insight is that most threads are **sleeping** at any given moment:
- Main thread: sleeping inside `accept()`, waiting for a new TCP connection
- Reaper thread: sleeping inside `cv_.wait_for(1000ms)` between sweeps
- Worker threads: sleeping inside `read()`, waiting for a client to send data

Sleeping threads consume zero CPU. So on a 3-core machine with 16 worker threads, typically only 2–3 threads are actually runnable at once — the OS maps just those onto the available cores. The other 13+ are sleeping and need no core at all.

If you want to pin a specific thread to a specific core, you use `taskset` (at the process level) or `pthread_setaffinity_np()` (per thread). The benchmarking setup uses `taskset` to pin the server to cores 0–3 and the load generator to cores 4–5 — but this is only for reducing benchmark noise, not a correctness requirement.

---

## Section 8: Operation Costs — GET, SET, DEL

---

**Q: Why is SET slower than GET? Where does DEL fit?**

The ranking from fastest to slowest: **GET < DEL < SET**.

**GET** only reads and reorders:
```
lock shard → hashmap lookup → check TTL → move node to tail (4 pointer rewrites) → unlock
```
No memory allocation. No string copy. ~200ns of pure pointer work.

**DEL** frees memory:
```
lock shard → hashmap lookup → unlink node from list (4 pointer rewrites) → hashmap erase → delete node → unlock
```
The `delete node` call talks to the memory allocator (freeing heap memory is not free). Slightly slower than GET because of that deallocation step.

**SET is the most expensive** because it can involve all of the following:
1. **Heap allocation** (`new Node()`) — the memory allocator has its own internal locks under concurrent load
2. **String copy** — the value is copied into the new node; large values = more time
3. **Hashmap insert** — may trigger a rehash if the load factor is too high (amortized O(1) but occasionally O(n))
4. **Eviction** — when the cache is full (which happens almost immediately under heavy SET), every SET must first evict the LRU node, which is essentially a DEL operation, before doing the insert

So at worst, a SET = DEL (eviction) + GET (reorder) + allocation + string copy — all inside the same lock hold. This is why the lock is held significantly longer per SET than per GET, which causes more contention between threads and lower QPS under write-heavy workloads.

---

## Section 9: Workload Selection for Experiments

---

**Q: Why is the optimal shard count found using 95% GET, and why would 50/50 or 80% SET give the wrong answer?**

The shard experiment is trying to answer: "Does adding more shards reduce thread contention?" To measure contention clearly, you need a workload where contention is the loudest signal and everything else is quiet.

**Why 95% GET works:**
GET is very fast (~200ns inside the lock). Threads finish their operation and immediately try to acquire the lock again. This creates a high rate of lock collision attempts — contention is the dominant bottleneck. When you increase shard count, threads spread across more independent locks, collisions drop, and QPS rises clearly. The shard count's effect is directly visible.

**Why 80% SET gives the wrong answer:**
SET holds the lock for ~2000ns (10× longer). Threads spend most of their time *inside* the lock doing work, not competing to *acquire* it. Even with 1 shard, threads rarely collide because each one is busy inside for so long. You'd see barely any QPS change as you increase shard count and wrongly conclude "sharding doesn't help" — when in fact it does help, you just can't see it through the noise of SET being inherently slow.

**Why 50/50 gives a weaker signal:**
Half the operations are slow (SET), which dilutes the contention signal. The optimal shard count you'd find would be artificially lower than the true optimal. Usable but not as clean.

**The principle:** To measure the effect of sharding, use the workload that makes sharding's benefit loudest — and that is GET-heavy, because GETs are so fast that contention is the *only* bottleneck.

---

**Q: Why is the saturation point found using 50/50, and why would 95% GET or 80% SET give the wrong answer?**

The saturation experiment is trying to answer: "At what connection count does the server genuinely run out of capacity?" The answer needs to be an honest, real-world limit — not the best-case limit and not the worst-case limit.

**Why 95% GET gives a wrong (too optimistic) saturation point:**
GETs are fast. The server handles them easily even under high concurrency. You might find the server saturates at 256 connections. But if the real production workload is 50/50, the server actually saturates at 64 connections. You've set your operating configuration to 256 connections — which is above the real saturation point. Under production load, p99 will be terrible.

**Why 80% SET gives a wrong (too pessimistic) saturation point:**
SETs are slow. The server struggles even with 32 connections and you conclude the saturation point is 32. But a real mixed workload would let the server comfortably handle 128 connections. You've underutilized your server — clients wait in queue unnecessarily.

**Why 50/50 gives the right answer:**
It is balanced and realistic — not artificially easy, not artificially hard. The saturation point you find here is the honest capacity limit. If 64 connections is the saturation point at 50/50, then:
- At 95% GET you'll be well under saturation (safe headroom)
- At 80% SET you'll be near or at saturation — and now you know that and can plan for it

**The principle:** To find a capacity limit that holds across all workloads, use the balanced middle-ground workload. It gives you the most conservative honest limit. Finding it on an easy workload gives you false confidence; finding it on the hardest workload gives you false pessimism.

