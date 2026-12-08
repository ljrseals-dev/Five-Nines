// TEST-ONLY stand-in for <arm_neon.h>, just the intrinsics src/simd.cpp uses, with the documented
// semantics. It lets an x86 host exercise the AArch64 code path (loop structure, tails, dispatch).
// It does NOT validate real instruction behaviour: run the suite on real aarch64 (or qemu-user) for that.
#pragma once
#include <cstdint>
#include <cstring>
struct uint8x16_t { std::uint8_t v[16]; };
inline uint8x16_t vld1q_u8(const std::uint8_t* p) { uint8x16_t r; std::memcpy(r.v, p, 16); return r; }
inline uint8x16_t vceqq_u8(uint8x16_t a, uint8x16_t b) {
  uint8x16_t r;
  for (int i = 0; i < 16; ++i) r.v[i] = a.v[i] == b.v[i] ? 0xFF : 0x00;
  return r;
}
inline std::uint8_t vminvq_u8(uint8x16_t a) {
  std::uint8_t m = 0xFF;
  for (int i = 0; i < 16; ++i) m = a.v[i] < m ? a.v[i] : m;
  return m;
}
