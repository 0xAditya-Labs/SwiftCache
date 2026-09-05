# Architecture: Epoll vs Thread Pool

Understanding the I/O layer of SwiftCache requires understanding how we handle incoming TCP connections. We currently use a Thread Pool, but have designed the system to support `epoll` via the `IServer` interface.

## Thread Pool (Current Architecture)
In the Thread Pool model:
1. The **Main Thread** blocks on `accept()`, waiting for new client connections.
2. When a client connects, the Main Thread hands the dedicated socket (File Descriptor / FD) to a **Worker Thread** from the pool.
3. The Worker Thread calls `read()` on the socket. If the client is slow to send data, the Worker Thread *blocks* (goes to sleep) until data arrives.
4. **Pros:** Very simple to write. Easy to debug.
5. **Cons:** A thread can only handle one connection at a time. If you have 10,000 connected clients but only 100 threads, 9,900 clients cannot be served simultaneously, even if the connected clients are doing nothing (idle). This is known as the **C10K problem**.

## Epoll (Future Architecture)
`epoll` is a Linux kernel system call designed specifically to solve the C10K problem. It allows a single thread to monitor thousands of file descriptors simultaneously and only wake up when one of them actually has data ready to read.

### The Epoll Procedure
If we flip to an `EpollServer`, the flow looks like this:

1. **The Event Loop (Main Thread):** 
   - Accepts new connections and adds their File Descriptors (FDs) to the `epoll` instance.
   - Calls `epoll_wait()`. This blocks the thread *until* any one of the thousands of connected FDs has data ready.
2. **Reading Data (Input to Parser):**
   - When `epoll_wait()` returns, it provides a list of FDs that are ready.
   - The Event Loop reads the raw bytes from the FD.
   - It appends these bytes to a connection-specific state buffer (e.g., `std::unordered_map<int, ConnectionState>`).
3. **Parsing (Output of Parser):**
   - The Event Loop checks if the buffer contains a full command (e.g., looks for `\r\n`).
   - If a full command is found, the Parser extracts the **Command** object (Action, Key, Value, TTL).
4. **Execution (Handoff):**
   - The Event Loop hands the **parsed command** (not the FD) to a Worker Thread.
   - The Worker Thread executes the command on the Cache Engine (e.g., `cache->put(...)`).
5. **Response:**
   - The Worker Thread formats the response (e.g., `+OK\r\n`).
   - The Worker Thread safely pushes this response into the socket's output queue (often using a thread-safe queue per connection, and signaling the event loop to write it via `EPOLLOUT`).

### Why do we hand off parsed commands, not raw FDs?
If the Event Loop handed the raw FD to a Worker Thread the moment data arrived, the Worker Thread might read half a command. Meanwhile, more data arrives, `epoll` fires again, and a *second* Worker Thread tries to read from the exact same socket. This causes chaotic race conditions. By letting the single Event Loop handle all raw reads and parsing, and only handing off *complete, fully parsed commands* to the workers, we guarantee thread safety.

## Why do we have a `docs/` folder?
The `docs/` folder is designed to hold architectural deep dives exactly like this one. While `README.md` is meant to be a high-level overview to hook developers and explain how to run the project, the `docs/` directory is for maintaining detailed, long-form technical documentation, protocol specifications, and benchmark plans. This proves the project is mature and maintainable by a team.
