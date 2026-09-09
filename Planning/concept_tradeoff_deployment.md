# SwiftCache — Deep Understanding Doc

Read this once, slowly. This is what you should be able to explain cold, without notes, in an interview.

---

## Part A — Every concept, explained mechanically

### A1. TCP as a byte stream (not messages)
`read()` on a socket gives you *whatever bytes have arrived so far* — could be half a command, could be three commands stuck together. There's no "message boundary" built in. You detect boundaries yourself (e.g. reading until `\r\n`). This is why naive `read()` → `parse()` code breaks under load: someone sends a command in two TCP packets, your parser gets a half-command, and you must buffer and wait for the rest.
**Interview trap:** "what if a client sends `SET foo ba` then `r 5\r\n` in two separate packets?" — if your code assumes one `read()` = one command, it breaks here.

### A2. Hashmap internals (why you built your own)
`std::unordered_map` is a hashmap: array of buckets, each bucket holds a chain (linked list) of entries that hash to the same slot (collision handling). Your own version does the same three things:
1. **Hash function** — turns key (string) into a bucket index (`hash(key) % num_buckets`).
2. **Collision handling** — chaining (each bucket is a small list) is simplest; open addressing (probe next slot) is the alternative, harder to get right with deletes.
3. **Resizing** — when load factor (entries/buckets) gets too high, rehash into a bigger table. If you skip this, your "O(1)" degrades to O(n) as the map fills.
**Why build it yourself instead of `std::unordered_map`:** you need direct control to store *pointers into your intrusive linked list* inside each bucket entry — `std::unordered_map<K, V>` doesn't naturally give you a stable pointer into an external structure the way a hand-rolled one does.

### A3. Intrusive doubly linked list (the LRU mechanism)
"Intrusive" means the prev/next pointers live *inside* the node struct itself, not in a wrapper the container manages (`std::list` allocates wrapper nodes separately — extra allocation, extra cache miss).
```
struct Node {
  string key; string value; time_t expiry;
  Node* prev; Node* next;
};
```
- **Move-to-front on access:** unlink the node from its current position (`prev->next = next; next->prev = prev`), relink at head. All pointer rewrites — O(1), no data copying.
- **Evict on capacity:** the tail node is always the least-recently-used. Unlink it, delete from hashmap too (this is why the hashmap must store a pointer *to the node*, not a copy).
**Interview trap:** "what if the node being evicted is also the one just accessed?" — walk through why move-to-front happens *before* the capacity check, so this can't happen mid-operation.

### A4. Concurrency primitives
| Primitive | What it does | When you use it |
|---|---|---|
| `std::mutex` | Only one thread in the critical section at a time | Your first, simplest correctness guarantee |
| `std::shared_mutex` (RWLock) | Many readers OR one writer, not both | Useful if GETs vastly outnumber SETs — lets reads run concurrently |
| `std::atomic<T>` | Lock-free read/modify/write on a single variable | Good for counters (hit/miss stats), not for multi-step operations like "check + evict + insert" |
| `std::condition_variable` | Lets a thread sleep until signaled | Used by the reaper thread to sleep between sweeps instead of busy-looping |

**Critical section discipline:** the lock must cover the *entire* logical operation (find node → unlink → relink → possibly evict), not just one line. Locking only the hashmap access and separately locking the list update is a classic bug — another thread can interleave between your two locked sections and corrupt state.

### A5. Sharding (lock striping)
Instead of one lock for the whole cache, split into N independent shards (`shard = hash(key) % N`), each with its own lock **and its own LRU list**. Two threads touching different shards never contend. This is *why* your QPS goes up after sharding — you've turned one serialization point into N parallel ones.
**Tradeoff you're accepting:** LRU is now "approximately global" — the true least-recently-used key across the *whole* cache might not be evicted first if it happens to live in a shard that isn't full yet. Each shard evicts its own LRU independently. This is a legitimate, real-world tradeoff (it's how you'd explain it, and it's honest — don't hide it, state it as a deliberate design choice).

