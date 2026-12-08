#include "ntk/simd.hpp"

#include <array>
#include <cstring>
#include <string>

#if defined(NTK_ARM_SHIM_TEST)  // test build on x86: AArch64 path against portable stand-ins (tests/arm_shim)
#define NTK_ARM 1
#include <arm_neon.h>
#elif defined(__x86_64__) || defined(_M_X64)
#define NTK_X86 1
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#elif defined(__aarch64__) || defined(_M_ARM64)
#define NTK_ARM 1
#include <arm_neon.h>
#if defined(__linux__)
#include <sys/auxv.h>
#ifndef HWCAP_CRC32
#define HWCAP_CRC32 (1 << 7)
#endif
#elif defined(_WIN32)
#include <windows.h>
#endif
#endif

#if defined(__GNUC__) || defined(__clang__)
#define NTK_TARGET(x) __attribute__((target(x)))
#else
#define NTK_TARGET(x)
#endif

namespace ntk::simd {
namespace {

constexpr std::array<std::uint32_t, 256> make_table() {
  std::array<std::uint32_t, 256> t{};
  for (std::uint32_t i = 0; i < 256; ++i) {
    std::uint32_t c = i;
    for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0x82F63B78u : c >> 1;
    t[i] = c;
  }
  return t;
}
constexpr auto kTable = make_table();

std::uint32_t crc_sw(const std::uint8_t* p, std::size_t n, std::uint32_t s) noexcept {
  while (n--) s = kTable[(s ^ *p++) & 0xFF] ^ (s >> 8);
  return s;
}
bool eq_sw(const void* a, const void* b, std::size_t n) noexcept { return n == 0 || std::memcmp(a, b, n) == 0; }

#ifdef NTK_X86
NTK_TARGET("sse4.2") std::uint32_t crc_sse42(const std::uint8_t* p, std::size_t n, std::uint32_t s) noexcept {
  std::uint64_t c = s;
  while (n >= 8) {
    std::uint64_t v;
    std::memcpy(&v, p, 8);
    c = _mm_crc32_u64(c, v);
    p += 8;
    n -= 8;
  }
  auto r = static_cast<std::uint32_t>(c);
  while (n--) r = _mm_crc32_u8(r, *p++);
  return r;
}

NTK_TARGET("avx2") bool eq_avx2(const void* a, const void* b, std::size_t n) noexcept {
  auto* x = static_cast<const std::uint8_t*>(a);
  auto* y = static_cast<const std::uint8_t*>(b);
  while (n >= 32) {
    __m256i u = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(x));
    __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(y));
    if (_mm256_movemask_epi8(_mm256_cmpeq_epi8(u, v)) != -1) return false;
    x += 32; y += 32; n -= 32;
  }
  return n == 0 || std::memcmp(x, y, n) == 0;
}

NTK_TARGET("avx512f,avx512bw") bool eq_avx512(const void* a, const void* b, std::size_t n) noexcept {
  auto* x = static_cast<const std::uint8_t*>(a);
  auto* y = static_cast<const std::uint8_t*>(b);
  while (n >= 64) {
    __m512i u = _mm512_loadu_si512(x);
    __m512i v = _mm512_loadu_si512(y);
    if (_mm512_cmpeq_epi8_mask(u, v) != ~0ULL) return false;
    x += 64; y += 64; n -= 64;
  }
  if (n) {  // masked tail: masked-out lanes never fault
    __mmask64 m = (1ULL << n) - 1;
    __m512i u = _mm512_maskz_loadu_epi8(m, x);
    __m512i v = _mm512_maskz_loadu_epi8(m, y);
    return _mm512_cmpeq_epi8_mask(u, v) == ~0ULL;
  }
  return true;
}
#endif

