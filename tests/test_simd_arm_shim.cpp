// Runs simd.cpp's AArch64 path (built with -DNTK_ARM_SHIM_TEST) against the scalar reference.
#include <cstdio>
#include <cstring>
#include <numeric>
#include <random>
#include <string>
#include <vector>

#include "ntk/simd.hpp"
using namespace ntk;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { ++fails; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main() {
  const std::string isa = simd::active_isa();
  std::printf("isa: %s\n", isa.c_str());
  CHECK(isa.find("neon") != std::string::npos);       // guards against silently testing the x86 path
  CHECK(isa.find("arm-crc32") != std::string::npos);

  CHECK(simd::crc32c("123456789", 9) == 0xE3069283u);
  CHECK(simd::crc32c("", 0) == 0);
  CHECK(simd::crc32c("56789", 5, simd::crc32c("1234", 4)) == 0xE3069283u);

  std::mt19937_64 rng(1);
  std::vector<std::uint8_t> buf(1100);
  for (auto& b : buf) b = static_cast<std::uint8_t>(rng());
  for (std::size_t off = 0; off < 17; ++off)
    for (std::size_t n = 0; n < 300; ++n)
      CHECK(simd::crc32c(buf.data() + off, n, 0xABCD) == simd::ref::crc32c(buf.data() + off, n, 0xABCD));

  std::vector<std::uint8_t> a(200), b;
  std::iota(a.begin(), a.end(), 1);
  for (std::size_t off = 0; off < 5; ++off)
    for (std::size_t n = 0; n <= 130; ++n) {
      b = a;
      CHECK(simd::memeq(a.data() + off, b.data() + off, n));
      for (std::size_t i = 0; i < n; ++i) {
        b[off + i] ^= 0x40;
        CHECK(!simd::memeq(a.data() + off, b.data() + off, n));
        b[off + i] ^= 0x40;
      }
    }
  std::printf(fails ? "FAILED (%d)\n" : "arm shim: all checks passed\n", fails);
  return fails ? 1 : 0;
}
