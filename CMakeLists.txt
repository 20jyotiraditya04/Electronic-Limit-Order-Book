cmake_minimum_required(VERSION 3.16)
project(Electronic_Limit_Order_Book LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include_directories(include)

add_executable(TestLadder tests/TestLadder.cpp)
add_executable(TestFirst tests/Test_first.cpp)
add_executable(TestSnapshot tests/Test_snapshot.cpp)
add_executable(TestCache tests/Test_cache.cpp)
add_executable(test_pipeline tests/test_pipeline.cpp
        tests/test_grpc.cpp
)
add_executable(TestEvents tests/test_events.cpp)
add_executable(BenchmarkCaches benchmarks/benchmark_caches.cpp
        include/KafkaProducer.hpp
        include/RabbitProducer.hpp
        benchmarks/benchmark_streaming.cpp
        include/OrderEntryServer.hpp
)

target_link_libraries(test_pipeline PRIVATE rdkafka rabbitmq pthread)



cmake_minimum_required(VERSION 3.20)
project(Electronic_Limit_Order_Book CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(gRPC CONFIG REQUIRED)

include_directories(include generated)

add_executable(test_grpc
        tests/test_grpc.cpp
        include/OrderEntryServer.hpp
        generated/order_entry.pb.cc
        generated/order_entry.grpc.pb.cc
)
target_link_libraries(test_grpc PRIVATE gRPC::grpc++ protobuf::libprotobuf pthread)