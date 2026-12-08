#include "ntk/simd.hpp"

#include <cstring>
#include <string>
#include <utility>

// ---- platform / compiler detection ----------------------------------------
#if defined(__x86_64__) || defined(_M_X64)
#  define NTK_X86_64 1
#endif
#if (defined(__GNUC__) || defined(__clang__)) && defined(NTK_X86_64)
#  define NTK_X86_SIMD 1
#  include <cpuid.h>
#  include <immintrin.h>
#endif
#if defined(_MSC_VER) && defined(NTK_X86_64)
#  include <intrin.h>
#  include <immintrin.h>
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#  define NTK_ARM64 1
#  if defined(__linux__)
#    include <sys/auxv.h>
#    if defined(__has_include)
#      if __has_include(<asm/hwcap.h>)
#        include <asm/hwcap.h>
#      endif
#    endif
#  endif
#  if defined(__GNUC__) || defined(__clang__)
#    define NTK_ARM_SIMD 1
#    include <arm_acle.h>
#    include <arm_neon.h>
#  endif
#endif

#if defined(__GNUC__) || defined(__clang__)
#  define NTK_TARGET(x) __attribute__((target(x)))
#else
#  define NTK_TARGET(x)
#endif

namespace ntk::simd {
namespace {

// ---------------------------------------------------------------------------
//  Portable reference CRC-32C table (reflected polynomial 0x82F63B78).
// ---------------------------------------------------------------------------
struct CrcTable {
  std::uint32_t t[256];
  constexpr CrcTable() : t{} {
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int j = 0; j < 8; ++j)
        c = (c >> 1) ^ (0x82F63B78u & (0u - (c & 1u)));
      t[i] = c;
    }
  }
};
constexpr CrcTable kCrcTable{};

// ---- forward declarations of every path we may dispatch to ----------------
std::uint32_t crc_scalar(const void*, std::size_t, std::uint32_t);
bool          eq_scalar(const void*, const void*, std::size_t);

#if defined(NTK_X86_SIMD)
std::uint32_t crc_sse42   (const void*, std::size_t, std::uint32_t);
bool          eq_sse2     (const void*, const void*, std::size_t);
bool          eq_avx2     (const void*, const void*, std::size_t);
bool          eq_avx512bw (const void*, const void*, std::size_t);
#endif

#if defined(NTK_ARM_SIMD)
std::uint32_t crc_armv8   (const void*, std::size_t, std::uint32_t);
bool          eq_neon     (const void*, const void*, std::size_t);
#endif

// ---------------------------------------------------------------------------
//  Scalar reference implementations — the correctness oracle.
// ---------------------------------------------------------------------------
std::uint32_t crc_scalar(const void* data, std::size_t n, std::uint32_t seed) {
  auto p = static_cast<const std::uint8_t*>(data);
  std::uint32_t c = seed ^ 0xFFFFFFFFu;
  while (n--) c = (c >> 8) ^ kCrcTable.t[(c ^ *p++) & 0xFF];
  return c ^ 0xFFFFFFFFu;
}

bool eq_scalar(const void* a, const void* b, std::size_t n) {
  return std::memcmp(a, b, n) == 0;
}

// ---------------------------------------------------------------------------
//  x86-64 accelerated paths (SSE4.2 CRC / SSE2 / AVX2 / AVX-512BW memeq).
//  The CRC32 instruction and the 64-bit intrinsic are x86-64-only.
// ---------------------------------------------------------------------------
#if defined(NTK_X86_SIMD)

NTK_TARGET("sse4.2")
std::uint32_t crc_sse42(const void* data, std::size_t n, std::uint32_t seed) {
  auto p = static_cast<const std::uint8_t*>(data);
  std::uint32_t c = seed ^ 0xFFFFFFFFu;
  while (n >= 8) {
    std::uint64_t v;
    std::memcpy(&v, p, 8);
    c = static_cast<std::uint32_t>(_mm_crc32_u64(c, v));
    p += 8; n -= 8;
  }
  while (n--) c = static_cast<std::uint32_t>(_mm_crc32_u8(c, *p++));
  return c ^ 0xFFFFFFFFu;
}

NTK_TARGET("sse2")
bool eq_sse2(const void* a, const void* b, std::size_t n) {
  auto pa = static_cast<const std::uint8_t*>(a);
  auto pb = static_cast<const std::uint8_t*>(b);
  while (n >= 16) {
    __m128i va = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pa));
    __m128i vb = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pb));
    if (_mm_movemask_epi8(_mm_cmpeq_epi8(va, vb)) != 0xFFFF) return false;
    pa += 16; pb += 16; n -= 16;
  }
  while (n--) if (*pa++ != *pb++) return false;
  return true;
}

