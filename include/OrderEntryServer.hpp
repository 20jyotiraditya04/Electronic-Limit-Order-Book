#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <grpcpp/grpcpp.h>
#include "order_entry.grpc.pb.h"
#include "AccountManager.hpp"

struct EngineCommand {
    enum class Type : uint8_t { ADD = 0, CANCEL = 1 };
    Type type;
    uint64_t order_id;
    uint32_t price;
    uint32_t qty;
    uint8_t side;
};

// Bounded ring buffer decoupling gRPC worker threads from the single-threaded MatchingEngine
class CommandQueue {
private:
    std::vector<EngineCommand> buffer_;
    size_t capacity_;
    size_t head_{0};
    size_t tail_{0};
    size_t count_{0};
    std::mutex mtx_;

public:
    explicit CommandQueue(size_t capacity = 65536)
        : buffer_(capacity), capacity_(capacity) {}

    bool try_push(const EngineCommand& cmd) {
        std::lock_guard<std::mutex> lock(mtx_);
        if (count_ == capacity_) return false;
        buffer_[tail_] = cmd;
        tail_ = (tail_ + 1) % capacity_;
        ++count_;
        return true;
    }

    bool try_pop(EngineCommand& out) {
        std::lock_guard<std::mutex> lock(mtx_);
        if (count_ == 0) return false;
        out = buffer_[head_];
        head_ = (head_ + 1) % capacity_;
        --count_;
        return true;
    }
};

class OrderEntryServiceImpl final : public elob::OrderEntry::Service {
private:
    AccountManager& accounts_;
    CommandQueue& queue_;
    std::atomic<uint64_t> next_order_id_{1};

public:
    OrderEntryServiceImpl(AccountManager& accounts, CommandQueue& queue)
        : accounts_(accounts), queue_(queue) {}

    grpc::Status RegisterAccount(grpc::ServerContext*,
                                 const elob::AccountRequest* request,
                                 elob::AccountResponse* response) override {
        if (request->user_id().empty()) {
            response->set_success(false);
            response->set_message("user_id cannot be empty");
            return grpc::Status::OK;
        }
        AccountBalance bal = accounts_.register_or_get_account(request->user_id());
        response->set_success(true);
        response->set_user_id(bal.user_id);
        response->set_available_cash(bal.available_cash);
        response->set_locked_cash(bal.locked_cash);
        response->set_available_shares(bal.available_shares);
        response->set_locked_shares(bal.locked_shares);
        response->set_message("Account active");
        return grpc::Status::OK;
    }

    grpc::Status GetBalance(grpc::ServerContext*,
                            const elob::AccountRequest* request,
                            elob::AccountResponse* response) override {
        auto bal = accounts_.get_balance(request->user_id());
        if (!bal.has_value()) {
            response->set_success(false);
            response->set_message("Account not found");
            return grpc::Status::OK;
        }
        response->set_success(true);
        response->set_user_id(bal->user_id);
        response->set_available_cash(bal->available_cash);
        response->set_locked_cash(bal->locked_cash);
        response->set_available_shares(bal->available_shares);
        response->set_locked_shares(bal->locked_shares);
        response->set_message("OK");
        return grpc::Status::OK;
    }

    grpc::Status SubmitOrder(grpc::ServerContext*,
                             const elob::SubmitOrderRequest* request,
                             elob::SubmitOrderResponse* response) override {
        uint64_t oid = (request->order_id() > 0)
                           ? request->order_id()
                           : next_order_id_.fetch_add(1, std::memory_order_relaxed);
        uint8_t side = static_cast<uint8_t>(request->side());

        if (!accounts_.reserve_for_order(request->user_id(), oid, request->price(), request->qty(), side)) {
            response->set_accepted(false);
            response->set_order_id(oid);
            response->set_message("Rejected: insufficient funds/shares or invalid order");
            return grpc::Status::OK;
        }

        EngineCommand cmd{EngineCommand::Type::ADD, oid, request->price(), request->qty(), side};
        if (!queue_.try_push(cmd)) {
            accounts_.rollback_reservation(oid);
            response->set_accepted(false);
            response->set_order_id(oid);
            response->set_message("Rejected: matching queue saturated");
            return grpc::Status::OK;
        }

        response->set_accepted(true);
        response->set_order_id(oid);
        response->set_message("Order accepted");
        return grpc::Status::OK;
    }

    grpc::Status CancelOrder(grpc::ServerContext*,
                             const elob::CancelOrderRequest* request,
                             elob::CancelOrderResponse* response) override {
        uint64_t oid = request->order_id();
        if (!accounts_.owns_order(request->user_id(), oid)) {
            response->set_cancelled(false);
            response->set_order_id(oid);
            response->set_message("Rejected: order not owned by user or already closed");
            return grpc::Status::OK;
        }

        EngineCommand cmd{EngineCommand::Type::CANCEL, oid, 0, 0, 0};
        if (!queue_.try_push(cmd)) {
            response->set_cancelled(false);
            response->set_order_id(oid);
            response->set_message("Rejected: matching queue saturated");
            return grpc::Status::OK;
        }

        response->set_cancelled(true);
        response->set_order_id(oid);
        response->set_message("Cancel queued");
        return grpc::Status::OK;
    }
};