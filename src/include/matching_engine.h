#pragma once

#include "types.h"
#include "order.h"
#include "order_book.h"
#include "memory_pool.h"
#include "lock_free_queue.h"

#include <vector>
#include <functional>
#include <atomic>
#include <chrono>
#include <memory>

// ─── Callbacks ────────────────────────────────────────────────────────────────

using TradeCallback  = std::function<void(const Trade&)>;
using StatusCallback = std::function<void(OrderId, OrderStatus, Qty filled)>;

// ─── MatchingEngine ───────────────────────────────────────────────────────────
//
//  Price–time priority matching engine supporting:
//   • Limit orders  – rest in book; fill at limit price or better
//   • Market orders – sweep the opposite side at any price
//   • Cancel orders – remove a resting order by id
//
//  Critical-path design
//  ─────────────────────
//  • All Order objects come from MemoryPool → zero heap allocation on hot path.
//  • Inbound order requests travel through a LockFreeQueue from the gateway
//    thread so the engine thread never contends on a mutex.
//  • The engine owns one OrderBook per symbol; multi-symbol dispatch is O(1)
//    via a flat array indexed by Symbol.
// ─────────────────────────────────────────────────────────────────────────────

class MatchingEngine {
public:
    static constexpr std::size_t QUEUE_DEPTH  = 65536; // must be power-of-two
    static constexpr std::size_t MAX_SYMBOLS  = 256;

    // ── Inbound request (fits in lock-free queue slot) ────────────────────────

    struct alignas(64) Request {
        OrderId   id        {INVALID_ID};
        Price     price     {INVALID_PRICE};
        Qty       qty       {0};
        Symbol    symbol    {0};
        Side      side      {Side::Buy};
        OrderType type      {OrderType::Limit};
        TIF       tif       {TIF::GTC};
    };
    static_assert(std::is_trivially_copyable_v<Request>,
                  "Request must be trivially copyable for the lock-free queue");

    // ── Construction ─────────────────────────────────────────────────────────

    MatchingEngine()
        : pool_(std::make_unique<MemoryPool<Order, MAX_ORDERS>>())
        , inbound_(std::make_unique<LockFreeQueue<Request, QUEUE_DEPTH>>())
    {
        // Pre-create books for all symbols so hot-path never allocates
        for (Symbol s = 0; s < MAX_SYMBOLS; ++s)
            books_[s] = std::make_unique<OrderBook>(s);
    }

    // Register callbacks (call before processing orders)
    void on_trade(TradeCallback cb)  { trade_cb_  = std::move(cb); }
    void on_status(StatusCallback cb){ status_cb_ = std::move(cb); }

    // ── Producer API (gateway / network thread) ───────────────────────────────

    // Enqueue a request from an external thread.
    // Returns false if the inbound queue is full.
    [[nodiscard]] bool submit(const Request& req) noexcept {
        return inbound_->push(req);
    }

    // ── Engine API (matching thread) ──────────────────────────────────────────

    // Drain up to `max_batch` requests and match them.
    // Call this in a tight loop on the dedicated engine thread.
    std::size_t process_batch(std::size_t max_batch = 256) {
        std::size_t processed = 0;
        while (processed < max_batch) {
            auto req = inbound_->pop();
            if (!req) break;
            dispatch(*req);
            ++processed;
        }
        return processed;
    }

    // ── Direct API (single-threaded / test use) ───────────────────────────────

    void submit_direct(const Request& req) { dispatch(req); }

    // ── Statistics ────────────────────────────────────────────────────────────

    [[nodiscard]] uint64_t total_orders() const noexcept { return stat_orders_; }
    [[nodiscard]] uint64_t total_trades() const noexcept { return stat_trades_; }
    [[nodiscard]] uint64_t total_volume() const noexcept { return stat_volume_; }

    [[nodiscard]] const OrderBook& book(Symbol s) const {
        return *books_[s % MAX_SYMBOLS];
    }

private:
    // ── Internals ─────────────────────────────────────────────────────────────

    void dispatch(const Request& req) {
        switch (req.type) {
            case OrderType::Limit:  handle_limit(req);  break;
            case OrderType::Market: handle_market(req); break;
            case OrderType::Cancel: handle_cancel(req); break;
        }
        ++stat_orders_;
    }

    // ── Limit order ───────────────────────────────────────────────────────────

    void handle_limit(const Request& req) {
        Order* o = pool_->acquire(
            req.id, req.price, req.qty, Qty{0}, now_ns(),
            req.symbol, req.side, OrderType::Limit, OrderStatus::New, req.tif
        );
        if (!o) { reject(req.id, "Pool exhausted"); return; }

        notify_status(o->id, OrderStatus::New, 0);

        OrderBook& book = *books_[req.symbol % MAX_SYMBOLS];

        // Try to match against the opposite side
        match(o, book);

        if (o->is_fully_filled()) {
            pool_->release(o);
            return;
        }

        // IOC: cancel remaining
        if (req.tif == TIF::IOC) {
            notify_status(o->id, OrderStatus::Cancelled, o->filled_qty);
            pool_->release(o);
            return;
        }

        // GTC: rest in book
        book.insert(o);
    }

