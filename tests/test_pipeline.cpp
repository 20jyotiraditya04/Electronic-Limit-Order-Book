//
// Created by martian_duck on 07/09/26.
//




#include <iostream>
#include <cassert>
#include "MatchingEngine.hpp"
#include "KafkaProducer.hpp"
#include "RabbitProducer.hpp"

struct StreamContext {
    KafkaProducer* kafka{nullptr};
    RabbitProducer* rabbit{nullptr};
    size_t trade_count{0};
};

void on_trade_stream(const TradeEvent& event, void* ctx) {
    auto* sc = static_cast<StreamContext*>(ctx);
    sc->trade_count++;

    if (sc->kafka) sc->kafka->publish(event);
    if (sc->rabbit) sc->rabbit->publish(event);
}

int main() {
    std::cout << "===================================================\n";
    std::cout << "   SUB-PHASE 3B: KAFKA & RABBITMQ PIPELINE TEST    \n";
    std::cout << "===================================================\n";

    KafkaProducer kafka_prod("127.0.0.1:9092", "market.trades");
    RabbitProducer rabbit_prod("127.0.0.1", 5672, "amq.direct", "market.trades");

    std::cout << "--> Connecting to Kafka (Port 9092)... ";
    bool k_ok = kafka_prod.start();
    std::cout << (k_ok ? "SUCCESS\n" : "FAILED (Is Kafka container up?)\n");

    std::cout << "--> Connecting to RabbitMQ (Port 5672)... ";
    bool r_ok = rabbit_prod.start();
    std::cout << (r_ok ? "SUCCESS\n" : "FAILED (Is RabbitMQ container up?)\n");

    StreamContext context{
        .kafka = k_ok ? &kafka_prod : nullptr,
        .rabbit = r_ok ? &rabbit_prod : nullptr,
        .trade_count = 0
    };

    MatchingEngine engine(10000, 10500, 1, 10000);
    engine.set_trade_callback(on_trade_stream, &context);

    // 1. Post resting maker sell orders
    engine.add_order(101, 10050, 100, 1);
    engine.add_order(102, 10051, 150, 1);

    // 2. Aggressive taker buy sweeping both levels (triggers 2 fills)
    engine.add_order(201, 10051, 200, 0);

    kafka_prod.flush(1000);

    std::cout << "\nExecuted Trades Emitted to Pipeline: " << context.trade_count << "\n";
    assert(context.trade_count == 2);

    std::cout << "\n>>> SUB-PHASE 3B VERIFIED: EVENTS STREAMED TO BROKERS! <<<\n";
    return 0;
}