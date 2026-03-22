#pragma once

#include <atomic>
#include <array>
#include <cstddef>
#include <optional>
#include <new>      // std::hardware_destructive_interference_size

// ─── LockFreeQueue ────────────────────────────────────────────────────────────
//
//  Single-Producer Single-Consumer (SPSC) lock-free ring buffer.
//
//  Design decisions
//  ─────────────────
//  • Capacity is a compile-time power-of-two so index masking is a cheap AND.
//  • Head and tail are on separate cache lines to avoid false sharing between
//    the producer thread and the consumer thread.
//  • Relaxed loads / release-acquire fences give the minimum synchronisation
//    required for correctness without unnecessary barriers.
//  • T must be trivially copyable (fits in a slot without heap indirection).
//
//  Usage
//  ──────
//    Producer thread: push()   → returns false when full
//    Consumer thread: pop()    → returns std::nullopt when empty
// ─────────────────────────────────────────────────────────────────────────────

template<typename T, std::size_t Capacity>
class LockFreeQueue {
    static_assert((Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of two");
    static_assert(std::is_trivially_copyable_v<T>,
                  "T must be trivially copyable");

    static constexpr std::size_t MASK = Capacity - 1;

#ifdef __cpp_lib_hardware_interference_size
    static constexpr std::size_t CACHE_LINE = std::hardware_destructive_interference_size;
#else
    static constexpr std::size_t CACHE_LINE = 64;
#endif

public:
    LockFreeQueue() noexcept = default;

    // Non-copyable
    LockFreeQueue(const LockFreeQueue&)            = delete;
    LockFreeQueue& operator=(const LockFreeQueue&) = delete;

    // ── Producer side ─────────────────────────────────────────────────────────

    // Returns true if item was enqueued, false if queue is full.
    [[nodiscard]] bool push(const T& item) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1) & MASK;

        // Full check: next slot is where the consumer currently is
        if (__builtin_expect(next == tail_.load(std::memory_order_acquire), 0))
            return false;

        buffer_[head] = item;
        head_.store(next, std::memory_order_release);
        return true;
    }

    // Move-push variant
    [[nodiscard]] bool push(T&& item) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1) & MASK;

        if (__builtin_expect(next == tail_.load(std::memory_order_acquire), 0))
            return false;

        buffer_[head] = std::move(item);
        head_.store(next, std::memory_order_release);
        return true;
    }

    // ── Consumer side ─────────────────────────────────────────────────────────

    // Returns the next item or std::nullopt if the queue is empty.
    [[nodiscard]] std::optional<T> pop() noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);

        if (__builtin_expect(tail == head_.load(std::memory_order_acquire), 0))
            return std::nullopt;

        T item = buffer_[tail];
        tail_.store((tail + 1) & MASK, std::memory_order_release);
        return item;
    }

    // Peek without consuming
    [[nodiscard]] const T* front() const noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_acquire)) return nullptr;
        return &buffer_[tail];
    }

    // ── Introspection (approximate – reads are not sequentially consistent) ───

    [[nodiscard]] bool   empty()    const noexcept {
        return tail_.load(std::memory_order_acquire) ==
               head_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::size_t size() const noexcept {
        const std::size_t h = head_.load(std::memory_order_acquire);
        const std::size_t t = tail_.load(std::memory_order_acquire);
        return (h - t + Capacity) & MASK;
    }
    [[nodiscard]] std::size_t capacity() const noexcept { return Capacity - 1; }

private:
    // Producer-owned cache line
    alignas(CACHE_LINE) std::atomic<std::size_t> head_{0};

    // Consumer-owned cache line
    alignas(CACHE_LINE) std::atomic<std::size_t> tail_{0};

    // Shared ring buffer – no false sharing needed here since accesses are
    // indexed separately by head_ and tail_
    std::array<T, Capacity> buffer_{};
};
