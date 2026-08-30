#include "threadpool_server.h"
#include "../protocol/parser.h"
#include "../protocol/response.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <iostream>
#include <stdexcept>

ThreadPoolServer::ThreadPoolServer(size_t thread_count) : thread_count_(thread_count) {}

void ThreadPoolServer::start(ICache* cache, int port) {
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) throw std::runtime_error("socket failed");

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port);

    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        throw std::runtime_error("bind failed");
    }

    if (listen(server_fd, 128) < 0) {
        throw std::runtime_error("listen failed");
    }

    std::cout << "Server listening on port " << port << " (single-threaded for Phase 2)...\n";

    while (true) {
        int client_socket = accept(server_fd, nullptr, nullptr);
        if (client_socket < 0) continue;

        CommandParser parser;
        char buf[1024];

        while (true) {
            ssize_t bytes_read = read(client_socket, buf, sizeof(buf));
            if (bytes_read <= 0) break; // Client disconnected or error

            parser.feed(std::string(buf, bytes_read));

            while (auto cmd_opt = parser.try_extract_command()) {
                Command cmd = cmd_opt.value();
                std::string response;

                if (cmd.type == CommandType::GET) {
                    auto val = cache->get(cmd.key);
                    if (val) response = Response::value(*val);
                    else response = Response::nil();
                } else if (cmd.type == CommandType::SET) {
                    cache->put(cmd.key, cmd.value, cmd.ttl_seconds);
                    response = Response::ok();
                } else if (cmd.type == CommandType::DEL) {
                    cache->del(cmd.key);
                    response = Response::ok();
                } else {
                    response = Response::error("unknown or malformed command");
                }

                write(client_socket, response.c_str(), response.length());
            }
        }
        close(client_socket);
    }
}
