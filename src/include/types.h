#pragma once

#include <cstdint>
#include <cstddef>
#include <limits>

// ─── Fundamental types ────────────────────────────────────────────────────────

using OrderId  = uint64_t;
using Price    = int64_t;   // fixed-point: actual_price * PRICE_SCALE
using Qty      = uint64_t;
using TradeId  = uint64_t;
using Symbol   = uint32_t;
using Ts       = uint64_t;  // nanoseconds since epoch

static constexpr Price PRICE_SCALE   = 100;        // 2 decimal places
static constexpr Price INVALID_PRICE = std::numeric_limits<Price>::min();
static constexpr OrderId INVALID_ID  = 0;

// ─── Enumerations ─────────────────────────────────────────────────────────────

enum class Side : uint8_t { Buy = 0, Sell = 1 };

enum class OrderType : uint8_t {
    Limit  = 0,
    Market = 1,
    Cancel = 2
};

enum class OrderStatus : uint8_t {
    New         = 0,
    PartialFill = 1,
    Filled      = 2,
    Cancelled   = 3,
    Rejected    = 4
};

enum class TIF : uint8_t {   // Time-In-Force
    GTC = 0,   // Good-Till-Cancel
    IOC = 1,   // Immediate-Or-Cancel
    FOK = 2    // Fill-Or-Kill
};

// ─── Inline helpers ───────────────────────────────────────────────────────────

[[nodiscard]] inline constexpr Side opposite(Side s) noexcept {
    return s == Side::Buy ? Side::Sell : Side::Buy;
}

[[nodiscard]] inline constexpr bool is_buy(Side s) noexcept {
    return s == Side::Buy;
}
