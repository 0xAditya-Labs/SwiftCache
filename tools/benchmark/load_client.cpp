// PHASE 5 TARGET. Standalone binary — deliberately does NOT link against
// swiftcache_lib. It's a pure TCP client that knows nothing about the
// server's internals, exactly like a real client would (and exactly like
// the interviewer will assume it works).
//
// TODO (Antigravity, Phase 5):
// - Open N concurrent TCP connections to Config::port (hardcode the port
//   or take it as a CLI arg — don't #include config.h here, keep this
//   binary fully decoupled from the server's internals).
// - Fire a configurable mix of SET/GET commands for a fixed duration.
// - Record per-request latency (steady_clock before send, after response).
// - Report QPS, and p50/p95/p99 (sort the latency vector, index into it —
//   do NOT just report an average, see README > Architecture Decisions >
//   Benchmarking).
// - Discard the first ~1s of results as warm-up before computing stats.

int main() {
    return 0;
}
