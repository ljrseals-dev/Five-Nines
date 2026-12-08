#pragma once
// SIMD hot paths with a portable scalar reference and runtime CPU dispatch.
//   crc32c : SSE4.2 (x86-64) / ARMv8 CRC (aarch64) / scalar table
//   memeq  : AVX-512BW / AVX2 (x86-64) / NEON (aarch64) / memcmp
// Every accelerated path must agree with ntk::simd::ref (enforced by tests).
#include <cstddef>
#include <cstdint>

namespace ntk::simd {

struct Features {
  bool sse42 = false, avx2 = false, avx512bw = false;  // x86-64
  bool neon = false, arm_crc32 = false;                // aarch64
};

const Features& features() noexcept;
const char* active_isa() noexcept;  // e.g. "memeq=avx512bw crc32c=sse4.2"

// Standard CRC-32C (Castagnoli). Chain with: crc32c(b, nb, crc32c(a, na)).
std::uint32_t crc32c(const void* data, std::size_t n, std::uint32_t seed = 0) noexcept;
bool memeq(const void* a, const void* b, std::size_t n) noexcept;

namespace ref {  // portable reference implementations
std::uint32_t crc32c(const void* data, std::size_t n, std::uint32_t seed = 0) noexcept;
bool memeq(const void* a, const void* b, std::size_t n) noexcept;
}  // namespace ref

}  // namespace ntk::simd
