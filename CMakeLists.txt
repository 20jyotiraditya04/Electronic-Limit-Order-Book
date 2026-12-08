cmake_minimum_required(VERSION 3.20)
project(Electronic_Limit_Order_Book LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Automatically locate Homebrew packages on Apple Silicon (/opt/homebrew) or Intel (/usr/local)
if(APPLE)
    execute_process(
            COMMAND brew --prefix
            OUTPUT_VARIABLE HOMEBREW_PREFIX
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
    )
    if(HOMEBREW_PREFIX)
        list(APPEND CMAKE_PREFIX_PATH "${HOMEBREW_PREFIX}")
        include_directories("${HOMEBREW_PREFIX}/include")
        link_directories("${HOMEBREW_PREFIX}/lib")
    endif()
endif()

find_package(Threads REQUIRED)
find_package(gRPC CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)

include_directories(include generated)

# Phase 1 & 2 Targets
add_executable(TestLadder tests/TestLadder.cpp)
add_executable(TestFirst tests/Test_first.cpp)
add_executable(TestSnapshot tests/Test_snapshot.cpp)
add_executable(TestCache tests/Test_cache.cpp)

add_executable(BenchmarkCaches benchmarks/benchmark_caches.cpp)
target_link_libraries(BenchmarkCaches PRIVATE Threads::Threads)

# Phase 3 Targets
add_executable(TestEvents tests/test_events.cpp)

add_executable(test_pipeline tests/test_pipeline.cpp)
target_link_libraries(test_pipeline PRIVATE rdkafka rabbitmq Threads::Threads)

add_executable(benchmark_streaming benchmarks/benchmark_streaming.cpp)
target_link_libraries(benchmark_streaming PRIVATE rdkafka rabbitmq Threads::Threads)

# Phase 4 Targets
add_executable(test_grpc
        tests/test_grpc.cpp
        include/OrderEntryServer.hpp
        generated/order_entry.pb.cc
        generated/order_entry.grpc.pb.cc
)
target_link_libraries(test_grpc PRIVATE gRPC::grpc++ protobuf::libprotobuf Threads::Threads)

add_executable(test_websocket
        tests/test_websocket.cpp
        include/WebSocketBroadcaster.hpp
)
target_link_libraries(test_websocket PRIVATE OpenSSL::SSL OpenSSL::Crypto Threads::Threads)

# Phase 5 Target (Release Optimization Enabled for Benchmarking)
add_executable(benchmark_engine
        benchmarks/benchmark_engine.cpp
        include/CpuAffinity.hpp
        include/AccountManager.hpp
)
target_compile_options(benchmark_engine PRIVATE -O3 -DNDEBUG)
target_link_libraries(benchmark_engine PRIVATE Threads::Threads)

# Live Production Arena Server
add_executable(elob_server
        src/elob_server.cpp
        include/AccountManager.hpp
        include/OrderEntryServer.hpp
        include/WebSocketBroadcaster.hpp
        include/CpuAffinity.hpp
        generated/order_entry.pb.cc
        generated/order_entry.grpc.pb.cc
)
target_compile_options(elob_server PRIVATE -O3 -DNDEBUG)
target_link_libraries(elob_server PRIVATE
        gRPC::grpc++
        protobuf::libprotobuf
        OpenSSL::SSL
        OpenSSL::Crypto
        Threads::Threads
)