### A6. TTL — lazy vs active expiration
- **Lazy:** check `expiry < now()` when a key is GET'd; if expired, treat as absent and delete then. Costs nothing until someone asks for that key.
- **Active (reaper thread):** a background thread periodically scans and removes expired keys, even if nobody's asked for them.
- **Why you need both:** lazy-only means a key nobody ever GETs again sits in memory forever past its expiry — a slow memory leak. Active-only wastes CPU scanning if TTLs are rare. Real systems (Redis) do both.
**Interview trap:** "what does the reaper thread lock, and could it collide with a client thread?" — yes, it must take the same shard lock a client GET/SET would, for the shard it's sweeping. This is genuinely the trickiest correctness spot in the whole project — know it cold.

### A7. Benchmarking methodology
- **Never average latency alone** — report p50/p95/p99. Average hides tail latency (the 1% of slow requests that actually hurts users).
- **QPS** = successful requests / wall-clock time of the test, under a fixed number of concurrent clients.
- **Client and server on separate machines/processes** — same-box benchmarking means your load generator and server fight for the same CPU cores, and your numbers measure that contention, not your server.
- **Warm-up period:** discard the first few seconds of results — caches, TCP connection setup, and OS buffers need to stabilize first.

### A8. Memory safety tooling
- **AddressSanitizer (ASan):** catches use-after-free, buffer overflows — critical since you're doing manual pointer surgery in the linked list.
- **ThreadSanitizer (TSan):** catches actual data races at runtime, even ones that "worked" in your manual testing by luck. Compile with `-fsanitize=thread`, run your concurrent test again — do this **before** you trust any benchmark number, because a race can make your "impossibly fast" number a lie (corrupted state can look like unusually cheap operations).

---

## Part B — Tradeoff decision table (what to weigh, not just what to pick)

| Decision | Option A | Option B | What to actually evaluate |
|---|---|---|---|
| Collision handling | Chaining | Open addressing | Chaining is simpler with deletes; open addressing is more cache-friendly but fiddly to get right — pick chaining, say why |
| Lock granularity | 1 global lock | N sharded locks | Contention under concurrent load vs. implementation complexity and "approximate" LRU tradeoff |
| I/O model | Thread-per-connection | epoll event loop | Simplicity + correctness speed (today) vs. scalability past thousands of connections (future work) |
| TTL strategy | Lazy only | Lazy + active reaper | Memory bloat from stale keys vs. background CPU cost |
| Read/write lock | Plain mutex | shared_mutex (RWLock) | Only worth it if reads >> writes in your workload — mention you'd measure this before switching |
| Persistence | None | Periodic snapshot | Recovery-on-restart guarantee vs. implementation time you don't have today |

---

## Part C — Deploying without Docker or AWS knowledge

You know Render/Vercel — bad news: **they're built for HTTP request/response, not a long-lived raw TCP server**, so SwiftCache won't run correctly on them (no reliable way to expose a raw TCP port to the internet through their proxy). You need a plain virtual machine with a public IP where you control the port directly. Simplest path, no Docker required:

1. **Get a free VM with a real public IP:** Oracle Cloud "Always Free" tier gives you a small VM you fully control (no time limit, unlike AWS's 12-month free trial). Sign up, launch the smallest free "Compute Instance" (Ubuntu image).
2. **SSH in** using the key pair Oracle gives you during setup (`ssh ubuntu@<public-ip>`).
3. **Install build tools:** `sudo apt update && sudo apt install build-essential git -y`
4. **Get your code onto the VM:** `git clone <your-github-repo-url>`, then `cd` in and compile (`g++ -O2 -pthread -o swiftcache *.cpp` or your actual build command).
5. **Open the port:** Oracle Cloud has a "Security List" / "Network Security Group" setting in its console — add an ingress rule allowing TCP traffic on your chosen port (e.g. 9000) from `0.0.0.0/0`. Without this step the port stays blocked even if your server is running.
6. **Run it persistently:** simplest is `tmux` — `tmux new -s swiftcache`, run your server binary inside, then detach (`Ctrl+B` then `D`) — it keeps running after you disconnect SSH. (A `systemd` service is the "proper" way, worth doing once you have time, but tmux is fine for a demo.)
7. **Test from your own laptop:** `nc <public-ip> 9000` and send a raw command — if you get a response, you're live.

This whole path avoids Docker and AWS entirely while still giving you a real, internet-reachable TCP server you can point to in an interview or demo link. Docker is worth learning *after* this is working — it's a packaging convenience, not a requirement to have something live.