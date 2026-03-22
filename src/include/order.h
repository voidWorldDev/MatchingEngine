#pragma once

#include "types.h"
#include <cstring>

// ─── Order ────────────────────────────────────────────────────────────────────
//
//  Represents a single instruction from a market participant.
//  Kept to one cache line (64 bytes) to maximise cache efficiency.
//
//  Fields are ordered by descending size to minimise padding.
// ─────────────────────────────────────────────────────────────────────────────

struct alignas(64) Order {
    // 8-byte fields
    OrderId    id          {INVALID_ID};
    Price      price       {INVALID_PRICE};  // INVALID_PRICE for market orders
    Qty        qty         {0};
    Qty        filled_qty  {0};
    Ts         timestamp   {0};              // ns since epoch – determines time priority

    // 4-byte fields
    Symbol     symbol      {0};

    // 1-byte fields
    Side       side        {Side::Buy};
    OrderType  type        {OrderType::Limit};
    OrderStatus status     {OrderStatus::New};
    TIF        tif         {TIF::GTC};

    // Default constructor
    Order() = default;

    // Explicit constructor for pool::acquire
    Order(OrderId id_, Price price_, Qty qty_, Qty filled_qty_, Ts ts,
          Symbol sym, Side s, OrderType ot, OrderStatus os, TIF t) noexcept
        : id(id_), price(price_), qty(qty_), filled_qty(filled_qty_),
          timestamp(ts), symbol(sym), side(s), type(ot), status(os), tif(t) {}

    // ── Derived helpers ───────────────────────────────────────────────────────

    [[nodiscard]] Qty remaining() const noexcept { return qty - filled_qty; }
    [[nodiscard]] bool is_fully_filled() const noexcept { return filled_qty >= qty; }
    [[nodiscard]] bool is_market() const noexcept { return type == OrderType::Market; }
    [[nodiscard]] bool is_limit()  const noexcept { return type == OrderType::Limit; }
    [[nodiscard]] bool is_buy()    const noexcept { return side == Side::Buy; }
    [[nodiscard]] bool is_sell()   const noexcept { return side == Side::Sell; }
    [[nodiscard]] bool is_active() const noexcept {
        return status == OrderStatus::New || status == OrderStatus::PartialFill;
    }

    void fill(Qty amount) noexcept {
        filled_qty += amount;
        status = is_fully_filled() ? OrderStatus::Filled : OrderStatus::PartialFill;
    }
};

static_assert(sizeof(Order) == 64, "Order must fit in one cache line");

// ─── Trade ───────────────────────────────────────────────────────────────────
//
//  Execution report emitted by the engine for each matched quantity.
// ─────────────────────────────────────────────────────────────────────────────

struct Trade {
    TradeId  trade_id    {0};
    OrderId  buy_order   {INVALID_ID};
    OrderId  sell_order  {INVALID_ID};
    Price    price       {0};
    Qty      qty         {0};
    Symbol   symbol      {0};
    Ts       timestamp   {0};
};
