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

# Tests
add_executable(test_lru_cache tests/test_lru_cache.cpp)
target_link_libraries(test_lru_cache PRIVATE swiftcache_lib)

add_executable(test_ttl tests/test_ttl.cpp)
target_link_libraries(test_ttl PRIVATE swiftcache_lib)

add_executable(test_protocol_parser tests/test_protocol_parser.cpp)
target_link_libraries(test_protocol_parser PRIVATE swiftcache_lib)

add_executable(test_concurrency tests/test_concurrency.cpp)
target_link_libraries(test_concurrency PRIVATE swiftcache_lib)
