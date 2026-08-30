// TODO (Antigravity, Phase 3, run under ENABLE_TSAN=ON):
// - Spawn many threads hammering GET/SET/DEL concurrently against the
//   same ICache instance (whichever implementation Config currently
//   selects) — must complete with zero ThreadSanitizer warnings.
// - If Config::lock_granularity == SHARDED: verify keys route to
//   consistent shards (same key always resolves to the same shard_for()
//   result across calls).
