#include "include/types.h"
#include "include/order.h"
#include "include/matching_engine.h"

#include <iostream>
#include <iomanip>
#include <string>
#include <cassert>

// ─── Formatting helpers ───────────────────────────────────────────────────────

static void print_trade(const Trade& t) {
    std::cout
        << "  [TRADE #" << t.trade_id << "]"
        << "  buy=" << t.buy_order
        << "  sell=" << t.sell_order
        << "  price=" << std::fixed << std::setprecision(2)
                      << static_cast<double>(t.price) / PRICE_SCALE
        << "  qty=" << t.qty
        << '\n';
}

static const char* status_str(OrderStatus s) {
    switch (s) {
        case OrderStatus::New:         return "New";
        case OrderStatus::PartialFill: return "PartialFill";
        case OrderStatus::Filled:      return "Filled";
        case OrderStatus::Cancelled:   return "Cancelled";
        case OrderStatus::Rejected:    return "Rejected";
    }
    return "Unknown";
}

static void print_status(OrderId id, OrderStatus st, Qty filled) {
    std::cout
        << "  [STATUS]  order=" << id
        << "  status=" << status_str(st)
        << "  filled=" << filled
        << '\n';
}

static void print_book(const OrderBook& book) {
    std::cout << "\n  ── Order Book (symbol=" << book.symbol() << ") ──\n";
    std::cout << "  ASKS:\n";
    for (auto it = book.asks().rbegin(); it != book.asks().rend(); ++it) {
        const auto& lvl = it->second;
        std::cout << "    " << std::fixed << std::setprecision(2)
                  << static_cast<double>(lvl.price) / PRICE_SCALE
                  << "  qty=" << lvl.total_qty << '\n';
    }
    std::cout << "  ---- spread ----\n";
    for (auto& [px, lvl] : book.bids()) {
        std::cout << "    " << std::fixed << std::setprecision(2)
                  << static_cast<double>(lvl.price) / PRICE_SCALE
                  << "  qty=" << lvl.total_qty << '\n';
    }
    std::cout << '\n';
}

// ─── Helper: build a Request ──────────────────────────────────────────────────

static MatchingEngine::Request make_limit(OrderId id, Symbol sym, Side side,
                                          Price price, Qty qty, TIF tif = TIF::GTC) {
    MatchingEngine::Request r;
    r.id     = id;
    r.symbol = sym;
    r.side   = side;
    r.price  = price;
    r.qty    = qty;
    r.type   = OrderType::Limit;
    r.tif    = tif;
    return r;
}

static MatchingEngine::Request make_market(OrderId id, Symbol sym, Side side, Qty qty) {
    MatchingEngine::Request r;
    r.id     = id;
    r.symbol = sym;
    r.side   = side;
    r.qty    = qty;
    r.type   = OrderType::Market;
    return r;
}

static MatchingEngine::Request make_cancel(OrderId id, Symbol sym) {
    MatchingEngine::Request r;
    r.id     = id;
    r.symbol = sym;
    r.type   = OrderType::Cancel;
    return r;
}

// ─── Scenarios ────────────────────────────────────────────────────────────────

static void scenario_basic_limit_match() {
    std::cout << "═══ Scenario 1: Basic Limit Order Match ═══\n";

    MatchingEngine engine;
    engine.on_trade(print_trade);
    engine.on_status(print_status);

    const Symbol SYM = 0;
    const Price  P100 = 100 * PRICE_SCALE;
    const Price  P101 = 101 * PRICE_SCALE;
    const Price  P99  =  99 * PRICE_SCALE;

    // Build a small book
    engine.submit_direct(make_limit(1, SYM, Side::Buy,  P100, 50));
    engine.submit_direct(make_limit(2, SYM, Side::Buy,  P99,  30));
    engine.submit_direct(make_limit(3, SYM, Side::Sell, P101, 40));

    std::cout << "\nBook after resting orders:\n";
    print_book(engine.book(SYM));

    // Aggressive sell that crosses the spread and partially fills
    std::cout << "Submitting aggressive sell @ 100 (crosses best bid):\n";
    engine.submit_direct(make_limit(4, SYM, Side::Sell, P100, 20));

    std::cout << "\nBook after match:\n";
    print_book(engine.book(SYM));
}

