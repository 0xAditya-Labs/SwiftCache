#include "threadpool_server.h"
#include "../protocol/parser.h"
#include "../protocol/response.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <functional>

ThreadPoolServer::ThreadPoolServer(size_t thread_count) : thread_count_(thread_count) {}

// Handles one client connection: reads bytes in a loop, feeds them to a
// per-connection CommandParser, executes parsed commands against the cache,
// and writes responses back. Runs entirely on its worker thread until the
// client disconnects.
static void handle_client(int client_socket, ICache* cache) {
    CommandParser parser;
    char buf[1024];

    while (true) {
        ssize_t bytes_read = read(client_socket, buf, sizeof(buf));
        if (bytes_read <= 0) break; // client disconnected or error

        parser.feed(std::string(buf, bytes_read));

        // Drain all complete commands from the buffer — there may be
        // more than one if the client sent them in a single TCP segment
        while (auto cmd_opt = parser.try_extract_command()) {
            Command cmd = cmd_opt.value();
            std::string response;

            if (cmd.type == CommandType::GET) {
                auto val = cache->get(cmd.key);
                response = val ? Response::value(*val) : Response::nil();
            } else if (cmd.type == CommandType::SET) {
                cache->put(cmd.key, cmd.value, cmd.ttl_seconds);
                response = Response::ok();
            } else if (cmd.type == CommandType::DEL) {
                cache->del(cmd.key);
                response = Response::ok();
            } else {
                response = Response::error("unknown or malformed command");
            }

            // write() may not send all bytes in one call on a busy socket;
            // for our small responses this is practically always fine
            ssize_t n = write(client_socket, response.c_str(), response.length());
            (void)n; // suppress unused-result warning
        }
    }
    close(client_socket);
}

void ThreadPoolServer::start(ICache* cache, int port) {
    // --- Set up the listening socket ---
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) throw std::runtime_error("socket() failed");

    // SO_REUSEADDR lets us rebind immediately after a restart without
    // waiting for the kernel's TIME_WAIT timeout to expire
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    // htons() converts port number from host byte order to network byte order
    address.sin_port = htons(port);

    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        throw std::runtime_error("bind() failed");
    }

    // 128 = backlog: max number of pending connections queued by the kernel
    // before it starts refusing new ones
    if (listen(server_fd, 128) < 0) {
        throw std::runtime_error("listen() failed");
    }

    std::cout << "Server listening on port " << port
              << " (thread pool, " << thread_count_ << " workers)\n";

    // --- Thread pool: shared work queue ---
    std::queue<int> connection_queue;    // holds accepted client fds
    std::mutex queue_mutex;
    std::condition_variable queue_cv;
    bool shutting_down = false;

    // Worker function: each thread loops forever, pulling client fds
    // from the shared queue and handling them one at a time
    auto worker = [&]() {
        while (true) {
            int client_fd;
            {
                std::unique_lock<std::mutex> lock(queue_mutex);
                // Block until there's a connection to handle or we're shutting down
                queue_cv.wait(lock, [&]{ return !connection_queue.empty() || shutting_down; });
                if (shutting_down && connection_queue.empty()) return;
                client_fd = connection_queue.front();
                connection_queue.pop();
            }
            handle_client(client_fd, cache);
        }
    };

    // Spawn the fixed-size worker pool
    std::vector<std::thread> workers;
    for (size_t i = 0; i < thread_count_; ++i) {
        workers.emplace_back(worker);
    }

    // --- Accept loop: runs on the main thread forever ---
    // Each accepted connection is pushed into the queue for workers to pick up
    while (true) {
        int client_socket = accept(server_fd, nullptr, nullptr);
        if (client_socket < 0) continue;

        {
            std::lock_guard<std::mutex> lock(queue_mutex);
            connection_queue.push(client_socket);
        }
        queue_cv.notify_one(); // wake one idle worker
    }

    // Unreachable in normal operation, but here for completeness
    shutting_down = true;
    queue_cv.notify_all();
    for (auto& w : workers) w.join();
    close(server_fd);
}