    // ── Market order ──────────────────────────────────────────────────────────

    void handle_market(const Request& req) {
        Order* o = pool_->acquire(
            req.id, INVALID_PRICE, req.qty, Qty{0}, now_ns(),
            req.symbol, req.side, OrderType::Market, OrderStatus::New, TIF::IOC
        );
        if (!o) { reject(req.id, "Pool exhausted"); return; }

        notify_status(o->id, OrderStatus::New, 0);

        OrderBook& book = *books_[req.symbol % MAX_SYMBOLS];
        match(o, book);

        if (!o->is_fully_filled())
            notify_status(o->id, OrderStatus::Cancelled, o->filled_qty);

        pool_->release(o);
    }

    // ── Cancel order ──────────────────────────────────────────────────────────

    void handle_cancel(const Request& req) {
        OrderBook& book = *books_[req.symbol % MAX_SYMBOLS];
        Order* o = book.find(req.id);
        if (!o) { reject(req.id, "Order not found"); return; }

        book.remove(req.id);
        notify_status(o->id, OrderStatus::Cancelled, o->filled_qty);
        pool_->release(o);
    }

    // ── Core matching loop ────────────────────────────────────────────────────
    //
    //  Sweeps the opposite side's price levels in price–time priority order.
    //  For each resting order at the best price:
    //    • Compute executable quantity
    //    • Emit a Trade
    //    • Update both orders' filled quantities
    //    • Remove fully filled resting orders from the book
    // ─────────────────────────────────────────────────────────────────────────

    void match(Order* aggressor, OrderBook& book) {
        const bool buying = aggressor->is_buy();

        while (aggressor->remaining() > 0) {
            PriceLevel* best = buying ? book.best_ask() : book.best_bid();
            if (!best) break;

            // Price check for limit orders
            if (aggressor->is_limit()) {
                if (buying  && aggressor->price < best->price) break;
                if (!buying && aggressor->price > best->price) break;
            }

            // Walk resting orders at this level (FIFO)
            while (!best->orders.empty() && aggressor->remaining() > 0) {
                Order* resting = best->orders.front();

                const Qty exec_qty = std::min(aggressor->remaining(),
                                              resting->remaining());
                const Price exec_price = resting->price; // price-time: use passive price

                // Emit trade
                emit_trade(buying ? aggressor : resting,
                           buying ? resting   : aggressor,
                           exec_price, exec_qty, book.symbol());

                aggressor->fill(exec_qty);
                resting->fill(exec_qty);
                best->total_qty -= exec_qty;

                notify_status(aggressor->id, aggressor->status, aggressor->filled_qty);
                notify_status(resting->id,  resting->status,  resting->filled_qty);

                if (resting->is_fully_filled()) {
                    best->orders.pop_front();
                    book.remove(resting->id);    // remove from index
                    pool_->release(resting);
                }
            }

            // If level is now empty, the next iteration will fetch the next level
            if (best->empty()) {
                // OrderBook::match already removed from index; erase from map too
                // (handled lazily inside best_bid/best_ask traversal)
                if (buying) {
                    auto& asks = const_cast<OrderBook::AskMap&>(book.asks());
                    if (!asks.empty() && asks.begin()->second.empty())
                        asks.erase(asks.begin());
                } else {
                    auto& bids = const_cast<OrderBook::BidMap&>(book.bids());
                    if (!bids.empty() && bids.begin()->second.empty())
                        bids.erase(bids.begin());
                }
            }
        }
    }

    // ── Helpers ───────────────────────────────────────────────────────────────

    void emit_trade(Order* buy, Order* sell, Price price, Qty qty, Symbol sym) {
        if (!trade_cb_) return;
        Trade t;
        t.trade_id  = ++trade_counter_;
        t.buy_order = buy->id;
        t.sell_order= sell->id;
        t.price     = price;
        t.qty       = qty;
        t.symbol    = sym;
        t.timestamp = now_ns();
        trade_cb_(t);
        ++stat_trades_;
        stat_volume_ += qty;
    }

    void notify_status(OrderId id, OrderStatus st, Qty filled) {
        if (status_cb_) status_cb_(id, st, filled);
    }

    void reject(OrderId id, [[maybe_unused]] const char* reason) {
        notify_status(id, OrderStatus::Rejected, 0);
    }

    static Ts now_ns() noexcept {
        using namespace std::chrono;
        return static_cast<Ts>(
            duration_cast<nanoseconds>(
                steady_clock::now().time_since_epoch()
            ).count()
        );
    }

    // ── Data members ─────────────────────────────────────────────────────────

    // Heap-allocated to avoid blowing the stack (pool alone is ~4 MB)
    std::unique_ptr<MemoryPool<Order, MAX_ORDERS>>   pool_;
    std::unique_ptr<LockFreeQueue<Request, QUEUE_DEPTH>> inbound_;
    std::unique_ptr<OrderBook>                       books_[MAX_SYMBOLS];

    TradeCallback   trade_cb_;
    StatusCallback  status_cb_;

    std::atomic<TradeId> trade_counter_{0};
    uint64_t stat_orders_{0};
    uint64_t stat_trades_{0};
    uint64_t stat_volume_{0};
};