#ifdef NTK_ARM
// ARMv8 CRC lives in its own translation unit (src/simd_arm64_crc.cpp, built with -march=armv8-a+crc):
// <arm_acle.h> only exposes the CRC intrinsics when that feature macro is set at preprocessing time, and
// a per-function target attribute does not provide that on every compiler. Runtime dispatch keeps it safe.
extern "C" std::uint32_t ntk_crc32c_armv8_raw(const std::uint8_t* p, std::size_t n, std::uint32_t state) noexcept;
bool eq_neon(const void* a, const void* b, std::size_t n) noexcept {
  auto* x = static_cast<const std::uint8_t*>(a);
  auto* y = static_cast<const std::uint8_t*>(b);
  while (n >= 16) {
    if (vminvq_u8(vceqq_u8(vld1q_u8(x), vld1q_u8(y))) != 0xFF) return false;
    x += 16; y += 16; n -= 16;
  }
  return n == 0 || std::memcmp(x, y, n) == 0;
}
#endif

Features detect() noexcept {
  Features f;
#ifdef NTK_X86
#if defined(__GNUC__) || defined(__clang__)
  __builtin_cpu_init();
  f.sse42 = __builtin_cpu_supports("sse4.2");
  f.avx2 = __builtin_cpu_supports("avx2");
  f.avx512bw = __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw");
#elif defined(_MSC_VER)  // UNTESTED; does not verify OS XSAVE state for AVX-512.
  int r[4];
  __cpuid(r, 1);
  f.sse42 = (r[2] >> 20) & 1;
  __cpuidex(r, 7, 0);
  f.avx2 = (r[1] >> 5) & 1;
  f.avx512bw = ((r[1] >> 16) & 1) && ((r[1] >> 30) & 1);
#endif
#elif defined(NTK_ARM)
  f.neon = true;
#if defined(NTK_ARM_SHIM_TEST)
  f.arm_crc32 = true;
#elif defined(__linux__)
  f.arm_crc32 = (getauxval(AT_HWCAP) & HWCAP_CRC32) != 0;
#elif defined(__APPLE__)
  f.arm_crc32 = true;
#elif defined(_WIN32)
  f.arm_crc32 = IsProcessorFeaturePresent(PF_ARM_V8_CRC32_INSTRUCTIONS_AVAILABLE) != 0;
#endif
#endif
  return f;
}

using CrcFn = std::uint32_t (*)(const std::uint8_t*, std::size_t, std::uint32_t) noexcept;
using EqFn = bool (*)(const void*, const void*, std::size_t) noexcept;
struct Dispatch {
  CrcFn crc = crc_sw;
  EqFn eq = eq_sw;
  std::string name;
};

const Dispatch& dispatch() noexcept {
  static const Dispatch d = [] {
    Dispatch r;
    const Features& f = features();
    std::string eq = "scalar", crc = "scalar";
#ifdef NTK_X86
    if (f.sse42) { r.crc = crc_sse42; crc = "sse4.2"; }
    if (f.avx512bw) { r.eq = eq_avx512; eq = "avx512bw"; }
    else if (f.avx2) { r.eq = eq_avx2; eq = "avx2"; }
#elif defined(NTK_ARM)
    if (f.arm_crc32) { r.crc = ntk_crc32c_armv8_raw; crc = "arm-crc32"; }
    if (f.neon) { r.eq = eq_neon; eq = "neon"; }
#endif
    (void)f;
    r.name = "memeq=" + eq + " crc32c=" + crc;
    return r;
  }();
  return d;
}

}  // namespace

const Features& features() noexcept {
  static const Features f = detect();
  return f;
}
const char* active_isa() noexcept { return dispatch().name.c_str(); }

std::uint32_t crc32c(const void* data, std::size_t n, std::uint32_t seed) noexcept {
  return ~dispatch().crc(static_cast<const std::uint8_t*>(data), n, ~seed);
}
bool memeq(const void* a, const void* b, std::size_t n) noexcept { return dispatch().eq(a, b, n); }

namespace ref {
std::uint32_t crc32c(const void* data, std::size_t n, std::uint32_t seed) noexcept {
  return ~crc_sw(static_cast<const std::uint8_t*>(data), n, ~seed);
}
bool memeq(const void* a, const void* b, std::size_t n) noexcept { return eq_sw(a, b, n); }
}  // namespace ref

}  // namespace ntk::simd
