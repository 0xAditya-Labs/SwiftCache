// TODO (Antigravity, Phase 1 — write these BEFORE moving to Phase 2):
// - Fill past capacity, confirm the correct (least-recently-used) key
//   was evicted.
// - get() on a key, then fill to capacity again — confirm the
//   just-accessed key survives (it was promoted to most-recently-used).
// - put() on an already-existing key — confirm the value updates AND no
//   duplicate node/entry is created.
// - After several eviction cycles, confirm no crash/corruption (this is
//   where the "dangling head/tail pointer" bug class would surface) —
//   run this whole file under ENABLE_ASAN=ON.
