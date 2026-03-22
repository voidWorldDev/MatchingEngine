#pragma once

#include <cstddef>
#include <cstdint>
#include <cassert>
#include <array>
#include <bitset>
#include <new>
#include <stdexcept>

// ─── MemoryPool ───────────────────────────────────────────────────────────────
//
//  Fixed-size slab allocator. Allocates T objects from a pre-allocated
//  contiguous block. Allocation and deallocation are O(1) and branch-minimal.
//  No heap traffic on the critical path.
//
//  Template params
//    T        – object type
//    Capacity – maximum live objects at one time
// ─────────────────────────────────────────────────────────────────────────────

template<typename T, std::size_t Capacity>
class MemoryPool {
public:
    static_assert(Capacity > 0, "Capacity must be > 0");
    // Over-aligned types are supported via alignas on Slot

    MemoryPool() noexcept {
        // Build the free-list: slot i points to slot i+1
        for (std::size_t i = 0; i < Capacity - 1; ++i)
            free_list_[i] = static_cast<uint32_t>(i + 1);
        free_list_[Capacity - 1] = SENTINEL;
        head_ = 0;
        free_count_ = Capacity;
    }

    // Non-copyable, non-movable – the pool owns its memory
    MemoryPool(const MemoryPool&)            = delete;
    MemoryPool& operator=(const MemoryPool&) = delete;
    MemoryPool(MemoryPool&&)                 = delete;
    MemoryPool& operator=(MemoryPool&&)      = delete;

    ~MemoryPool() noexcept {
        // Objects must be explicitly destroyed via release() before pool dies.
        // We do NOT call destructors here – caller is responsible.
    }

    // ── Allocation ────────────────────────────────────────────────────────────

    // Construct a T in-place; returns nullptr if pool is exhausted.
    template<typename... Args>
    [[nodiscard]] T* acquire(Args&&... args) noexcept(noexcept(T(std::forward<Args>(args)...))) {
        if (__builtin_expect(head_ == SENTINEL, 0)) return nullptr;

        const uint32_t slot = head_;
        head_ = free_list_[slot];
        --free_count_;

        return ::new(storage_[slot].data) T(std::forward<Args>(args)...);
    }

    // Destroy object and return its slot to the pool
    void release(T* ptr) noexcept {
        assert(ptr != nullptr);
        assert(owns(ptr) && "Pointer does not belong to this pool");

        ptr->~T();

        const uint32_t slot = index_of(ptr);
        free_list_[slot] = head_;
        head_ = slot;
        ++free_count_;
    }

    // ── Introspection ─────────────────────────────────────────────────────────

    [[nodiscard]] std::size_t free_count()  const noexcept { return free_count_; }
    [[nodiscard]] std::size_t used_count()  const noexcept { return Capacity - free_count_; }
    [[nodiscard]] std::size_t capacity()    const noexcept { return Capacity; }
    [[nodiscard]] bool        empty()       const noexcept { return free_count_ == Capacity; }
    [[nodiscard]] bool        full()        const noexcept { return free_count_ == 0; }

private:
    static constexpr uint32_t SENTINEL = static_cast<uint32_t>(-1);

    // Aligned raw storage for T objects – no construction yet
    struct alignas(T) Slot {
        alignas(alignof(T)) std::byte data[sizeof(T)];
    };

    // Check whether a pointer was issued by this pool
    [[nodiscard]] bool owns(const T* ptr) const noexcept {
        const auto* raw = reinterpret_cast<const Slot*>(ptr);
        return raw >= storage_.data() && raw < storage_.data() + Capacity;
    }

    [[nodiscard]] uint32_t index_of(const T* ptr) const noexcept {
        const auto* raw = reinterpret_cast<const Slot*>(ptr);
        return static_cast<uint32_t>(raw - storage_.data());
    }

    std::array<Slot,     Capacity> storage_;
    std::array<uint32_t, Capacity> free_list_;
    uint32_t   head_       {SENTINEL};
    std::size_t free_count_ {0};
};
