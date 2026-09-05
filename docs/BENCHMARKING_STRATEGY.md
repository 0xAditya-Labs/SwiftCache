# Benchmarking Strategy & Test Plan

To truly prove our cache's architecture works, our load generator (`load_client.cpp`) must simulate distinct real-world user habits. This document outlines the test cases, their intended users, and how to execute them.

## System Configuration (The Benchmark Environment)
Before presenting results, always state the environment.
- **Hardware:** Local laptop (Specify cores/RAM, e.g., 8-core CPU, 16GB RAM)
- **OS:** WSL2 (Ubuntu 22.04) running on Windows.
- **Priority:** Server run with highest scheduling priority (`sudo renice -n -20 -p <PID>`) to eliminate OS context-switching noise.

## 1. The "Steady State" (Read-Heavy)
- **Traffic Pattern:** 95% GET, 5% SET. (1,000,000 requests)
- **Who uses this?** Standard web applications (News sites, Social Media profiles, Product catalogs) where data is read constantly but rarely updated.
- **What it Tests:** Read parallelism. It proves our sharded locks work beautifully, as read-heavy workloads should experience near-zero lock contention.

## 2. The "Thundering Herd" (Write Storm)
- **Traffic Pattern:** 80% SET, 20% GET. (1,000,000 requests)
- **Who uses this?** Systems experiencing sudden viral events, real-time analytics collectors, or sensor data ingestion (IoT).
- **What it Tests:** Stress-tests eviction logic and lock contention. The cache will fill up instantly, forcing the LRU engine to evict old keys on almost every single request while handling heavy lock contention across shards.

## 3. The "TTL Storm" (Volatile Data)
- **Traffic Pattern:** 50% GET, 50% SET with extremely short TTLs (1-2 seconds).
- **Who uses this?** Systems handling OTP (One-Time Passwords), live stock tickers, or real-time GPS coordinates.
- **What it Tests:** Proves the Reaper thread and Lazy Expiration don't crash the server. Tests if the background thread can cleanly delete thousands of expired keys per second while the main threads are still trying to read them.

## 4. Connection Churn (DDoS Simulation)
- **Traffic Pattern:** 10,000 clients connecting simultaneously, sending *one* command, and immediately disconnecting.
- **Who uses this?** Misconfigured microservices or malicious actors attempting a DDoS attack.
- **What it Tests:** Tests the I/O layer (Threadpool or Epoll). Proves the server doesn't leak File Descriptors (FDs) or crash when overwhelmed by thousands of TCP handshakes and teardowns.