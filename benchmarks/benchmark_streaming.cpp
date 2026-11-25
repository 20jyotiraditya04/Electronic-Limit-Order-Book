#include<iostream>
#include<vector>
#include<chrono>
#include<algorithm>
#include<iomanip>
#include<cstring>
#include "TradeEvent.hpp"
#include "KafkaProducer.hpp"
#include "RabbitProducer.hpp"

struct StreamBenchResult {
    std::string broker_name;
    double throughput_msg_sec{0.0};
    double p50_us{0.0};
    double p90_us{0.0};
    double p99_us{0.0};
    double total_time_sec{0.0};
};

StreamBenchResult benchmark_kafka(size_t num_events) {
    KafkaProducer producer("127.0.0.1:9092","market/trades");
    if (!producer.start()) {
        std::cerr<<"Kafka Producer failed to start!\n";
        return {"Kafka (KRaft)",0,0,0,0,0};
    }

    std::vector<double> latencies;
    latencies.reserve(num_events);
    TradeEvent event{};
    event.timestamp_ns=1700000000;
    event.price=10050;
    event.qty=10;
    event.taker_side=0;


    auto t_start=std::chrono::steady_clock::now();
    for (size_t i=0; i<num_events; i++) {
        event.match_id=i+1;
        event.maker_order_id=1000+i;
        event.taker_order_id=5000+i;

        auto t0=std::chrono::steady_clock::now();
        producer.publish(event);
        auto t1=std::chrono::steady_clock::now();

        double elapsed=std::chrono::duration<double,std::micro>(t1-t0).count();
        latencies.push_back(elapsed);
    }

    producer.flush(3000);

    auto t_end=std::chrono::steady_clock::now();
    double total_sec=std::chrono::duration<double>(t_end-t_start).count();
    std::sort(latencies.begin(),latencies.end());

    return {
        "Kafka (KRaft)",
        static_cast<double>(num_events)/total_sec,
        latencies[static_cast<size_t>(latencies.size()*0.50)],
        latencies[static_cast<size_t>(latencies.size()*0.90)],
        latencies[static_cast<size_t>(latencies.size()*0.99)],
        total_sec
    };

}




StreamBenchResult benchmark_rabbitmq(size_t num_events) {
    RabbitProducer producer("127.0.0.1",5672,"amq.direct","market.trades");
    if (!producer.start()) {
        std::cerr<<"RabbitMQ Producer failed to start!\n";
        return {"RabbitMQ",0,0,0,0,0};

    }

    std::vector<double> latencies;

    latencies.reserve(num_events);

    TradeEvent event{};
    event.timestamp_ns=1700000000;
    event.price=10050;
    event.qty=10;
    event.taker_side=0;

    auto t_start=std::chrono::steady_clock::now();

    for (size_t i=0;i<num_events;i++) {
        event.match_id=i+1;
        event.maker_order_id=1000+i;
        event.taker_order_id=5000+i;

        auto t0=std::chrono::steady_clock::now();
        producer.publish(event);
        auto t1=std::chrono::steady_clock::now();

        double elapsed=std::chrono::duration<double,std::micro>(t1-t0).count();
        latencies.push_back(elapsed);
    }

    auto t_end=std::chrono::steady_clock::now();
    double total_sec=std::chrono::duration<double>(t_end-t_start).count();
    std::sort(latencies.begin(),latencies.end());

    return{
        "RabbitMQ",
        static_cast<double> (num_events)/total_sec,
        latencies[static_cast<size_t>(latencies.size()*0.50)],
        latencies[static_cast<size_t>(latencies.size()*0.90)],
        latencies[static_cast<size_t>(latencies.size()*0.99)],
        total_sec
    };
}

int main() {
    const size_t num_events{100};
    std::cout << "=========================================================================\n";
    std::cout << "   SUB-PHASE 3C: EVENT STREAMING BENCHMARK (KAFKA VS. RABBITMQ)         \n";
    std::cout << "   Streaming " << num_events << " Fixed-Width POD TradeEvents                       \n";
    std::cout << "=========================================================================\n\n";

    std::cout << "--> Running Kafka benchmark..." << std::flush;
    auto k_res = benchmark_kafka(num_events);
    std::cout << " Completed in " << std::fixed << std::setprecision(2) << k_res.total_time_sec << "s\n";

    std::cout << "--> Running RabbitMQ benchmark..." << std::flush;
    auto r_res = benchmark_rabbitmq(num_events);
    std::cout << " Completed in " << std::fixed << std::setprecision(2) << r_res.total_time_sec << "s\n\n";

    std::cout << std::string(80, '=') << "\n";
    std::cout << std::left << std::setw(18) << "Broker Engine"
              << std::right << std::setw(20) << "Throughput (msg/s)"
              << std::setw(14) << "p50 (us)"
              << std::setw(14) << "p90 (us)"
              << std::setw(14) << "p99 (us)"
              << "\n";
    std::cout << std::string(80, '-') << "\n";

    for (const auto& r : {k_res, r_res}) {
        std::cout << std::left << std::setw(18) << r.broker_name
                  << std::right << std::setw(20) << std::fixed << std::setprecision(0) << r.throughput_msg_sec
                  << std::setw(14) << std::fixed << std::setprecision(2) << r.p50_us
                  << std::setw(14) << r.p90_us
                  << std::setw(14) << r.p99_us
                  << "\n";
    }
    std::cout << std::string(80, '=') << "\n\n";

    return 0;
}
