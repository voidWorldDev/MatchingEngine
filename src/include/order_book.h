#pragma once

#include "types.h"
#include "order.h"
#include "memory_pool.h"

#include <map>
#include <list>
#include <unordered_map>
#include <vector>
#include <functional>
#include <cstddef>

// ─── Constants ────────────────────────────────────────────────────────────────

static constexpr std::size_t MAX_ORDERS  = 65536;   // pool capacity
static constexpr std::size_t MAX_LEVELS  = 4096;    // price levels per side

// ─── PriceLevel ───────────────────────────────────────────────────────────────
//
//  All resting orders at a single price, maintained in FIFO (time-priority)
//  order via a doubly-linked list. The list nodes are the Order objects
//  themselves (intrusive), keeping allocations inside the MemoryPool.
// ─────────────────────────────────────────────────────────────────────────────

struct PriceLevel {
    Price             price      {INVALID_PRICE};
    Qty               total_qty  {0};
    std::list<Order*> orders;   // time-ordered (front = oldest)

    void add(Order* o) noexcept {
        total_qty += o->remaining();
        orders.push_back(o);
    }

    // Remove by pointer – O(n) but cancel is not the hot path
    bool remove(Order* o) noexcept {
        for (auto it = orders.begin(); it != orders.end(); ++it) {
            if (*it == o) {
                total_qty -= o->remaining();
                orders.erase(it);
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool empty() const noexcept { return orders.empty(); }
};

// ─── OrderBook ────────────────────────────────────────────────────────────────
//
//  Two-sided book:
//   • Bids  – std::map<Price, PriceLevel, std::greater<Price>>
//             (highest price at begin() = best bid)
//   • Asks  – std::map<Price, PriceLevel, std::less<Price>>
//             (lowest  price at begin() = best ask)
//
//  std::map gives O(log N) insert / erase / lookup on price levels,
//  which is acceptable because the number of *distinct price levels* is
//  typically small.  Individual order operations are O(1) amortised via
//  the per-level FIFO list.
//
//  Order objects live in the shared MemoryPool – the book only stores
//  raw pointers and an unordered_map for O(1) cancel lookup.
// ─────────────────────────────────────────────────────────────────────────────

class OrderBook {
public:
    using BidMap = std::map<Price, PriceLevel, std::greater<Price>>;
    using AskMap = std::map<Price, PriceLevel, std::less<Price>>;

    explicit OrderBook(Symbol sym) noexcept : symbol_(sym) {}

    // ── Mutators ──────────────────────────────────────────────────────────────

    // Insert a resting limit order into the appropriate side
    void insert(Order* o) noexcept {
        if (o->side == Side::Buy) {
            bids_[o->price].price = o->price;
            bids_[o->price].add(o);
        } else {
            asks_[o->price].price = o->price;
            asks_[o->price].add(o);
        }
        order_index_.emplace(o->id, o);
    }

    // Remove a resting order (cancel or post-fill cleanup)
    bool remove(OrderId id) noexcept {
        auto it = order_index_.find(id);
        if (it == order_index_.end()) return false;

        Order* o = it->second;
        if (o->side == Side::Buy) {
            auto lvl_it = bids_.find(o->price);
            if (lvl_it != bids_.end()) {
                lvl_it->second.remove(o);
                if (lvl_it->second.empty()) bids_.erase(lvl_it);
            }
        } else {
            auto lvl_it = asks_.find(o->price);
            if (lvl_it != asks_.end()) {
                lvl_it->second.remove(o);
                if (lvl_it->second.empty()) asks_.erase(lvl_it);
            }
        }
        order_index_.erase(it);
        return true;
    }

    // ── Accessors ─────────────────────────────────────────────────────────────

    [[nodiscard]] Order* find(OrderId id) const noexcept {
        auto it = order_index_.find(id);
        return (it != order_index_.end()) ? it->second : nullptr;
    }

    // Best bid (highest buy price)
    [[nodiscard]] PriceLevel* best_bid() noexcept {
        return bids_.empty() ? nullptr : &bids_.begin()->second;
    }

    // Best ask (lowest sell price)
    [[nodiscard]] PriceLevel* best_ask() noexcept {
        return asks_.empty() ? nullptr : &asks_.begin()->second;
    }

    [[nodiscard]] const BidMap& bids() const noexcept { return bids_; }
    [[nodiscard]] const AskMap& asks() const noexcept { return asks_; }
    [[nodiscard]] Symbol symbol() const noexcept { return symbol_; }

    // Spread in price ticks, or INVALID_PRICE if either side is empty
    [[nodiscard]] Price spread() const noexcept {
        if (bids_.empty() || asks_.empty()) return INVALID_PRICE;
        return asks_.begin()->first - bids_.begin()->first;
    }

    [[nodiscard]] std::size_t bid_levels() const noexcept { return bids_.size(); }
    [[nodiscard]] std::size_t ask_levels() const noexcept { return asks_.size(); }
    [[nodiscard]] std::size_t order_count() const noexcept { return order_index_.size(); }

private:
    Symbol   symbol_;
    BidMap   bids_;
    AskMap   asks_;

    // O(1) lookup for cancel: OrderId → Order*
    std::unordered_map<OrderId, Order*> order_index_;
};
