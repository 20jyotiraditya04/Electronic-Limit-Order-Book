#include <iostream>
#include <vector>
#include <algorithm>
#include <chrono>
#include <iomanip>
#include <cassert>
#include "MatchingEngine.hpp"
#include "CpuAffinity.hpp"

struct LatencyStats {
    double mean_ns;
    uint64_t p50_ns;
    uint64_t p99_ns;
    uint64_t p999_ns;
    uint64_t max_ns;
    double throughput_ops_sec;
};

static LatencyStats run_workload(MatchingEngine& engine, size_t num_ops) {
    std::vector<uint64_t> latencies;
    latencies.reserve(num_ops);

    // Warmup pass (10,000 ops) to fault pages and warm L1/L2 caches
    for (uint64_t i = 1; i <= 10000; ++i) {
        uint32_t price = (i % 2 == 0) ? 10045 : 10055;
        uint8_t side = (i % 2 == 0) ? 0 : 1;
        engine.add_order(i, price, 10, side);
        engine.cancel_order(i);
    }

    auto bench_start = std::chrono::steady_clock::now();

    for (uint64_t i = 1; i <= num_ops; ++i) {
        uint64_t order_id = 100000 + i;
        uint32_t price = 10040 + (i % 20); // Alternates between resting and crossing
        uint8_t side = static_cast<uint8_t>(i & 1);

        auto t0 = std::chrono::steady_clock::now();
        engine.add_order(order_id, price, 10, side);
        if (i % 3 == 0) {
            engine.cancel_order(order_id);
        }
        auto t1 = std::chrono::steady_clock::now();

        latencies.push_back(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()
        );
    }

    auto bench_end = std::chrono::steady_clock::now();
    double total_sec = std::chrono::duration<double>(bench_end - bench_start).count();

    std::sort(latencies.begin(), latencies.end());
    uint64_t sum = 0;
    for (uint64_t v : latencies) sum += v;

    return LatencyStats{
        .mean_ns = static_cast<double>(sum) / num_ops,
        .p50_ns  = latencies[static_cast<size_t>(num_ops * 0.50)],
        .p99_ns  = latencies[static_cast<size_t>(num_ops * 0.99)],
        .p999_ns = latencies[static_cast<size_t>(num_ops * 0.999)],
        .max_ns  = latencies.back(),
        .throughput_ops_sec = num_ops / total_sec
    };
}

static void print_stats(const char* label, const LatencyStats& s) {
    std::cout << "\n[" << label << "]\n"
              << "  Throughput : " << std::fixed << std::setprecision(2)
              << (s.throughput_ops_sec / 1e6) << " M ops/sec\n"
              << "  Mean       : " << s.mean_ns << " ns\n"
              << "  p50        : " << s.p50_ns << " ns\n"
              << "  p99        : " << s.p99_ns << " ns\n"
              << "  p99.9      : " << s.p999_ns << " ns\n"
              << "  Max        : " << s.max_ns << " ns\n";
}

int main() {
    constexpr size_t kNumOps = 500000;

    std::cout << "===================================================\n";
    std::cout << "   PHASE 5: CORE PINNING & HOT-PATH BENCHMARK      \n";
    std::cout << "===================================================\n";

    // 1. Unpinned Baseline
    {
        MatchingEngine engine(10000, 10500, 1, 1000000);
        LatencyStats unpinned = run_workload(engine, kNumOps);
        print_stats("Unpinned OS Scheduler", unpinned);
    }

    // 2. Pinned to Physical Core 2
    {
        bool pinned = CpuAffinity::pin_current_thread(2);
        assert(pinned);
        std::cout << "\n--> Thread pinned to CPU Core: " << CpuAffinity::current_core() << "\n";

        MatchingEngine engine(10000, 10500, 1, 1000000);
        LatencyStats pinned_stats = run_workload(engine, kNumOps);
        print_stats("CPU Core Pinned (Core 2)", pinned_stats);
    }

    return 0;
}