NTK_TARGET("avx2")
bool eq_avx2(const void* a, const void* b, std::size_t n) {
  auto pa = static_cast<const std::uint8_t*>(a);
  auto pb = static_cast<const std::uint8_t*>(b);
  while (n >= 32) {
    __m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(pa));
    __m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(pb));
    if (_mm256_movemask_epi8(_mm256_cmpeq_epi8(va, vb)) != -1) return false;
    pa += 32; pb += 32; n -= 32;
  }
  while (n--) if (*pa++ != *pb++) return false;
  return true;
}

NTK_TARGET("avx512f,avx512bw")
bool eq_avx512bw(const void* a, const void* b, std::size_t n) {
  auto pa = static_cast<const std::uint8_t*>(a);
  auto pb = static_cast<const std::uint8_t*>(b);
  while (n >= 64) {
    __m512i va = _mm512_loadu_si512(pa);
    __m512i vb = _mm512_loadu_si512(pb);
    if (_mm512_cmpneq_epi8_mask(va, vb) != 0) return false;
    pa += 64; pb += 64; n -= 64;
  }
  if (n) {
    __mmask64 mask = static_cast<__mmask64>((1ull << n) - 1);  // 1 <= n <= 63 here
    __m512i va = _mm512_maskz_loadu_epi8(mask, pa);
    __m512i vb = _mm512_maskz_loadu_epi8(mask, pb);
    if (_mm512_cmpneq_epi8_mask(va, vb) != 0) return false;
  }
  return true;
}

#endif  // NTK_X86_SIMD

// ---------------------------------------------------------------------------
//  aarch64 accelerated paths (ARMv8 CRC / NEON memeq).
// ---------------------------------------------------------------------------
#if defined(NTK_ARM_SIMD)

NTK_TARGET("+crc")
std::uint32_t crc_armv8(const void* data, std::size_t n, std::uint32_t seed) {
  auto p = static_cast<const std::uint8_t*>(data);
  std::uint32_t c = seed ^ 0xFFFFFFFFu;
  while (n >= 8) {
    std::uint64_t v;
    std::memcpy(&v, p, 8);
    c = __crc32cd(c, v);
    p += 8; n -= 8;
  }
  while (n--) c = __crc32cb(c, *p++);
  return c ^ 0xFFFFFFFFu;
}

bool eq_neon(const void* a, const void* b, std::size_t n) {
  auto pa = static_cast<const std::uint8_t*>(a);
  auto pb = static_cast<const std::uint8_t*>(b);
  while (n >= 16) {
    uint8x16_t va = vld1q_u8(pa);
    uint8x16_t vb = vld1q_u8(pb);
    if (vminvq_u8(vceqq_u8(va, vb)) != 0xFF) return false;
    pa += 16; pb += 16; n -= 16;
  }
  while (n--) if (*pa++ != *pb++) return false;
  return true;
}

#endif  // NTK_ARM_SIMD

// ---------------------------------------------------------------------------
//  Runtime CPU feature detection.
// ---------------------------------------------------------------------------
struct X86Caps { bool sse42 = false, avx2 = false, avx512bw = false; };

#if defined(NTK_X86_64)
X86Caps detect_x86() {
  X86Caps c{};
#if defined(_MSC_VER)
  int r[4];
  __cpuid(r, 0);
  const int max_leaf = r[0];
  if (max_leaf < 1) return c;
  __cpuid(r, 1);
  const bool osxsave = ((r[2] >> 27) & 1) != 0;
  const bool avx     = ((r[2] >> 28) & 1) != 0;
  c.sse42 = ((r[2] >> 20) & 1) != 0;
  bool ok_ymm = false, ok_zmm = false;
  if (osxsave && avx) {
    const unsigned long long xcr0 = _xgetbv(0);
    ok_ymm = (xcr0 & 0x6) == 0x6;
    ok_zmm = (xcr0 & 0xE6) == 0xE6;
  }
  if (max_leaf >= 7) {
    __cpuidex(r, 7, 0);
    c.avx2     = ok_ymm && (((r[1] >> 5) & 1) != 0);
    c.avx512bw = ok_zmm && (((r[1] >> 16) & 1) != 0)
                       && (((r[1] >> 30) & 1) != 0);
  }
#else
  unsigned int eax, ebx, ecx, edx;
  const unsigned int max_leaf = __get_cpuid_max(0, nullptr);
  if (max_leaf < 1) return c;
  __get_cpuid(1, &eax, &ebx, &ecx, &edx);
  const bool osxsave = ((ecx >> 27) & 1u) != 0;
  const bool avx     = ((ecx >> 28) & 1u) != 0;
  c.sse42 = ((ecx >> 20) & 1u) != 0;
  bool ok_ymm = false, ok_zmm = false;
  if (osxsave && avx) {
    unsigned int lo, hi;
    __asm__ __volatile__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    const unsigned long long xcr0 = (static_cast<unsigned long long>(hi) << 32) | lo;
    ok_ymm = (xcr0 & 0x6) == 0x6;
    ok_zmm = (xcr0 & 0xE6) == 0xE6;
  }
  if (max_leaf >= 7) {
    __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx);
    c.avx2     = ok_ymm && (((ebx >> 5) & 1u) != 0);
    c.avx512bw = ok_zmm && (((ebx >> 16) & 1u) != 0)
                       && (((ebx >> 30) & 1u) != 0);
  }
