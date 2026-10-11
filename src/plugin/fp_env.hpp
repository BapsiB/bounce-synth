// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Floating-point environment for the physics (B1.1).
//
// The engine's numerics contract keeps IEEE-754 subnormals alive at run time
// (config/fp-determinism.cmake, tests/test_fp_environment.cpp); every gate and test runs
// that way. Audio hosts often run their audio threads with flush-to-zero /
// denormals-are-zero on (and JUCE's ScopedNoDenormals turns it on). So the live physics
// opens this guard: inside it subnormals are kept, whatever the calling thread had, and
// the caller's mode comes back on exit. Same results on the audio thread, the message
// thread and in the tests. Costs a register read, plus a write only when a flag was set.

#include <cstdint>

#if defined(__x86_64__) || defined(__i386__)
#include <xmmintrin.h>
#endif

namespace bounce::plugin {

class ScopedIeeeSubnormals {
public:
  ScopedIeeeSubnormals() noexcept {
#if defined(__aarch64__)
    std::uint64_t fpcr = 0;
    asm volatile("mrs %0, fpcr" : "=r"(fpcr));
    saved_ = fpcr;
    // FZ (bit 24) flushes subnormals; with FEAT_AFP, FIZ (bit 0) flushes inputs and AH
    // (bit 1) switches to alternate handling. Clearing bits that a core lacks is harmless.
    constexpr std::uint64_t kFlush = (1ull << 24) | (1ull << 1) | (1ull << 0);
    if ((fpcr & kFlush) != 0) {
      asm volatile("msr fpcr, %0" : : "r"(fpcr & ~kFlush));
      changed_ = true;
    }
#elif defined(__x86_64__) || defined(__i386__)
    const unsigned csr = _mm_getcsr();
    saved_ = csr;
    constexpr unsigned kFtzDaz = 0x8000u | 0x0040u; // FTZ (bit 15), DAZ (bit 6)
    if ((csr & kFtzDaz) != 0) {
      _mm_setcsr(csr & ~kFtzDaz);
      changed_ = true;
    }
#endif
  }

  ~ScopedIeeeSubnormals() {
    if (!changed_) {
      return;
    }
#if defined(__aarch64__)
    asm volatile("msr fpcr, %0" : : "r"(saved_));
#elif defined(__x86_64__) || defined(__i386__)
    _mm_setcsr(static_cast<unsigned>(saved_));
#endif
  }

  ScopedIeeeSubnormals(const ScopedIeeeSubnormals&) = delete;
  ScopedIeeeSubnormals& operator=(const ScopedIeeeSubnormals&) = delete;

private:
  std::uint64_t saved_ = 0;
  bool changed_ = false;
};

// Test helper: turn flush-to-zero on or off for the calling thread (as a host might).
inline void set_flush_to_zero_for_tests(bool on) noexcept {
#if defined(__aarch64__)
  std::uint64_t fpcr = 0;
  asm volatile("mrs %0, fpcr" : "=r"(fpcr));
  constexpr std::uint64_t kFZ = 1ull << 24;
  fpcr = on ? (fpcr | kFZ) : (fpcr & ~kFZ);
  asm volatile("msr fpcr, %0" : : "r"(fpcr));
#elif defined(__x86_64__) || defined(__i386__)
  constexpr unsigned kFtzDaz = 0x8000u | 0x0040u;
  const unsigned csr = _mm_getcsr();
  _mm_setcsr(on ? (csr | kFtzDaz) : (csr & ~kFtzDaz));
#else
  (void)on;
#endif
}

} // namespace bounce::plugin
