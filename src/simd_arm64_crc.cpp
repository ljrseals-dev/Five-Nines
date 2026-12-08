// Hardware CRC-32C via the ARMv8 CRC instructions (crc32cd / crc32cb).
// Build with -march=armv8-a+crc (the Makefile does this for this file only). The caller (simd.cpp)
// only dispatches here after a runtime CPU check, so the rest of the binary stays baseline ARMv8.
#include <cstddef>
#include <cstdint>
#include <cstring>

#if !(defined(__aarch64__) || defined(_M_ARM64) || defined(NTK_ARM_SHIM_TEST))
#error "simd_arm64_crc.cpp is AArch64 only"
#endif

#if defined(_MSC_VER)
#include <intrin.h>  // UNTESTED: MSVC on Windows-on-ARM64 exposes __crc32cd/__crc32cb here
#else
#if !defined(__ARM_FEATURE_CRC32)
#error "compile this file with -march=armv8-a+crc"
#endif
#include <arm_acle.h>
#endif

// Raw CRC state in/out: no pre/post inversion (simd.cpp applies the standard CRC-32C inversion).
extern "C" std::uint32_t ntk_crc32c_armv8_raw(const std::uint8_t* p, std::size_t n, std::uint32_t s) noexcept {
  while (n >= 8) {
    std::uint64_t v;
    std::memcpy(&v, p, 8);  // little-endian load: matches the byte order crc32cd consumes
    s = __crc32cd(s, v);
    p += 8;
    n -= 8;
  }
  while (n--) s = __crc32cb(s, *p++);
  return s;
}
