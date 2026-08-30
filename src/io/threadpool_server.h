#pragma once
#include "iserver.h"
#include <cstddef>

// Config::io_mode == IOMode::THREAD_POOL implementation.
class ThreadPoolServer : public IServer {
public:
    explicit ThreadPoolServer(size_t thread_count);
    void start(ICache* cache, int port) override;

private:
    size_t thread_count_;
};

// TODO (Antigravity, Phase 3 if Config::io_mode == THREAD_POOL):
// - accept() loop on the listening socket; hand each new connection to a
//   worker thread from a fixed-size pool (size = thread_count_).
// - Each worker: blocking read() into a CommandParser buffer, loop
//   try_extract_command(), execute each against `cache` (the ICache*
//   passed into start()), write the Response back, repeat until the
//   connection closes.
// - See README > Architecture Decisions > Concurrency Model for why
//   thread_count_ is typically > core count in this blocking-I/O model.
