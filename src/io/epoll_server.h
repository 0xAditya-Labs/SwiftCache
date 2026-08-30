#pragma once
#include "iserver.h"

// Config::io_mode == IOMode::EPOLL implementation. FUTURE SCOPE — build
// this when ready to move past the thread-pool model (see README >
// Future Scope). Implements the SAME IServer interface, so main.cpp
// needs ZERO changes to switch to this — just flip Config::io_mode and
// rebuild.
class EpollServer : public IServer {
public:
    void start(ICache* cache, int port) override;
};

// TODO (Antigravity, future phase — do not build until asked):
// - Single event-loop thread: epoll_create, epoll_wait, non-blocking
//   accept()/read()/write().
// - Per-connection CommandParser instance, keyed by fd (a map<fd,
//   CommandParser>), since reads can return partial commands.
// - Hand each fully-parsed Command to a small worker thread pool for
//   execution against `cache`, so the event-loop thread itself never
//   blocks on a cache lock — keeps the loop responsive to all other fds.
