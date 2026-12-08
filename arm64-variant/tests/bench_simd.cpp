// ============================================================================
// FILE: tests/bench_simd.cpp
// ============================================================================
#include "ntk/simd.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
double mib_per_s(std::size_t bytes, double secs) {
  return static_cast<double>(bytes) / secs / (1024.0 * 1024.0);
}
}  // namespace

int main() {
  const std::size_t N = 1u << 24;               // 16 MiB working set
  std::vector<std::uint8_t> a(N), b(N);
  for (std::size_t i = 0; i < N; ++i)
    a[i] = static_cast<std::uint8_t>((i * 2654435761u) >> 13);
  std::memcpy(b.data(), a.data(), N);

  std::printf("active: %s   working set: %zu MiB\n",
              ntk::simd::active_isa(), N >> 20);

  const int iters = 8;
  const std::size_t total = static_cast<std::size_t>(iters) * N;

  {  // ---- CRC-32C ----
    std::uint32_t s_ref = 0, s_hw = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < iters; ++i) s_ref ^= ntk::simd::ref::crc32c(a.data(), N, std::uint32_t(i));
    auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < iters; ++i) s_hw  ^= ntk::simd::crc32c    (a.data(), N, std::uint32_t(i));
    auto t2 = std::chrono::steady_clock::now();

    const double d_ref = std::chrono::duration<double>(t1 - t0).count();
    const double d_hw  = std::chrono::duration<double>(t2 - t1).count();
    std::printf("crc32c    ref    : %8.1f MiB/s  (checksum %08x)\n", mib_per_s(total, d_ref), s_ref);
    std::printf("crc32c    dispatch: %8.1f MiB/s  (checksum %08x)  speedup x%.1f\n",
                mib_per_s(total, d_hw), s_hw, d_ref / d_hw);
    if (s_ref != s_hw) { std::puts("CRC MISMATCH"); return 1; }
  }

  {  // ---- memeq ----
    bool r_ref = true, r_hw = true;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < iters; ++i) r_ref &= ntk::simd::ref::memeq(a.data(), b.data(), N);
    auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < iters; ++i) r_hw  &= ntk::simd::memeq    (a.data(), b.data(), N);
    auto t2 = std::chrono::steady_clock::now();

    const double d_ref = std::chrono::duration<double>(t1 - t0).count();
    const double d_hw  = std::chrono::duration<double>(t2 - t1).count();
    std::printf("memeq     ref    : %8.1f MiB/s  (result %d)\n", mib_per_s(total, d_ref), int(r_ref));
    std::printf("memeq     dispatch: %8.1f MiB/s  (result %d)  speedup x%.1f\n",
                mib_per_s(total, d_hw), int(r_hw), d_ref / d_hw);
    if (!r_ref || !r_hw) { std::puts("MEMEQ MISMATCH"); return 1; }
  }
  return 0;
}
