cmake_minimum_required(VERSION 3.16)
project(SwiftCache CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

option(ENABLE_ASAN "Build with AddressSanitizer" OFF)
option(ENABLE_TSAN "Build with ThreadSanitizer" OFF)

if(ENABLE_ASAN)
    add_compile_options(-fsanitize=address -g)
    add_link_options(-fsanitize=address)
endif()

if(ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -g)
    add_link_options(-fsanitize=thread)
endif()

add_compile_options(-O2 -Wall -Wextra)

# Core library — everything except main(), so tests/ and tools/benchmark can
# link against the cache engine directly without pulling in main().
add_library(swiftcache_lib
    src/core/lru_cache.cpp
    src/concurrency/global_lock_cache.cpp
    src/concurrency/sharded_cache.cpp
    src/ttl/reaper.cpp
    src/protocol/parser.cpp
    src/protocol/response.cpp
    src/io/threadpool_server.cpp
    src/io/epoll_server.cpp
)
target_include_directories(swiftcache_lib PUBLIC src)
target_link_libraries(swiftcache_lib PUBLIC Threads::Threads)

add_executable(swiftcache_server src/main.cpp)
target_link_libraries(swiftcache_server PRIVATE swiftcache_lib)

add_executable(swiftcache_bench tools/benchmark/load_client.cpp)
target_link_libraries(swiftcache_bench PRIVATE Threads::Threads)

# TODO (Phase 1+): once tests/*.cpp have real content, add an add_executable
# for a test binary here (link against swiftcache_lib), or introduce a
# testing framework (Catch2/GoogleTest) if you want assertions/reporting.
