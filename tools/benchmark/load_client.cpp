// =============================================================================
// SwiftCache — Benchmark Load Client (swiftcache_bench)
// =============================================================================
// A STANDALONE binary: it has ZERO knowledge of the server's source code.
// It is a pure TCP client that speaks the same wire protocol a real application
// would use. This mirrors how an interviewer or production user would assume
// a client works — it could be written in any language.
//
// Build: compiled by CMake as 'swiftcache_bench' target (links only Threads,
//        NOT swiftcache_lib — see CMakeLists.txt line for swiftcache_bench).
//
// Usage:
//   ./swiftcache_bench \
//     --host 127.0.0.1   \
//     --port 9000        \
//     --connections 64   \
//     --duration 35      \   (total seconds, includes warmup)
//     --warmup 5         \   (discard first N seconds from statistics)
//     --get-ratio 95     \   (percentage of requests that are GETs; rest = SETs)
//     --key-space 1000000\   (number of unique keys to draw from)
//     --zipf-alpha 0.99  \   (Zipfian skew; higher = more concentrated on hot keys)
//     --ttl 0            \   (TTL seconds for SET commands; 0 = no expiry)
//
// Output: One JSON object to stdout. The orchestrating shell script captures
//         this and appends it to results/raw_results.json.
// =============================================================================

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <chrono>
#include <algorithm>
#include <numeric>
#include <random>
#include <cmath>
#include <iomanip>   // std::setprecision, std::fixed
#include <cstring>

// POSIX socket headers — Linux only (matching the server's dependency)
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <netdb.h>

// =============================================================================
// SECTION 1: Configuration
// Parsed from command-line arguments. All knobs live here — no magic numbers
// scattered through the code.
// =============================================================================

struct BenchmarkConfig {
    std::string host       = "127.0.0.1";
    int         port       = 9000;
    int         connections = 64;   // number of concurrent persistent TCP connections
    int         duration_s  = 35;   // total benchmark runtime including warmup
    int         warmup_s    = 5;    // seconds to discard from the start
    int         get_ratio   = 95;   // percentage of requests that are GETs (0-100)
    int         key_space   = 1000000; // total unique key count (Zipfian draws from this)
    double      zipf_alpha  = 0.99; // Zipfian skew parameter
    int         ttl_seconds = 0;    // TTL for SET commands; 0 = no expiry
};

// Parse CLI arguments into a BenchmarkConfig.
// Returns false and prints usage if an unknown flag is encountered.
bool parse_args(int argc, char* argv[], BenchmarkConfig& cfg) {
    for (int i = 1; i < argc - 1; i += 2) {
        std::string flag = argv[i];
        std::string val  = argv[i + 1];
        if      (flag == "--host")        cfg.host        = val;
        else if (flag == "--port")        cfg.port        = std::stoi(val);
        else if (flag == "--connections") cfg.connections = std::stoi(val);
        else if (flag == "--duration")    cfg.duration_s  = std::stoi(val);
        else if (flag == "--warmup")      cfg.warmup_s    = std::stoi(val);
        else if (flag == "--get-ratio")   cfg.get_ratio   = std::stoi(val);
        else if (flag == "--key-space")   cfg.key_space   = std::stoi(val);
        else if (flag == "--zipf-alpha")  cfg.zipf_alpha  = std::stod(val);
        else if (flag == "--ttl")         cfg.ttl_seconds = std::stoi(val);
        else {
            std::cerr << "Unknown flag: " << flag << "\n";
            std::cerr << "Usage: swiftcache_bench --host H --port P --connections N "
                         "--duration D --warmup W --get-ratio G --key-space K "
                         "--zipf-alpha A --ttl T\n";
            return false;
        }
    }
    return true;
}

// =============================================================================
// SECTION 2: Zipfian Sampler
//
// Why Zipfian? Real cache access patterns follow a power law: a small fraction
// of keys get the vast majority of traffic. Uniform distribution would make
// every key equally likely — no "hot keys" — which is unrealistic and inflates
// QPS by removing eviction pressure.
//
// Algorithm: Build a cumulative distribution function (CDF) table at
// construction — O(key_space) once. Each sample() call is O(log key_space)
// via binary search into the CDF. This keeps sampling fast enough to not
// meaningfully affect latency measurements.
//
// The probability of drawing key rank k (1 = most popular) is:
//   P(k) = (1/k^alpha) / sum(1/i^alpha for i in 1..key_space)
// With alpha=0.99, the top 10% of keys get ~80% of traffic.
// =============================================================================

