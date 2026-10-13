// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Lock-free hand-over buffers between the audio thread and the message thread (B1.1).
// Each has exactly one writer thread and one reader thread; neither side ever blocks,
// allocates or takes a lock.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace bounce::plugin {

// Triple buffer: the writer always has a slot to fill, the reader always has a
// complete snapshot to read, and the newest complete snapshot is handed across with
// one atomic exchange. Older snapshots the reader never fetched are simply dropped.
template <typename T>
class TripleBuffer {
public:
  // --- writer thread ---
  T& back() { return slots_[back_]; }
  void publish() {
    back_ = middle_.exchange(static_cast<std::uint8_t>(back_ | kFresh), std::memory_order_acq_rel) &
            kIndex;
  }

  // --- reader thread ---
  // Takes the newest published snapshot if there is one; returns false otherwise
  // (front() then still holds the previous one).
  bool fetch() {
    if ((middle_.load(std::memory_order_acquire) & kFresh) == 0) {
      return false;
    }
    front_ = middle_.exchange(front_, std::memory_order_acq_rel) & kIndex;
    return true;
  }
  const T& front() const { return slots_[front_]; }

private:
  static constexpr std::uint8_t kIndex = 0x3;
  static constexpr std::uint8_t kFresh = 0x4;

  std::array<T, 3> slots_{};
  std::uint8_t back_ = 0;  // writer's slot
  std::uint8_t front_ = 2; // reader's slot
  std::atomic<std::uint8_t> middle_{1};
  static_assert(std::atomic<std::uint8_t>::is_always_lock_free);
};

// Single-producer single-consumer ring of N items (N a power of two).
template <typename T, std::size_t N>
class SpscRing {
  static_assert(N >= 2 && (N & (N - 1)) == 0, "N must be a power of two");

public:
  // --- producer thread ---
  bool full() const {
    return head_.load(std::memory_order_relaxed) - tail_.load(std::memory_order_acquire) >= N;
  }
  std::size_t free_slots() const {
    return N - (head_.load(std::memory_order_relaxed) - tail_.load(std::memory_order_acquire));
  }
  bool push(const T& v) {
    const std::size_t h = head_.load(std::memory_order_relaxed);
    if (h - tail_.load(std::memory_order_acquire) >= N) {
      return false;
    }
    items_[h & (N - 1)] = v;
    head_.store(h + 1, std::memory_order_release);
    return true;
  }

  // --- consumer thread ---
  bool pop(T& out) {
    const std::size_t t = tail_.load(std::memory_order_relaxed);
    if (t == head_.load(std::memory_order_acquire)) {
      return false;
    }
    out = items_[t & (N - 1)];
    tail_.store(t + 1, std::memory_order_release);
    return true;
  }

private:
  std::array<T, N> items_{};
  std::atomic<std::size_t> head_{0};
  std::atomic<std::size_t> tail_{0};
  static_assert(std::atomic<std::size_t>::is_always_lock_free);
};

} // namespace bounce::plugin
