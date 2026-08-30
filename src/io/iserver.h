#pragma once
#include "../core/icache.h"

// The OTHER plug-in interface (alongside ICache). ThreadPoolServer and
// EpollServer both implement this — main.cpp only ever holds an
// IServer*. This is the swap point for Config::io_mode.
class IServer {
public:
    virtual ~IServer() = default;
    virtual void start(ICache* cache, int port) = 0; // blocking call; runs the server loop
};
