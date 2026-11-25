#pragma once
#include <grpcpp/grpcpp.h>
#include <mutex>
#include <memory>
#include <string>
#include "order_entry.grpc.pb.h"
#include "MatchingEngine.hpp"

class OrderEntryServiceImpl final : public elob::OrderEntry::Service {
private:
    MatchingEngine& engine_;
    std::mutex engine_mutex_;

public:
    explicit OrderEntryServiceImpl(MatchingEngine& engine) : engine_(engine) {}

    grpc::Status SubmitOrder(grpc::ServerContext* /*context*/,
                             const elob::SubmitOrderRequest* request,
                             elob::SubmitOrderResponse* response) override {
        uint8_t side = (request->side() == elob::Side::BUY) ? 0 : 1;

        bool accepted = false;
        {
            std::lock_guard<std::mutex> lock(engine_mutex_);
            accepted = engine_.add_order(
                request->order_id(),
                request->price(),
                request->qty(),
                side
            );
        }

        response->set_accepted(accepted);
        response->set_order_id(request->order_id());
        return grpc::Status::OK;
    }

    grpc::Status CancelOrder(grpc::ServerContext* /*context*/,
                             const elob::CancelOrderRequest* request,
                             elob::CancelOrderResponse* response) override {
        bool cancelled = false;
        {
            std::lock_guard<std::mutex> lock(engine_mutex_);
            cancelled = engine_.cancel_order(request->order_id());
        }

        response->set_cancelled(cancelled);
        response->set_order_id(request->order_id());
        return grpc::Status::OK;
    }
};