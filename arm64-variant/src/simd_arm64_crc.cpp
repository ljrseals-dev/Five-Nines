// ============================================================================
// FILE: src/simd_arm64_crc.cpp
// Hardware CRC-32C via ARMv8 CRC instructions (crc32cd / crc32cb).
// MUST be compiled with -march=armv8-a+crc (the Makefile does this for this
// one object only). __ARM_FEATURE_CRC32 is what gates the intrinsics in
// <arm_acle.h>, and a target attribute on the function would not define it
// at preprocessing time — hence a dedicated translation unit.
// ============================================================================
#include <cstddef>
#include <cstdint>
#include <cstring>

#if !(defined(__aarch64__) || defined(_M_ARM64))
#  error "simd_arm64_crc.cpp is aarch64 only"
#endif
#if !defined(__ARM_FEATURE_CRC32)
#  error "simd_arm64_crc.cpp must be compiled with -march=armv8-a+crc (see ARCHFLAGS in the Makefile)"
#endif

#include <arm_acle.h>

extern "C" std::uint32_t ntk_crc32c_armv8(const void* data, std::size_t n, std::uint32_t seed) {
  auto p = static_cast<const std::uint8_t*>(data);
  std::uint32_t c = seed ^ 0xFFFFFFFFu;
  while (n >= 8) {
    std::uint64_t v;
    std::memcpy(&v, p, sizeof v);
    c = __crc32cd(c, v);            // 64-bit word, little-endian byte order
    p += 8; n -= 8;
  }
  while (n--) c = __crc32cb(c, *p++);
  return c ^ 0xFFFFFFFFu;
}
