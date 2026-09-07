//
// Created by martian_duck on 07/09/26.
//

#ifndef ELECTRONIC_LIMIT_ORDER_BOOK_RABBITPRODUCER_HPP
#define ELECTRONIC_LIMIT_ORDER_BOOK_RABBITPRODUCER_HPP

#endif //ELECTRONIC_LIMIT_ORDER_BOOK_RABBITPRODUCER_HPP




#pragma once
#include <amqp.h>
#include <amqp_tcp_socket.h>
#include <string>
#include <iostream>
#include <cstring>
#include "TradeEvent.hpp"

class RabbitProducer {
private:
    std::string host_;
    int port_;
    std::string exchange_;
    std::string routing_key_;
    amqp_connection_state_t conn_{nullptr};
    amqp_socket_t* socket_{nullptr};

public:
    RabbitProducer(std::string host = "127.0.0.1", int port = 5672,
                   std::string exchange = "amq.direct", std::string routing_key = "market.trades")
        : host_(std::move(host)), port_(port),
          exchange_(std::move(exchange)), routing_key_(std::move(routing_key)) {}

    ~RabbitProducer() {
        disconnect();
    }

    bool start() {
        conn_ = amqp_new_connection();
        socket_ = amqp_tcp_socket_new(conn_);
        if (!socket_) return false;

        int status = amqp_socket_open(socket_, host_.c_str(), port_);
        if (status != AMQP_STATUS_OK) return false;

        amqp_rpc_reply_t reply = amqp_login(conn_, "/", 0, 131072, 0, AMQP_SASL_METHOD_PLAIN, "guest", "guest");
        if (reply.reply_type != AMQP_RESPONSE_NORMAL) return false;

        amqp_channel_open(conn_, 1);
        reply = amqp_get_rpc_reply(conn_);
        return (reply.reply_type == AMQP_RESPONSE_NORMAL);
    }

    bool publish(const TradeEvent& event) noexcept {
        if (!conn_) return false;

        amqp_bytes_t message_bytes;
        message_bytes.len = sizeof(TradeEvent);
        message_bytes.bytes = const_cast<TradeEvent*>(&event);

        amqp_basic_properties_t props{};
        props._flags = AMQP_BASIC_CONTENT_TYPE_FLAG | AMQP_BASIC_DELIVERY_MODE_FLAG;
        props.content_type = amqp_cstring_bytes("application/octet-stream");
        props.delivery_mode = 1; // Non-persistent for low-latency transmission

        int res = amqp_basic_publish(
            conn_,
            1,
            amqp_cstring_bytes(exchange_.c_str()),
            amqp_cstring_bytes(routing_key_.c_str()),
            0, 0,
            &props,
            message_bytes
        );

        return (res == AMQP_STATUS_OK);
    }

    void disconnect() noexcept {
        if (conn_) {
            amqp_channel_close(conn_, 1, AMQP_REPLY_SUCCESS);
            amqp_connection_close(conn_, AMQP_REPLY_SUCCESS);
            amqp_destroy_connection(conn_);
            conn_ = nullptr;
        }
    }
};