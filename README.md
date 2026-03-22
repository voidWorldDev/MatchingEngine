# Ultra-Low Latency Matching Engine

A high-performance matching engine written in C++17, designed for low-latency trading applications.

## Features

- **Price-Time Priority Matching** - Orders are matched by best price, then by time
- **Order Types** - Limit orders, Market orders, IOC (Immediate-Or-Cancel)
- **Cancel Orders** - Remove resting orders by ID
- **Memory Pool** - Zero heap allocation on hot path
- **Lock-Free Queue** - Thread-safe request submission from gateway thread
- **Multi-Symbol Support** - Up to 256 symbols with O(1) dispatch
- **Callbacks** - Trade and status notifications

## Requirements

- C++17 compatible compiler (GCC or Clang)
- CMake 3.16 or later
- Make or Ninja build system
- Linux/Unix environment

## Building

```bash
# Create build directory and configure
mkdir build && cd build
cmake ..

# Build
make
# Or with Ninja: ninja
```

## Running

```bash
# Run test scenarios
./build/drut

# Run benchmark
./build/drut --benchmark
```

## Benchmark Results

```
Orders processed: 100000
Time taken: ~7 ms
Throughput: ~14 million orders/sec
Total trades: 49500
Total volume: 495000
```

## Architecture

- **MemoryPool** - Pre-allocated order objects, no heap allocation on hot path
- **LockFreeQueue** - Thread-safe request queue for gateway communication
- **OrderBook** - Price-level order book with FIFO matching at each level
- **MatchingEngine** - Core engine with direct and async submission APIs

## Project Structure

```
├── CMakeLists.txt       # Build configuration
├── src/
│   ├── main.cpp         # Test scenarios and benchmark
│   └── include/
│       ├── matching_engine.h  # Core engine
│       ├── order_book.h       # Order book implementation
│       ├── order.h            # Order structure
│       ├── types.h            # Type definitions
│       ├── memory_pool.h      # Memory pool for orders
│       └── lock_free_queue.h  # Lock-free queue
```