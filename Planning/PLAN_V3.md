# SwiftCache — Antigravity Handoff Kit

Paste SECTION A once, at the start of your Antigravity session. Then paste ONE phase from SECTION B at a time, waiting for each to complete before moving to the next.

---

## SECTION A — Context Prompt (paste this first, once)

```
You're working in an existing repo called SwiftCache — a thread-safe, concurrent,
in-memory LRU cache server in C++ over raw TCP, with a custom RESP-inspired text
protocol. Think "a small, understandable Redis," not a REST API.

The repo already has a full file structure with headers, interfaces, and inline
TODO comments marking what each file needs and which build phase it belongs to —
but ZERO logic is implemented yet. Before writing anything:

1. Read README.md in full — it has the Input/Output spec, directory structure
   explanation, and the Architecture Decisions & Tradeoffs table. That table is
   the source of truth for every design choice — don't deviate from it without
   asking me first.
2. Read config/config.h — this is "the Decisions Block." It's the single place
   architecture choices live (IO model, lock granularity, shard count, thread
   count, etc). Every other file should stay agnostic to these choices except
   main.cpp, which reads this file to decide what to construct.
3. Read src/core/icache.h and src/io/iserver.h — these are the two plug-in
   interfaces. Every concrete class (GlobalLockCache, ShardedCache,
   ThreadPoolServer, EpollServer) implements one of these. The rest of the
   codebase (protocol/, ttl/) only ever depends on these interfaces, never on
   a concrete class directly.
4. Every other .h file has a "TODO (Antigravity, Phase N)" comment block
   explaining exactly what to build in that file and any known bugs/gotchas
   to avoid. Read the TODO before implementing anything in that file.

IMPORTANT — build in main.cpp will fail to compile unless BOTH branches of
every `if constexpr` in main.cpp have real classes with real method bodies,
even if we only intend to use one branch right now. Since I want to defer
real implementation of GlobalLockCache and EpollServer:
  - Give every method on GlobalLockCache and EpollServer a minimal stub body
    that compiles cleanly but throws std::runtime_error("<ClassName> not yet
    implemented") if actually called. Do NOT leave them with no body at all
    (that won't link) and do NOT implement real logic in them yet — just
    enough to compile.
  - ShardedCache and ThreadPoolServer (the config's current active choices)
    DO need real, full implementations — these are in scope now.

We will build this in phases. I will paste one phase prompt at a time from
our existing phase-prompt document. Do not jump ahead to a phase I haven't
pasted yet. After each phase, explain what you built and why, in plain
terms, so I can verify I understand every line before continuing.

Confirm you've read README.md, config/config.h, icache.h, and iserver.h,
and summarize the plug-in model back to me in 3-4 sentences before we start
Phase 1.



CORE DESIGN (do not deviate without being asked):
- Storage: key -> value pairs only (strings). No nested types, no lists/sets as values.
- Eviction policy: LRU (least recently used), capacity-bounded.
- Data structure: std::unordered_map<Key, Node*>  +  a CUSTOM (hand-written,
  not std::list) intrusive doubly linked list for O(1) recency reordering and
  O(1) eviction. Node holds key, value, expiry, prev*, next*. One map, not two.
- TTL: lazy expiration (check on access) + a background reaper thread that
  periodically sweeps expired keys. Both, not just one.
- Protocol: simple text protocol over TCP, e.g. `SET key value ttl\r\n`,
  `GET key\r\n`, `DEL key\r\n`, response `+OK\r\n` / `$value\r\n` / `(nil)\r\n`.
  Parsing must handle partial reads (a command can arrive split across multiple
  TCP reads) — buffer per connection, don't assume one read() = one command.

CURRENT DECISIONS BLOCK (see below — reference this exact block in every phase,
it is the single source of truth for architecture choices):
  IO_MODEL         = THREAD_POOL      (options: THREAD_POOL | EPOLL)
  LOCK_GRANULARITY = SHARDED          (options: GLOBAL | SHARDED)
  NUM_SHARDS       = 16               (only used if LOCK_GRANULARITY = SHARDED)
  THREAD_COUNT     = 4x CPU cores     (only used if IO_MODEL = THREAD_POOL)
  PERSISTENCE      = NONE             (options: NONE | SNAPSHOT)

OUT OF SCOPE — do not implement unless explicitly asked in a later phase:
- Any HTTP/REST layer or frontend/UI
- Authentication/auth tokens
- Multi-machine replication or distributed sharding
- Value types other than strings (no lists, sets, hashes as values)
- AOF/write-ahead-log persistence (SNAPSHOT only, and only if asked)

We will build this in phases. I will paste one phase prompt at a time. Do not
jump ahead to later phases. 
1) After each phase, explain what you built and why,
in plain terms, so I can verify I understand every line before we continue.
2) Use comments to explain what each function is doing (custom functions and one that are used from libraries except iostream and standards containers) but dont over comment
3) Suggest any minor improvements if and only if you feel its needed for this project at end 
```

---

## SECTION B — Phase Prompts (paste one at a time)

