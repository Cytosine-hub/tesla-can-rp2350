// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace tesla_port {
// One producer and one consumer, including across the RP2350 cores.
// Each CAN IRQ has its own RX ring; different IRQ producers never share it.
template<class T, size_t Capacity> class SpscRing {
 public:
  static_assert(Capacity > 1 && (Capacity & (Capacity - 1)) == 0, "power of two");
  static_assert(ATOMIC_INT_LOCK_FREE == 2, "requires lock-free 32-bit atomics");
  bool push(const T& item) {
    const uint32_t head = head_.load(std::memory_order_relaxed);
    if (uint32_t(head - tail_.load(std::memory_order_acquire)) == Capacity) return false;
    storage_[head & (Capacity - 1)] = item;
    head_.store(head + 1, std::memory_order_release); return true;
  }
  bool pop(T& item) {
    const uint32_t tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire)) return false;
    item = storage_[tail & (Capacity - 1)];
    tail_.store(tail + 1, std::memory_order_release); return true;
  }
 private:
  T storage_[Capacity]{};
  std::atomic<uint32_t> head_{0}, tail_{0};
};
}  // namespace tesla_port