#endif
  return c;
}
#endif  // NTK_X86_64

struct ArmCaps { bool neon = false, crc32 = false; };

#if defined(NTK_ARM64)
ArmCaps detect_arm() {
  ArmCaps c{};
#if defined(__linux__)
  const unsigned long hwcap = getauxval(AT_HWCAP);
  c.neon = (hwcap & (1ul << 1)) != 0;               // HWCAP_ASIMD
#  if defined(HWCAP_CRC32)
  c.crc32 = (hwcap & HWCAP_CRC32) != 0;
#  endif
#else
  c.neon = true;                                    // ARMv8-A baseline
  c.crc32 = true;
#endif
  return c;
}
#endif

// ---------------------------------------------------------------------------
//  Dispatch table.
// ---------------------------------------------------------------------------
struct Dispatch {
  Features f{};
  std::uint32_t (*crc_impl)(const void*, std::size_t, std::uint32_t) = &crc_scalar;
  bool          (*eq_impl) (const void*, const void*, std::size_t)   = &eq_scalar;
  std::string isa;
};

Dispatch make_dispatch() {
  Dispatch d;

#if defined(NTK_X86_64)
  const X86Caps x = detect_x86();
  d.f.sse42    = x.sse42;
  d.f.avx2     = x.avx2;
  d.f.avx512bw = x.avx512bw;
#elif defined(NTK_ARM64)
  const ArmCaps a = detect_arm();
  d.f.neon      = a.neon;
  d.f.arm_crc32 = a.crc32;
#endif

  // Prefer the widest available path; SSE2 is baseline on x86-64.
#if defined(NTK_X86_SIMD)
  d.eq_impl = &eq_sse2;
  if (d.f.avx2)     d.eq_impl = &eq_avx2;
  if (d.f.avx512bw) d.eq_impl = &eq_avx512bw;
  if (d.f.sse42)    d.crc_impl = &crc_sse42;
#elif defined(NTK_ARM_SIMD)
  if (d.f.neon)      d.eq_impl  = &eq_neon;
  if (d.f.arm_crc32) d.crc_impl = &crc_armv8;
#endif

  // Human-readable summary — matches the doc-comment in ntk/simd.hpp.
  std::string s = "memeq=";
#if defined(NTK_X86_SIMD)
  if (d.f.avx512bw)   s += "avx512bw";
  else if (d.f.avx2)  s += "avx2";
  else                s += "sse2";
#elif defined(NTK_ARM_SIMD)
  s += d.f.neon ? "neon" : "scalar";
#else
  s += "scalar";
#endif
  s += " crc32c=";
#if defined(NTK_X86_SIMD)
  s += d.f.sse42 ? "sse4.2" : "scalar";
#elif defined(NTK_ARM_SIMD)
  s += d.f.arm_crc32 ? "armv8" : "scalar";
#else
  s += "scalar";
#endif
  d.isa = std::move(s);
  return d;
}

const Dispatch& dispatch() {
  static const Dispatch d = make_dispatch();   // thread-safe since C++11
  return d;
}

}  // namespace

// ---------------------------------------------------------------------------
//  Public API.
// ---------------------------------------------------------------------------
const Features& features() noexcept { return dispatch().f; }

const char* active_isa() noexcept { return dispatch().isa.c_str(); }

std::uint32_t crc32c(const void* data, std::size_t n, std::uint32_t seed) noexcept {
  return dispatch().crc_impl(data, n, seed);
}

bool memeq(const void* a, const void* b, std::size_t n) noexcept {
  return dispatch().eq_impl(a, b, n);
}

namespace ref {
std::uint32_t crc32c(const void* data, std::size_t n, std::uint32_t seed) noexcept {
  return crc_scalar(data, n, seed);
}
bool memeq(const void* a, const void* b, std::size_t n) noexcept {
  return eq_scalar(a, b, n);
}
}  // namespace ref

}  // namespace ntk::simd
