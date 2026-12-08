// ============================================================================
// FILE: src/simd_arm64.cpp
// Linux aarch64 runtime dispatch for ntk::simd.
// Portable scalar reference + NEON memeq; hardware CRC-32C lives in
// src/simd_arm64_crc.cpp (compiled with -march=armv8-a+crc).
// ============================================================================
#include "ntk/simd.hpp"

#include <cstring>
#include <string>

#if !defined(__linux__) || !(defined(__aarch64__) || defined(_M_ARM64))
#  error "src/simd_arm64.cpp targets Linux aarch64 only; use src/simd.cpp elsewhere."
#endif

#include <sys/auxv.h>
#include <arm_neon.h>

// HWCAP feature bits (from <asm/hwcap.h>; fallbacks for older headers).
#ifndef HWCAP_ASIMD
#  define HWCAP_ASIMD (1UL << 1)
#endif
#ifndef HWCAP_CRC32
#  define HWCAP_CRC32 (1UL << 7)
#endif

// Defined in src/simd_arm64_crc.cpp.
extern "C" std::uint32_t ntk_crc32c_armv8(const void*, std::size_t, std::uint32_t);

namespace ntk::simd {
namespace {

// ---------------------------------------------------------------------------
//  Portable reference — the oracle every fast path is validated against.
// ---------------------------------------------------------------------------
struct CrcTable {
  std::uint32_t t[256];
  constexpr CrcTable() : t{} {
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int j = 0; j < 8; ++j) c = (c >> 1) ^ (0x82F63B78u & (0u - (c & 1u)));
      t[i] = c;
    }
  }
};
constexpr CrcTable kCrcTable{};

std::uint32_t crc_scalar(const void* data, std::size_t n, std::uint32_t seed) {
  if (n == 0) return seed;
  auto p = static_cast<const std::uint8_t*>(data);
  std::uint32_t c = seed ^ 0xFFFFFFFFu;
  while (n--) c = (c >> 8) ^ kCrcTable.t[(c ^ *p++) & 0xFF];
  return c ^ 0xFFFFFFFFu;
}

bool eq_scalar(const void* a, const void* b, std::size_t n) {
  if (n == 0) return true;          // avoids memcmp(null,null,0)
  return std::memcmp(a, b, n) == 0;
}

// ---------------------------------------------------------------------------
//  NEON memeq. ASIMD is mandatory on AArch64, but we still gate on HWCAP so
//  the dispatch table tells the truth. 64-byte unroll = 4x16 loads per pass;
//  vminvq_u8 reduces the 16-byte compare mask to a single byte.
// ---------------------------------------------------------------------------
bool eq_neon(const void* a, const void* b, std::size_t n) {
  auto pa = static_cast<const std::uint8_t*>(a);
  auto pb = static_cast<const std::uint8_t*>(b);

  while (n >= 64) {
    uint8x16_t a0 = vld1q_u8(pa +  0), b0 = vld1q_u8(pb +  0);
    uint8x16_t a1 = vld1q_u8(pa + 16), b1 = vld1q_u8(pb + 16);
    uint8x16_t a2 = vld1q_u8(pa + 32), b2 = vld1q_u8(pb + 32);
    uint8x16_t a3 = vld1q_u8(pa + 48), b3 = vld1q_u8(pb + 48);
    uint8x16_t m01 = vandq_u8(vceqq_u8(a0, b0), vceqq_u8(a1, b1));
    uint8x16_t m23 = vandq_u8(vceqq_u8(a2, b2), vceqq_u8(a3, b3));
    if (vminvq_u8(vandq_u8(m01, m23)) != 0xFF) return false;
    pa += 64; pb += 64; n -= 64;
  }
  while (n >= 16) {
    if (vminvq_u8(vceqq_u8(vld1q_u8(pa), vld1q_u8(pb))) != 0xFF) return false;
    pa += 16; pb += 16; n -= 16;
  }
  while (n--) if (*pa++ != *pb++) return false;
  return true;
}

// ---------------------------------------------------------------------------
//  Runtime detection via getauxval(AT_HWCAP).
// ---------------------------------------------------------------------------
struct Caps { bool asimd = false, crc32 = false; };

Caps detect_caps() {
  Caps c{};
  const unsigned long hwcap = ::getauxval(AT_HWCAP);
  if (hwcap == 0) {                 // ancient kernel / unusual sandbox
    c.asimd = true;                 // ASIMD is architecturally mandatory
    c.crc32 = false;                // assume worst case for the optional ext
    return c;
  }
  c.asimd = (hwcap & HWCAP_ASIMD) != 0;
  c.crc32 = (hwcap & HWCAP_CRC32) != 0;
  return c;
}

// ---------------------------------------------------------------------------
//  Dispatch table — lazy, thread-safe since C++11.
// ---------------------------------------------------------------------------
struct Dispatch {
  Features f{};
  std::uint32_t (*crc_impl)(const void*, std::size_t, std::uint32_t) = &crc_scalar;
  bool          (*eq_impl) (const void*, const void*, std::size_t)   = &eq_scalar;
  std::string isa;
};

const Dispatch& dispatch() {
  static const Dispatch d = [] {
    Dispatch d;
    const Caps c = detect_caps();
    d.f.neon      = c.asimd;
    d.f.arm_crc32 = c.crc32;

    d.eq_impl  = c.asimd ? &eq_neon          : &eq_scalar;
    d.crc_impl = c.crc32 ? &ntk_crc32c_armv8 : &crc_scalar;

    d.isa = std::string("memeq=") + (c.asimd ? "neon" : "scalar")
          + " crc32c=" + (c.crc32 ? "armv8" : "scalar");
    return d;
  }();
  return d;
}

}  // namespace

const Features& features() noexcept { return dispatch().f; }
const char*     active_isa() noexcept { return dispatch().isa.c_str(); }

std::uint32_t crc32c(const void* data, std::size_t n, std::uint32_t seed) noexcept {
  return dispatch().crc_impl(data, n, seed);
}
bool memeq(const void* a, const void* b, std::size_t n) noexcept {
  return dispatch().eq_impl(a, b, n);
}

namespace ref {
std::uint32_t crc32c(const void* d, std::size_t n, std::uint32_t s) noexcept { return crc_scalar(d, n, s); }
bool memeq(const void* a, const void* b, std::size_t n) noexcept             { return eq_scalar(a, b, n); }
}  // namespace ref

}  // namespace ntk::simd
