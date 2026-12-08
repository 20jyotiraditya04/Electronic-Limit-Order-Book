#pragma once
#include <bit>
#include <cstdint>
#include <limits>
#include <vector>
#include "OrderBookPrimitives.hpp"

class PriceLevelTable {
private:
    uint32_t min_price_;
    uint32_t max_price_;
    uint32_t tick_size_;
    size_t total_levels_;

    std::vector<IntrusiveOrderList> levels_;

    // Hierarchical 64-bit occupancy bitmasks (1 bit = 1 price tick)
    // Level 1: 64 ticks per uint64_t word
    // Level 2: 64 words per summary uint64_t word (covers 4,096 ticks per word)
    std::vector<uint64_t> bid_l1_;
    std::vector<uint64_t> bid_l2_;
    std::vector<uint64_t> ask_l1_;
    std::vector<uint64_t> ask_l2_;

    int32_t best_bid_idx_{-1};
    int32_t best_ask_idx_{std::numeric_limits<int32_t>::max()};

    inline void set_bit(std::vector<uint64_t>& l1, std::vector<uint64_t>& l2, size_t idx) noexcept {
        size_t w1 = idx >> 6;
        uint64_t b1 = 1ULL << (idx & 63);
        l1[w1] |= b1;

        size_t w2 = w1 >> 6;
        uint64_t b2 = 1ULL << (w1 & 63);
        l2[w2] |= b2;
    }

    inline void clear_bit(std::vector<uint64_t>& l1, std::vector<uint64_t>& l2, size_t idx) noexcept {
        size_t w1 = idx >> 6;
        uint64_t b1 = 1ULL << (idx & 63);
        l1[w1] &= ~b1;
        if (l1[w1] == 0) {
            size_t w2 = w1 >> 6;
            uint64_t b2 = 1ULL << (w1 & 63);
            l2[w2] &= ~b2;
        }
    }

public:
    PriceLevelTable(uint32_t min_price, uint32_t max_price, uint32_t tick_size)
        : min_price_(min_price),
          max_price_(max_price),
          tick_size_(tick_size),
          total_levels_(((max_price - min_price) / tick_size) + 1),
          levels_(total_levels_) {
        size_t num_l1 = (total_levels_ + 63) >> 6;
        size_t num_l2 = (num_l1 + 63) >> 6;
        bid_l1_.assign(num_l1, 0ULL);
        bid_l2_.assign(num_l2, 0ULL);
        ask_l1_.assign(num_l1, 0ULL);
        ask_l2_.assign(num_l2, 0ULL);
    }

    [[nodiscard]] inline IntrusiveOrderList* get_level(uint32_t price) noexcept {
        if (price < min_price_ || price > max_price_) [[unlikely]] return nullptr;
        size_t idx = (price - min_price_) / tick_size_;
        return &levels_[idx];
    }

    [[nodiscard]] inline IntrusiveOrderList* get_level_by_idx(size_t idx) noexcept {
        return (idx < total_levels_) ? &levels_[idx] : nullptr;
    }

    inline void add_order(Order* order, uint8_t side) noexcept {
        size_t idx = (order->price - min_price_) / tick_size_;
        levels_[idx].push_back(order);
        if (side == 0) {
            set_bit(bid_l1_, bid_l2_, idx);
            if (static_cast<int32_t>(idx) > best_bid_idx_) {
                best_bid_idx_ = static_cast<int32_t>(idx);
            }
        } else {
            set_bit(ask_l1_, ask_l2_, idx);
            if (static_cast<int32_t>(idx) < best_ask_idx_) {
                best_ask_idx_ = static_cast<int32_t>(idx);
            }
        }
    }

    inline void notify_level_emptied(size_t idx, uint8_t side) noexcept {
        if (side == 0) {
            clear_bit(bid_l1_, bid_l2_, idx);
        } else {
            clear_bit(ask_l1_, ask_l2_, idx);
        }
    }

