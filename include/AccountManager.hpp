#pragma once
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include "TradeEvent.hpp"

struct AccountBalance {
    std::string user_id;
    int64_t available_cash{0};
    int64_t locked_cash{0};
    int64_t available_shares{0};
    int64_t locked_shares{0};
};

class AccountManager {
private:
    struct OrderReservation {
        std::string user_id;
        uint8_t side{0};          // 0 = BUY, 1 = SELL
        uint32_t limit_price{0};  // Original limit price locked for BUY orders
        uint32_t remaining_qty{0};
    };

    mutable std::mutex mtx_;
    std::unordered_map<std::string, AccountBalance> accounts_;
    std::unordered_map<uint64_t, OrderReservation> active_orders_;

    static constexpr int64_t kDefaultInitialCash = 10'000'000; // $100,000.00 in cents/ticks
    static constexpr int64_t kDefaultInitialShares = 1'000;

public:
    AccountManager() = default;

    // Registers a new human or bot participant (idempotent: returns existing balance if already registered)
    AccountBalance register_or_get_account(const std::string& user_id,
                                           int64_t initial_cash = kDefaultInitialCash,
                                           int64_t initial_shares = kDefaultInitialShares) {
        std::lock_guard<std::mutex> lock(mtx_);
        auto [it, inserted] = accounts_.try_emplace(
            user_id,
            AccountBalance{user_id, initial_cash, 0, initial_shares, 0}
        );
        return it->second;
    }

    std::optional<AccountBalance> get_balance(const std::string& user_id) const {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = accounts_.find(user_id);
        if (it == accounts_.end()) return std::nullopt;
        return it->second;
    }

    std::vector<AccountBalance> get_all_balances() const {
        std::lock_guard<std::mutex> lock(mtx_);
        std::vector<AccountBalance> snapshot;
        snapshot.reserve(accounts_.size());
        for (const auto& [_, bal] : accounts_) {
            snapshot.push_back(bal);
        }
        return snapshot;
    }

    // 1. Pre-trade risk gate: verifies & locks funds/shares BEFORE MatchingEngine::add_order()
    bool reserve_for_order(const std::string& user_id,
                           uint64_t order_id,
                           uint32_t price,
                           uint32_t qty,
                           uint8_t side) {
        if (qty == 0 || user_id.empty()) return false;

        std::lock_guard<std::mutex> lock(mtx_);
        if (active_orders_.contains(order_id)) return false;

        // Auto-provision account if first time seen
        auto [acc_it, _] = accounts_.try_emplace(
            user_id,
            AccountBalance{user_id, kDefaultInitialCash, 0, kDefaultInitialShares, 0}
        );
        AccountBalance& acc = acc_it->second;

        if (side == 0) { // BUY: Lock (price * qty) cash
            int64_t required_cash = static_cast<int64_t>(price) * static_cast<int64_t>(qty);
            if (acc.available_cash < required_cash) return false;
            acc.available_cash -= required_cash;
            acc.locked_cash += required_cash;
        } else { // SELL: Lock qty shares
            int64_t required_shares = static_cast<int64_t>(qty);
            if (acc.available_shares < required_shares) return false;
            acc.available_shares -= required_shares;
            acc.locked_shares += required_shares;
        }

        active_orders_.emplace(order_id, OrderReservation{user_id, side, price, qty});
        return true;
    }

    // Rollback if MatchingEngine rejects an order (e.g., out-of-bounds price or full pool)
    void rollback_reservation(uint64_t order_id) {
        on_order_cancelled(order_id);
    }

    // 2. Trade settlement: invoked from MatchingEngine's on_trade callback
    void on_trade_settled(const TradeEvent& trade) {
        std::lock_guard<std::mutex> lock(mtx_);
        auto maker_it = active_orders_.find(trade.maker_order_id);
        auto taker_it = active_orders_.find(trade.taker_order_id);
        if (maker_it == active_orders_.end() || taker_it == active_orders_.end()) return;

        OrderReservation& maker_res = maker_it->second;
        OrderReservation& taker_res = taker_it->second;

        AccountBalance& maker_acc = accounts_[maker_res.user_id];
        AccountBalance& taker_acc = accounts_[taker_res.user_id];

        int64_t exec_notional = static_cast<int64_t>(trade.price) * static_cast<int64_t>(trade.qty);
        int64_t qty = static_cast<int64_t>(trade.qty);

        // Settle Maker side
        if (maker_res.side == 0) { // Maker was BUYER
            int64_t locked_portion = static_cast<int64_t>(maker_res.limit_price) * qty;
            maker_acc.locked_cash -= locked_portion;
            maker_acc.available_cash += (locked_portion - exec_notional); // Refund any price improvement
            maker_acc.available_shares += qty;
        } else { // Maker was SELLER
            maker_acc.locked_shares -= qty;
            maker_acc.available_cash += exec_notional;
        }

        // Settle Taker side
        if (taker_res.side == 0) { // Taker was BUYER
            int64_t locked_portion = static_cast<int64_t>(taker_res.limit_price) * qty;
            taker_acc.locked_cash -= locked_portion;
            taker_acc.available_cash += (locked_portion - exec_notional); // Refund price improvement
            taker_acc.available_shares += qty;
        } else { // Taker was SELLER
            taker_acc.locked_shares -= qty;
            taker_acc.available_cash += exec_notional;
        }

        maker_res.remaining_qty -= trade.qty;
        taker_res.remaining_qty -= trade.qty;

        if (maker_res.remaining_qty == 0) active_orders_.erase(maker_it);
        if (taker_res.remaining_qty == 0) active_orders_.erase(taker_it);
    }

    // 3. Cancellation release: invoked when an order is cancelled or rolled back
    void on_order_cancelled(uint64_t order_id) {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = active_orders_.find(order_id);
        if (it == active_orders_.end()) return;

        const OrderReservation& res = it->second;
        AccountBalance& acc = accounts_[res.user_id];

        if (res.side == 0) {
            int64_t unlock_cash = static_cast<int64_t>(res.limit_price) * static_cast<int64_t>(res.remaining_qty);
            acc.locked_cash -= unlock_cash;
            acc.available_cash += unlock_cash;
        } else {
            acc.locked_shares -= static_cast<int64_t>(res.remaining_qty);
            acc.available_shares += static_cast<int64_t>(res.remaining_qty);
        }

        active_orders_.erase(it);
    }

    // Verify ownership before allowing a cancel request
    bool owns_order(const std::string& user_id, uint64_t order_id) const {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = active_orders_.find(order_id);
        return it != active_orders_.end() && it->second.user_id == user_id;
    }
};