class ZipfSampler {
public:
    ZipfSampler(int n, double alpha, std::mt19937& rng)
        : n_(n), rng_(rng), uniform_(0.0, 1.0)
    {
        // Build the CDF table: cdf[k] = sum of P(1) + P(2) + ... + P(k)
        // We normalize so the total sums to 1.0.
        cdf_.resize(n + 1, 0.0);
        double sum = 0.0;
        for (int i = 1; i <= n; ++i) {
            sum += 1.0 / std::pow(static_cast<double>(i), alpha);
        }
        double running = 0.0;
        for (int i = 1; i <= n; ++i) {
            running += (1.0 / std::pow(static_cast<double>(i), alpha)) / sum;
            cdf_[i] = running;
        }
    }

    // Draw one key index from the Zipfian distribution.
    // Binary search the CDF for the uniform random draw.
    int sample() {
        double u = uniform_(rng_);
        // lower_bound finds the first CDF bucket >= u
        auto it = std::lower_bound(cdf_.begin() + 1, cdf_.end(), u);
        return static_cast<int>(std::distance(cdf_.begin(), it));
    }

private:
    int                     n_;
    std::mt19937&           rng_;
    std::uniform_real_distribution<double> uniform_;
    std::vector<double>     cdf_;
};

// =============================================================================
// SECTION 3: TCP Connection Helpers
//
// open_connection(): resolves hostname and returns a connected socket fd.
//   - Uses getaddrinfo() so it works with both "127.0.0.1" and "localhost".
//   - Returns -1 on failure (caller checks and exits).
//
// send_command(): writes all bytes of `cmd` to the socket.
//   - write() may not send all bytes in one call on a loaded socket.
//   - Loops until all bytes sent (complete write).
//
// recv_line(): reads bytes until it sees "\r\n" (the protocol delimiter).
//   - Accumulates in a buffer to handle TCP partial reads correctly.
//   - Returns the full response line (without the \r\n).
// =============================================================================

int open_connection(const std::string& host, int port) {
    addrinfo hints{}, *res;
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    std::string port_str = std::to_string(port);
    if (getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0) {
        return -1;
    }

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) { freeaddrinfo(res); return -1; }

    if (connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
        close(fd); freeaddrinfo(res); return -1;
    }
    freeaddrinfo(res);
    return fd;
}

bool send_command(int fd, const std::string& cmd) {
    size_t total = 0;
    while (total < cmd.size()) {
        ssize_t sent = write(fd, cmd.c_str() + total, cmd.size() - total);
        if (sent <= 0) return false;
        total += static_cast<size_t>(sent);
    }
    return true;
}

// Read exactly one protocol response line (up to and including \r\n).
// Returns empty string on error (connection closed).
std::string recv_line(int fd, std::string& leftover) {
    // leftover holds bytes from previous reads that didn't complete a line
    while (true) {
        size_t pos = leftover.find("\r\n");
        if (pos != std::string::npos) {
            std::string line = leftover.substr(0, pos);
            leftover.erase(0, pos + 2); // consume up to and including \r\n
            return line;
        }
        // Need more bytes
        char buf[256];
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n <= 0) return ""; // connection closed or error
        leftover.append(buf, static_cast<size_t>(n));
    }
}

// =============================================================================
// SECTION 4: Value Generator
//
// All SET commands use a random 32-character alphanumeric value.
// Fixed size keeps the benchmark controlled: we're measuring lock contention
// and sharding behavior, not string allocation performance.
// Different value sizes would be a separate experiment (out of scope).
// =============================================================================