    // O(1) hardware-accelerated scan downward via std::countl_zero (LZCNT)
    [[nodiscard]] int32_t find_next_best_bid(int32_t from_idx) const noexcept {
        if (from_idx < 0) return -1;
        size_t idx = static_cast<size_t>(from_idx);
        size_t w1 = idx >> 6;
        uint32_t bit_offset = static_cast<uint32_t>(idx & 63);

        // Mask bits strictly above bit_offset in the starting L1 word
        uint64_t mask = (bit_offset == 63) ? ~0ULL : ((1ULL << (bit_offset + 1)) - 1ULL);
        uint64_t word = bid_l1_[w1] & mask;
        if (word != 0) {
            int highest_bit = 63 - std::countl_zero(word);
            return static_cast<int32_t>((w1 << 6) + highest_bit);
        }

        // Check remaining L1 words inside the same L2 block
        size_t w2 = w1 >> 6;
        uint32_t l1_offset = static_cast<uint32_t>(w1 & 63);
        if (l1_offset > 0) {
            uint64_t l2_mask = (1ULL << l1_offset) - 1ULL;
            uint64_t l2_word = bid_l2_[w2] & l2_mask;
            if (l2_word != 0) {
                int target_l1_bit = 63 - std::countl_zero(l2_word);
                size_t target_w1 = (w2 << 6) + target_l1_bit;
                int highest_bit = 63 - std::countl_zero(bid_l1_[target_w1]);
                return static_cast<int32_t>((target_w1 << 6) + highest_bit);
            }
        }

        // Scan lower L2 summary words (each step skips 4,096 price ticks!)
        for (int32_t prev_w2 = static_cast<int32_t>(w2) - 1; prev_w2 >= 0; --prev_w2) {
            uint64_t l2_word = bid_l2_[static_cast<size_t>(prev_w2)];
            if (l2_word != 0) {
                int target_l1_bit = 63 - std::countl_zero(l2_word);
                size_t target_w1 = (static_cast<size_t>(prev_w2) << 6) + target_l1_bit;
                int highest_bit = 63 - std::countl_zero(bid_l1_[target_w1]);
                return static_cast<int32_t>((target_w1 << 6) + highest_bit);
            }
        }

        return -1;
    }

    // O(1) hardware-accelerated scan upward via std::countr_zero (TZCNT)
    [[nodiscard]] int32_t find_next_best_ask(int32_t from_idx) const noexcept {
        if (from_idx < 0 || static_cast<size_t>(from_idx) >= total_levels_) {
            return std::numeric_limits<int32_t>::max();
        }
        size_t idx = static_cast<size_t>(from_idx);
        size_t w1 = idx >> 6;
        uint32_t bit_offset = static_cast<uint32_t>(idx & 63);

        // Mask bits strictly below bit_offset in the starting L1 word
        uint64_t mask = ~0ULL << bit_offset;
        uint64_t word = ask_l1_[w1] & mask;
        if (word != 0) {
            int lowest_bit = std::countr_zero(word);
            return static_cast<int32_t>((w1 << 6) + lowest_bit);
        }

        // Check remaining L1 words inside the same L2 block
        size_t w2 = w1 >> 6;
        uint32_t l1_offset = static_cast<uint32_t>(w1 & 63);
        if (l1_offset < 63) {
            uint64_t l2_mask = ~0ULL << (l1_offset + 1);
            uint64_t l2_word = ask_l2_[w2] & l2_mask;
            if (l2_word != 0) {
                int target_l1_bit = std::countr_zero(l2_word);
                size_t target_w1 = (w2 << 6) + target_l1_bit;
                int lowest_bit = std::countr_zero(ask_l1_[target_w1]);
                return static_cast<int32_t>((target_w1 << 6) + lowest_bit);
            }
        }

        // Scan higher L2 summary words (each step skips 4,096 price ticks!)
        for (size_t next_w2 = w2 + 1; next_w2 < ask_l2_.size(); ++next_w2) {
            uint64_t l2_word = ask_l2_[next_w2];
            if (l2_word != 0) {
                int target_l1_bit = std::countr_zero(l2_word);
                size_t target_w1 = (next_w2 << 6) + target_l1_bit;
                int lowest_bit = std::countr_zero(ask_l1_[target_w1]);
                return static_cast<int32_t>((target_w1 << 6) + lowest_bit);
            }
        }

        return std::numeric_limits<int32_t>::max();
    }

    [[nodiscard]] inline int32_t best_bid_idx() const noexcept { return best_bid_idx_; }
    [[nodiscard]] inline int32_t best_ask_idx() const noexcept { return best_ask_idx_; }
    inline void set_best_bid_idx(int32_t idx) noexcept { best_bid_idx_ = idx; }
    inline void set_best_ask_idx(int32_t idx) noexcept { best_ask_idx_ = idx; }
};