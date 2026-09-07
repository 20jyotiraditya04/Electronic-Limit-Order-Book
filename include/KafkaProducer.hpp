//
// Created by martian_duck on 07/09/26.
//

#ifndef ELECTRONIC_LIMIT_ORDER_BOOK_KAFKAPRODUCER_HPP
#define ELECTRONIC_LIMIT_ORDER_BOOK_KAFKAPRODUCER_HPP

#endif //ELECTRONIC_LIMIT_ORDER_BOOK_KAFKAPRODUCER_HPP



#pragma once
#include <librdkafka/rdkafka.h>
#include <string>
#include <string_view>
#include <iostream>
#include <cstring>
#include "TradeEvent.hpp"

class KafkaProducer {
private:
    rd_kafka_t* rk_{nullptr};
    rd_kafka_topic_t* rkt_{nullptr};
    rd_kafka_conf_t* conf_{nullptr};
    std::string brokers_;
    std::string topic_name_;

public:
    KafkaProducer(std::string brokers = "127.0.0.1:9092", std::string topic = "market.trades")
        : brokers_(std::move(brokers)), topic_name_(std::move(topic)) {}

    ~KafkaProducer() {
        disconnect();
    }

    bool start() {
        char errstr[512];
        conf_ = rd_kafka_conf_new();

        if (rd_kafka_conf_set(conf_, "bootstrap.servers", brokers_.c_str(), errstr, sizeof(errstr)) != RD_KAFKA_CONF_OK) {
            std::cerr << "Kafka config error: " << errstr << "\n";
            return false;
        }

        // Optimize for sub-millisecond dispatch
        rd_kafka_conf_set(conf_, "queue.buffering.max.ms", "1", errstr, sizeof(errstr));

        rk_ = rd_kafka_new(RD_KAFKA_PRODUCER, conf_, errstr, sizeof(errstr));
        if (!rk_) {
            std::cerr << "Failed to create Kafka producer: " << errstr << "\n";
            return false;
        }

        rkt_ = rd_kafka_topic_new(rk_, topic_name_.c_str(), nullptr);
        if (!rkt_) {
            std::cerr << "Failed to create Kafka topic handle\n";
            return false;
        }
        return true;
    }

    bool publish(const TradeEvent& event) noexcept {
        if (!rk_ || !rkt_) return false;

        uint64_t key = event.maker_order_id;

        int res = rd_kafka_produce(
            rkt_,
            RD_KAFKA_PARTITION_UA,
            RD_KAFKA_MSG_F_COPY,
            const_cast<TradeEvent*>(&event), sizeof(TradeEvent),
            &key, sizeof(key),
            nullptr
        );

        if (res == -1) return false;
        rd_kafka_poll(rk_, 0);
        return true;
    }

    void flush(int timeout_ms = 1000) noexcept {
        if (rk_) rd_kafka_flush(rk_, timeout_ms);
    }

    void disconnect() noexcept {
        if (rkt_) {
            rd_kafka_topic_destroy(rkt_);
            rkt_ = nullptr;
        }
        if (rk_) {
            flush(500);
            rd_kafka_destroy(rk_);
            rk_ = nullptr;
        }
    }
};