// TEST-ONLY stand-in for the ARMv8 CRC32C intrinsics. Implemented bit-by-bit (reflected polynomial
// 0x82F63B78, no inversion) so it is independent of the table-driven code under test.
#pragma once
#include <cstdint>
inline std::uint32_t __crc32cb(std::uint32_t crc, std::uint8_t v) {
  crc ^= v;
  for (int k = 0; k < 8; ++k) crc = (crc & 1) ? (crc >> 1) ^ 0x82F63B78u : crc >> 1;
  return crc;
}
inline std::uint32_t __crc32cd(std::uint32_t crc, std::uint64_t v) {
  for (int i = 0; i < 8; ++i) crc = __crc32cb(crc, static_cast<std::uint8_t>(v >> (8 * i)));
  return crc;
}