static void scenario_market_order_sweep() {
    std::cout << "═══ Scenario 2: Market Order Sweeps Multiple Levels ═══\n";

    MatchingEngine engine;
    engine.on_trade(print_trade);
    engine.on_status(print_status);

    const Symbol SYM = 1;

    // Multiple ask levels
    engine.submit_direct(make_limit(10, SYM, Side::Sell, 10000, 100));
    engine.submit_direct(make_limit(11, SYM, Side::Sell, 10100, 80));
    engine.submit_direct(make_limit(12, SYM, Side::Sell, 10200, 60));

    std::cout << "\nBook before market order:\n";
    print_book(engine.book(SYM));

    // Market buy for 220 units – sweeps all three levels
    std::cout << "Submitting market buy qty=220:\n";
    engine.submit_direct(make_market(20, SYM, Side::Buy, 220));

    std::cout << "\nBook after market sweep:\n";
    print_book(engine.book(SYM));
}

static void scenario_cancel_order() {
    std::cout << "═══ Scenario 3: Cancel Resting Order ═══\n";

    MatchingEngine engine;
    engine.on_trade(print_trade);
    engine.on_status(print_status);

    const Symbol SYM = 2;
    const Price  P50 = 50 * PRICE_SCALE;

    engine.submit_direct(make_limit(100, SYM, Side::Buy, P50, 200));

    std::cout << "\nBook with resting bid:\n";
    print_book(engine.book(SYM));

    std::cout << "Cancelling order 100:\n";
    engine.submit_direct(make_cancel(100, SYM));

    std::cout << "\nBook after cancel:\n";
    print_book(engine.book(SYM));
}

static void scenario_ioc_order() {
    std::cout << "═══ Scenario 4: IOC Order (Immediate-Or-Cancel) ═══\n";

    MatchingEngine engine;
    engine.on_trade(print_trade);
    engine.on_status(print_status);

    const Symbol SYM = 3;

    // Small resting ask
    engine.submit_direct(make_limit(200, SYM, Side::Sell, 5000, 30));

    // IOC buy for 100 – fills 30, cancels the rest
    std::cout << "\nSubmitting IOC buy qty=100 (only 30 available @ ask):\n";
    engine.submit_direct(make_limit(201, SYM, Side::Buy, 5000, 100, TIF::IOC));

    std::cout << "\nStats: orders=" << engine.total_orders()
              << "  trades=" << engine.total_trades()
              << "  volume=" << engine.total_volume() << '\n';
}

// ─── Benchmark ──────────────────────────────────────────────────────────────

static void benchmark_high_volume() {
    std::cout << "═══ Benchmark: High Volume Matching ═══\n";

    MatchingEngine engine;
    engine.on_trade([](const Trade&) {});
    engine.on_status([](OrderId, OrderStatus, Qty) {});

    const Symbol SYM = 99;
    const int NUM_ORDERS = 100000;
    const Price P_BASE = 10000;

    auto start = std::chrono::high_resolution_clock::now();

    for (int i = 1; i <= NUM_ORDERS; ++i) {
        Side side = (i % 2 == 0) ? Side::Buy : Side::Sell;
        Price price = P_BASE + (i % 200) * 10;
        engine.submit_direct(make_limit(i, SYM, side, price, 10));
    }

    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start);

    std::cout << "  Orders processed: " << NUM_ORDERS << "\n";
    std::cout << "  Time taken: " << duration.count() << " µs\n";
    std::cout << "  Throughput: " << (NUM_ORDERS * 1000000.0 / duration.count()) << " orders/sec\n";
    std::cout << "  Total trades: " << engine.total_trades() << "\n";
    std::cout << "  Total volume: " << engine.total_volume() << "\n";
}

// ─── main ─────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    bool run_benchmark = (argc > 1 && std::string(argv[1]) == "--benchmark");
    std::cout << std::string(60, '=') << '\n';
    std::cout << "  Ultra-Low Latency Matching Engine  (C++17)\n";
    std::cout << std::string(60, '=') << "\n\n";

    if (run_benchmark) {
        benchmark_high_volume();
    } else {
        scenario_basic_limit_match();
        std::cout << '\n';

        scenario_market_order_sweep();
        std::cout << '\n';

        scenario_cancel_order();
        std::cout << '\n';

        scenario_ioc_order();

        std::cout << "\n" << std::string(60, '=') << "\n  All scenarios complete.\n";
    }
    return 0;
}
