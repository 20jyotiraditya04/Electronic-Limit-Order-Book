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

// Cache-line-isolated lock-free SPSC ring buffer (wait-free consumer on MatchingEngine thread)
class CommandQueue {
private:
    std::vector<EngineCommand> buffer_;
    size_t capacity_;
    size_t mask_;

    alignas(64) std::atomic<size_t> head_{0}; // Owned exclusively by consumer (MatchingEngine)
    alignas(64) std::atomic<size_t> tail_{0}; // Owned by producer
    alignas(64) std::mutex producer_mtx_;     // Serializes concurrent gRPC worker threads only

public:
    // Capacity rounded up to power-of-two for fast bitmask wrap-around
    explicit CommandQueue(size_t min_capacity = 65536) {
        size_t cap = 1;
        while (cap < min_capacity) cap <<= 1;
        capacity_ = cap;
        mask_ = cap - 1;
        buffer_.resize(capacity_);
    }

    bool try_push(const EngineCommand& cmd) noexcept {
        std::lock_guard<std::mutex> lock(producer_mtx_);
        const size_t tail = tail_.load(std::memory_order_relaxed);
        const size_t next_tail = (tail + 1) & mask_;
        if (next_tail == head_.load(std::memory_order_acquire)) [[unlikely]] {
            return false; // Ring buffer full
        }
        buffer_[tail] = cmd;
        tail_.store(next_tail, std::memory_order_release);
        return true;
    }

    // 100% Lock-Free & Wait-Free on the Hot Matching Thread
    bool try_pop(EngineCommand& out) noexcept {
        const size_t head = head_.load(std::memory_order_relaxed);
        if (head == tail_.load(std::memory_order_acquire)) {
            return false; // Empty
        }
        out = buffer_[head];
        head_.store((head + 1) & mask_, std::memory_order_release);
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