# SwiftCache — 1-Day Build Plan (vibecode + understand)

Goal: end today with working code, real benchmark numbers, and the ability to explain every line under interview pressure.

---

## Step 0 — Lock these 5 decisions BEFORE prompting Antigravity (30 min, on paper/notes app)

Don't let the agent implicitly decide these. Write down your answer to each — this becomes your interview script later.

| Decision | Today's call | One-line reason |
|---|---|---|
| Concurrency model | Thread pool + **sharded locks** (N mutexes, key hashed to a shard) | Global mutex first for correctness, shard once benchmarked — gives you the "before/after" story |
| I/O model | Thread pool with blocking sockets (skip epoll today) | epoll is a stretch goal / "future work" answer — thread pool is defensible and fast to build correctly |
| Core structure | Custom hashmap (array of buckets, chaining) + intrusive doubly linked list | This is your signature DS decision — must be from-scratch, not `std::unordered_map` |
| TTL | Lazy check on GET + active reaper thread sweeping every ~1s | Matches Redis's real approach, gives you a real memory-vs-CPU tradeoff to explain |
| Protocol | Simple text protocol, RESP-inspired (`SET key val ttl\r\n`, `+OK\r\n`) | Fast to parse, easy to demo with `nc`/telnet, still "not HTTP" |

---

## Step 1 (Hour 1) — Wire protocol + single-threaded server
**Prompt Antigravity for:** a basic TCP server (`socket/bind/listen/accept`), one client at a time, parses your text protocol, echoes back a hardcoded response.
**You must understand:** the exact byte flow — `accept()` gives you a new fd, `read()` can return partial data (TCP is a stream, not messages), how you're detecting a full command (delimiter-based parsing).
**Test:** connect with `nc localhost <port>`, send a raw command by hand.

## Step 2 (Hour 2) — Core data structure, no networking yet
**Prompt for:** the hashmap (array + chaining, your own hash function or `std::hash` wrapped) + intrusive doubly linked list (nodes have `prev`/`next` pointers directly, no `std::list` allocation).
**You must understand:** how a GET moves a node to the front in O(1) with pointer surgery, how eviction pops the tail node in O(1), how the hashmap and list stay in sync (map stores pointers *into* list nodes).
**Test:** pure unit tests — SET past capacity, confirm correct key evicted, confirm GET updates recency.

## Step 3 (Hour 3) — Wire it together + TTL
**Prompt for:** connect the protocol parser from Step 1 to the cache from Step 2. Add TTL: store expiry timestamp per node, check-on-access (lazy) + background reaper thread.
**You must understand:** why lazy-only leaks memory (key never GET'd again = stays forever), what the reaper thread locks while it sweeps and why that's a contention risk.
**Test:** SET with 2s TTL, confirm GET returns nil after 3s.

## Step 4 (Hour 4) — Concurrency: correctness first
**Prompt for:** thread pool accepting multiple connections, ONE global mutex around all cache operations first.
**You must understand:** exactly which lines are inside the critical section and why — if you can't point to the lock/unlock boundary and say why it's there, you don't own this code yet.
**Test:** run ThreadSanitizer (`-fsanitize=thread`) — must be clean before you trust anything past this point.

## Step 5 (Hour 5) — Benchmark the baseline
**Prompt for (or write yourself):** a simple concurrent load-generator (multiple threads/processes opening connections, firing SET/GET, measuring latency percentiles) — or use `redis-benchmark`-style tooling adapted to your protocol.
**Run it from the start with the global mutex.** Record QPS + p50/p99. This is your "before" number.
**Critical:** run the load generator on a **separate process** at minimum (separate machine if you have one available) — same-box benchmarking is the #1 thing that makes numbers meaningless to an interviewer.

## Step 6 (Hour 6) — Shard the lock, benchmark again
**Prompt for:** replace the global mutex with N mutexes, each guarding a shard of the hashmap (key's hash mod N picks the shard). LRU list gets trickier here — simplest correct approach: one list per shard too (N independent LRU sub-caches), not one global list. Mention this simplification explicitly as a tradeoff (approximate global LRU vs. exact) — it's a legitimate, defensible design choice, not a shortcut you hide.
**Re-run the same benchmark.** Record the "after" number. This delta is your resume bullet, now backed by real data.

## Step 7 (remaining time) — Package + polish
- Dockerfile (multi-stage build)
- README: protocol spec, architecture diagram (even ASCII), the decision table from Step 0, before/after benchmark table
- If time remains: quick EC2 deploy so you have a live demo link; otherwise "runs locally via Docker, deploy scripted" is a fine honest state for day 1

---

## The line you should NOT cross today
Don't let Antigravity generate the sharded-lock + reaper-thread interaction in one shot without reading it. That's the exact spot where subtle races hide (reaper thread and a client thread touching the same shard). Read that section slowly — it's also the single most likely thing an interviewer drills into, because it's the most interesting part of the whole project.