static const char CHARSET[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

std::string random_value(std::mt19937& rng) {
    std::uniform_int_distribution<int> dist(0, static_cast<int>(sizeof(CHARSET) - 2));
    std::string val(32, ' ');
    for (char& c : val) c = CHARSET[dist(rng)];
    return val;
}

// =============================================================================
// SECTION 5: Per-Thread Worker
//
// Each worker owns one persistent TCP connection. It runs a closed-loop
// benchmark: send request → wait for response → record latency → repeat.
//
// "Closed-loop" means the next request is sent only after the previous
// response is received. This lets the server be the natural throttle —
// if the server slows down, QPS drops. This measures maximum stable
// throughput rather than a fixed target rate.
//
// Latency is measured as: time_after_recv - time_before_send (end-to-end RTT,
// including TCP stack overhead). This is intentional — it is what a real
// client experiences.
//
// Warmup: latency samples before the warmup deadline are silently discarded.
// Only measurements in the [warmup_end, run_end] window are kept.
// =============================================================================

struct WorkerResult {
    std::vector<double> latencies_us; // latency in microseconds for each request
    long long           total_requests = 0;
    bool                connection_ok  = true;
};

void worker_thread(
    const BenchmarkConfig& cfg,
    std::chrono::steady_clock::time_point run_start,
    std::chrono::steady_clock::time_point warmup_end,
    std::chrono::steady_clock::time_point run_end,
    WorkerResult& result)
{
    using namespace std::chrono;

    // ── Open the TCP connection ──────────────────────────────────────────────
    int fd = open_connection(cfg.host, cfg.port);
    if (fd < 0) {
        result.connection_ok = false;
        return;
    }

    // Per-thread RNG — seeded with random_device for independence between threads
    std::mt19937 rng(std::random_device{}());

    // Bernoulli distribution: P(GET) = get_ratio/100
    // Each draw is an independent coin flip — no periodicity, no burst patterns.
    std::bernoulli_distribution is_get(cfg.get_ratio / 100.0);

    // Zipfian key sampler — built once per thread (O(key_space))
    ZipfSampler zipf(cfg.key_space, cfg.zipf_alpha, rng);

    std::string leftover; // partial response buffer for recv_line()

    // ── Main request loop ────────────────────────────────────────────────────
    while (true) {
        auto now = steady_clock::now();
        if (now >= run_end) break; // benchmark time is up

        // 1. Decide operation: GET or SET (Bernoulli trial)
        bool do_get = is_get(rng);

        // 2. Pick a key from the Zipfian distribution
        int key_idx = zipf.sample();
        std::string key = "key_" + std::to_string(key_idx);

        // 3. Format the protocol command
        std::string cmd;
        if (do_get) {
            // GET key\r\n
            cmd = "GET " + key + "\r\n";
        } else {
            // SET key value [ttl]\r\n
            cmd = "SET " + key + " " + random_value(rng);
            if (cfg.ttl_seconds > 0) {
                cmd += " " + std::to_string(cfg.ttl_seconds);
            }
            cmd += "\r\n";
        }

        // 4. Time the round-trip
        auto t_before = steady_clock::now();
        if (!send_command(fd, cmd)) break; // connection lost

        std::string response = recv_line(fd, leftover);
        if (response.empty()) break; // connection closed

        auto t_after = steady_clock::now();

        result.total_requests++;

        // 5. Record latency ONLY after warmup period has elapsed
        if (t_before >= warmup_end) {
            double latency_us = duration_cast<microseconds>(t_after - t_before).count();
            result.latencies_us.push_back(latency_us);
        }
    }

    close(fd);
}

// =============================================================================
// SECTION 6: Statistics
//
// compute_percentile(): sorts the latency vector and returns the value at
//   the given percentile rank (0-100). Sorting is done once on the caller side
//   for efficiency when multiple percentiles are needed.
//
// Why not just report average? Average latency hides tail behavior.
// Example: 99 requests at 0.4ms and 1 request at 100ms gives an average of
// 1.4ms — which sounds acceptable, but 1% of users see 100ms. p99 exposes this.
// Production SLAs are always defined in percentiles, never averages.
// =============================================================================

double compute_percentile(std::vector<double>& sorted_latencies, double percentile) {
    if (sorted_latencies.empty()) return 0.0;
    size_t idx = static_cast<size_t>(
        std::ceil((percentile / 100.0) * static_cast<double>(sorted_latencies.size())) - 1
    );
    idx = std::min(idx, sorted_latencies.size() - 1);
    return sorted_latencies[idx];
}

// =============================================================================
// SECTION 7: Main — Orchestrate All Workers and Report
// =============================================================================

int main(int argc, char* argv[]) {
    BenchmarkConfig cfg;
    if (!parse_args(argc, argv, cfg)) return 1;

    int measurement_s = cfg.duration_s - cfg.warmup_s;
    if (measurement_s <= 0) {
        std::cerr << "ERROR: duration must be greater than warmup\n";
        return 1;
    }

    // Print config summary to stderr (not stdout, so it doesn't pollute JSON output)
    std::cerr << "[bench] Starting: " << cfg.connections << " connections, "
              << cfg.duration_s << "s total (" << cfg.warmup_s << "s warmup), "
              << cfg.get_ratio << "% GET, keyspace=" << cfg.key_space << "\n";

    using clock = std::chrono::steady_clock;
    auto run_start  = clock::now();
    auto warmup_end = run_start + std::chrono::seconds(cfg.warmup_s);
    auto run_end    = run_start + std::chrono::seconds(cfg.duration_s);

    // ── Spawn one worker thread per connection ───────────────────────────────
    std::vector<WorkerResult> results(cfg.connections);
    std::vector<std::thread>  threads;
    threads.reserve(cfg.connections);

    for (int i = 0; i < cfg.connections; ++i) {
        threads.emplace_back(worker_thread,
            std::cref(cfg), run_start, warmup_end, run_end,
            std::ref(results[i]));
    }

    // ── Wait for all threads to finish ──────────────────────────────────────
    for (auto& t : threads) t.join();

    // ── Check for connection failures ────────────────────────────────────────
    int failed_connections = 0;
    for (const auto& r : results) {
        if (!r.connection_ok) ++failed_connections;
    }
    if (failed_connections > 0) {
        std::cerr << "[bench] WARNING: " << failed_connections
                  << " connection(s) failed. Is the server running on "
                  << cfg.host << ":" << cfg.port << "?\n";
    }

    // ── Aggregate all latency samples ────────────────────────────────────────
    std::vector<double> all_latencies;
    long long total_requests = 0;
    for (const auto& r : results) {
        all_latencies.insert(all_latencies.end(),
            r.latencies_us.begin(), r.latencies_us.end());
        total_requests += r.total_requests;
    }

    if (all_latencies.empty()) {
        std::cerr << "[bench] ERROR: No latency samples collected. "
                     "Did the warmup exceed the run duration?\n";
        return 1;
    }

    // Sort once — then index for any percentile we need
    std::sort(all_latencies.begin(), all_latencies.end());

    double p50_us = compute_percentile(all_latencies, 50.0);
    double p95_us = compute_percentile(all_latencies, 95.0);
    double p99_us = compute_percentile(all_latencies, 99.0);

    // QPS = measurement requests / measurement seconds
    // We divide by measurement_s (not duration_s) because warmup samples are
    // not counted in all_latencies, but total_requests counts ALL requests.
    // Approximate: use latency count as measurement proxy.
    double qps = static_cast<double>(all_latencies.size()) / static_cast<double>(measurement_s);

    // ── Output JSON to stdout ─────────────────────────────────────────────────
    // The orchestrating shell script captures this with $() and appends it to
    // results/raw_results.json. Keep this output STRICTLY JSON — no extra text.
    std::cout << "{\n"
              << "  \"connections\": "   << cfg.connections           << ",\n"
              << "  \"duration_s\": "    << measurement_s             << ",\n"
              << "  \"get_ratio\": "     << cfg.get_ratio             << ",\n"
              << "  \"ttl_seconds\": "   << cfg.ttl_seconds           << ",\n"
              << "  \"total_requests\": " << total_requests           << ",\n"
              << "  \"measured_requests\": " << all_latencies.size()  << ",\n"
              << "  \"failed_connections\": " << failed_connections   << ",\n"
              << "  \"qps\": "           << std::fixed << std::setprecision(1) << qps << ",\n"
              << "  \"p50_ms\": "        << std::fixed << std::setprecision(3) << p50_us / 1000.0 << ",\n"
              << "  \"p95_ms\": "        << std::fixed << std::setprecision(3) << p95_us / 1000.0 << ",\n"
              << "  \"p99_ms\": "        << std::fixed << std::setprecision(3) << p99_us / 1000.0 << "\n"
              << "}\n";

    std::cerr << "[bench] Done. QPS=" << static_cast<int>(qps)
              << " p50=" << p50_us/1000.0 << "ms"
              << " p99=" << p99_us/1000.0 << "ms\n";

    return 0;
}
