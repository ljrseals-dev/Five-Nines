#include "ntk/simd.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

namespace {
int g_fail = 0;
void fail(const char* what) {
  std::fprintf(stderr, "FAIL: %s\n", what);
  ++g_fail;
}
#define CHECK(cond, msg) do { if (!(cond)) fail(msg); } while (0)
}  // namespace

int main() {
  const char* isa = ntk::simd::active_isa();
  std::printf("active: %s\n", isa);
  CHECK(isa && *isa,                        "active_isa non-empty");
  CHECK(std::strstr(isa, "memeq=")  != nullptr, "memeq tag present");
  CHECK(std::strstr(isa, "crc32c=") != nullptr, "crc32c tag present");

  // --- Known CRC-32C check value (RFC 3720 / CRC RevEng catalogue) --------
  {
    const char s[] = "123456789";
    const std::uint32_t expect = 0xE3069283u;
    CHECK(ntk::simd::ref::crc32c(s, 9) == expect, "ref crc check vector");
    CHECK(ntk::simd::crc32c    (s, 9) == expect, "dispatch crc check vector");
  }
  CHECK(ntk::simd::ref::crc32c("", 0) == 0, "ref crc empty");
  CHECK(ntk::simd::crc32c    ("", 0) == 0, "dispatch crc empty");
  CHECK(ntk::simd::ref::crc32c(nullptr, 0, 0x12345678u) == 0x12345678u,
        "ref crc seed passthrough");
  CHECK(ntk::simd::crc32c    (nullptr, 0, 0x12345678u) == 0x12345678u,
        "dispatch crc seed passthrough");

  // --- Exhaustive cross-check on a spread of sizes ----------------------
  std::mt19937 rng(0xC0FFEEu);
  const std::size_t sizes[] = {
    0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33,
    63, 64, 65, 127, 128, 129, 255, 256, 257, 1023, 1024, 1025,
    4095, 4096, 4097, (1u << 16), (1u << 20),
  };

  for (std::size_t n : sizes) {
    std::vector<std::uint8_t> a(n), b(n);
    for (auto& x : a) x = static_cast<std::uint8_t>(rng());
    b = a;

    CHECK(ntk::simd::ref::memeq(a.data(), b.data(), n), "ref memeq equal");
    CHECK(ntk::simd::memeq    (a.data(), b.data(), n), "dispatch memeq equal");

    const std::uint32_t rc = ntk::simd::ref::crc32c(a.data(), n);
    const std::uint32_t dc = ntk::simd::crc32c    (a.data(), n);
    CHECK(rc == dc, "crc: dispatch == ref");

    if (n > 0) {
      const std::size_t i = rng() % n;
      b[i] ^= static_cast<std::uint8_t>(0x01u << (rng() & 7));
      CHECK(!ntk::simd::ref::memeq(a.data(), b.data(), n), "ref memeq differ");
      CHECK(!ntk::simd::memeq    (a.data(), b.data(), n), "dispatch memeq differ");
    }

    // Chained-CRC identity: crc(a||b) == crc(b, crc(a))
    if (n > 1) {
      const std::size_t h = n / 2;
      std::uint32_t chained = ntk::simd::crc32c(a.data(), h);
      chained = ntk::simd::crc32c(a.data() + h, n - h, chained);
      CHECK(chained == dc, "crc chaining");
    }
  }

  if (g_fail) {
    std::fprintf(stderr, "%d failure(s)\n", g_fail);
    return 1;
  }
  std::puts("all simd tests passed");
  return 0;
}