### Phase 1 — Core cache engine (single-threaded, no networking yet)
```
Build ONLY the in-memory LRU cache engine — no networking, no threads yet.

- unordered_map<string, Node*> where Node = {key, value, expiry_timestamp,
  prev*, next*} — a single map, not two.
- Custom intrusive doubly linked list (hand-written prev/next pointers on
  Node itself, not std::list) for O(1) move-to-front and O(1) evict-tail.
- Operations: get(key), put(key, value, ttl_seconds = 0 meaning no expiry),
  del(key). get()/put() on an existing key must move that node to the
  most-recently-used end in O(1).
- On put() past capacity, evict the least-recently-used node: remove from
  both the map and the list, and properly free the Node's memory (no leaks).
- When removing any node (via get()-reorder or eviction), correctly update
  BOTH neighbors' pointers — including resetting the new head/tail's
  now-dangling pointer to NULL. This is a common bug spot — double check it.
- No TTL logic yet beyond storing the expiry_timestamp field — expiration
  checks come in a later phase.
- Write unit tests: capacity eviction evicts the correct key, get() promotes
  recency correctly, repeated puts to the same key update value without
  duplicating the node.
- Compile with AddressSanitizer and confirm no leaks/use-after-free on the tests.
```

### Phase 2 — Wire protocol + single-threaded TCP server
```
Add a single-threaded TCP server (blocking accept/read/write, one client at
a time is fine for now) that speaks our protocol and calls the Phase 1 engine.

- Protocol: `SET key value ttl\r\n` (ttl optional, 0/omitted = no expiry),
  `GET key\r\n`, `DEL key\r\n`. Responses: `+OK\r\n`, `$<value>\r\n`,
  `(nil)\r\n`, `-ERR <message>\r\n` for malformed commands.
- Buffer bytes per connection and re-scan the FULL buffer for `\r\n` after
  every read — do not assume a single read() contains a complete command,
  since TCP can split a command across multiple reads.
- Test manually with `nc localhost <port>` sending raw commands by hand.
```

### Phase 3 — Concurrency (per current Decisions Block)
```
Add concurrent client handling per the Decisions Block above.

If IO_MODEL = THREAD_POOL:
- Fixed-size thread pool (size = THREAD_COUNT from the Decisions Block).
  Each worker thread owns blocking accept/read for its assigned connection(s).

If IO_MODEL = EPOLL:
- Single (or small fixed number of) event-loop thread(s) using epoll_wait,
  non-blocking sockets, per-connection read buffers. Parsed commands are
  handed to a small worker thread pool for cache-engine execution so the
  event loop thread never blocks on a lock.

Then, regardless of IO_MODEL, add locking per LOCK_GRANULARITY:

If LOCK_GRANULARITY = GLOBAL:
- One mutex guarding the entire Phase 1 engine (map + list together, not
  separately — the lock must cover the full logical operation).

If LOCK_GRANULARITY = SHARDED:
- NUM_SHARDS independent instances of the Phase 1 engine, each with its own
  mutex and its own LRU list (approximate global LRU, not exact — this is a
  known, accepted tradeoff, not a bug). Route each key via
  hash(key) % NUM_SHARDS to its shard before locking.

Note: ShardedCache is the only concurrency implementation to build fully
right now — GlobalLockCache should already be a compiling stub (see
onboarding prompt). Do not implement GlobalLockCache's real logic unless
I explicitly ask for it later.


Compile and run with ThreadSanitizer (-fsanitize=thread) against a concurrent
test (many threads/connections hammering GET/SET/DEL) — must be clean before
we move on.
```

### Phase 4 — TTL: lazy + active reaper
```
Add TTL expiration on top of Phase 3.

- Lazy: on any get(), if expiry_timestamp has passed, treat the key as
  absent, remove it from the map/list, and return nil — do this check under
  the same lock/shard-lock as the rest of the operation.
- Active: a background reaper thread that wakes on an interval (e.g. every
  1 second via a condition variable, not busy-looping) and sweeps expired
  keys. If LOCK_GRANULARITY = SHARDED, the reaper must take each shard's
  lock in turn while sweeping that shard, and must not hold multiple shard
  locks at once (avoid deadlock/lock-ordering issues).
- Test: SET with a short TTL, confirm GET returns nil after expiry, confirm
  the reaper removes it from internal state even without a GET (verify via
  an internal size/debug command or test hook).
```

### Phase 5 — Benchmark harness
```
Build a load-testing client (separate binary/script from the server) that:
- Opens N concurrent connections to the server.
- Fires a mix of SET/GET commands for a configurable duration.
- Measures and reports QPS, and p50/p95/p99 latency (not just average).- Discards a brief warm-up period from the results.

Run it against the current build (record numbers), 
then re-run after any
tuning we do (e.g. thread count or shard count changes) so we have a
reproducible before/after comparison. Client and server must run as separate
processes — do not benchmark them competing for the same CPU cores if
possible.
```

### Phase 6 — Package for a live demo (no Docker required)
```
Package the server so it can run on a plain Ubuntu VM I control via SSH:
- A simple build script (compile with -O2 -pthread and any needed flags).
- A short README section: how to start the server, how to configure port/
  capacity/thread-count/shard-count, and example nc commands to test it live.
- List the Decisions Block values that were actually used in this build,
  and the Phase 5 before/after benchmark numbers, in the README.
```

---

## How to swap a decision later (e.g. THREAD_POOL → EPOLL)

Edit ONLY the Decisions Block value in Section A, then re-paste Phase 3 (and
only Phase 3 — Phases 1, 2, 4, 5, 6 don't reference IO_MODEL/LOCK_GRANULARITY
directly, since the cache engine and protocol layer are decision-agnostic by
design). If you also want to change NUM_SHARDS or THREAD_COUNT, same rule:
edit the block, re-run Phase 3, re-run Phase 5 to get fresh benchmark numbers.



TODO :-
      Readme' s future plan + Deployment