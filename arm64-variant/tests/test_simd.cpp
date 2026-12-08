// ============================================================================
// FILE: tests/test_simd.cpp
// The oracle test: every fast path is compared with ntk::simd::ref.
//   NTK_REQUIRE_HW=1 ./tests/test_simd   -> fail unless NEON + ARMv8 CRC chosen
// ============================================================================
#include "ntk/simd.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

namespace {
int g_fail = 0;
void fail(const char* what) { std::fprintf(stderr, "FAIL: %s\n", what); ++g_fail; }
#define CHECK(cond, msg) do { if (!(cond)) fail(msg); } while (0)
}  // namespace

int main() {
  const char* isa = ntk::simd::active_isa();
  std::printf("active: %s\n", isa);
  CHECK(isa && std::strstr(isa, "memeq=")  != nullptr, "memeq tag present");
  CHECK(isa && std::strstr(isa, "crc32c=") != nullptr, "crc32c tag present");

  // Strict mode for CI on real arm64 hardware (or `qemu-aarch64 -cpu max`).
  if (const char* s = std::getenv("NTK_REQUIRE_HW"); s && *s && *s != '0') {
    CHECK(std::strstr(isa, "memeq=neon")   != nullptr, "require NEON memeq");
    CHECK(std::strstr(isa, "crc32c=armv8") != nullptr, "require ARMv8 CRC32C");
  }

  // --- published CRC-32C check value: "123456789" -> 0xE3069283 ---------
  {
    const char v[] = "123456789";
    CHECK(ntk::simd::ref::crc32c(v, 9) == 0xE3069283u, "ref check vector");
    CHECK(ntk::simd::crc32c    (v, 9) == 0xE3069283u, "hw  check vector");
  }
  CHECK(ntk::simd::ref::crc32c("", 0)           == 0, "ref empty");
  CHECK(ntk::simd::crc32c    ("", 0)           == 0, "hw  empty");
  CHECK(ntk::simd::ref::crc32c(nullptr, 0, 7u) == 7u, "ref seed pass-through");
  CHECK(ntk::simd::crc32c    (nullptr, 0, 7u) == 7u, "hw  seed pass-through");

  std::mt19937 rng(0xC0FFEEu);
  std::vector<std::uint8_t> a, b;

  // --- boundary-focused sizes (16B / 64B NEON tile edges, page edges) ----
  for (std::size_t n : {0u, 1u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 15u, 16u, 17u,
                        31u, 32u, 33u, 63u, 64u, 65u, 127u, 128u, 129u,
                        255u, 256u, 257u, 1023u, 1024u, 1025u,
                        4095u, 4096u, 4097u, 65536u, (1u << 20)}) {
    a.resize(n); b.resize(n);
    for (auto& x : a) x = static_cast<std::uint8_t>(rng());
    std::memcpy(b.data(), a.data(), n);

    CHECK(ntk::simd::ref::memeq(a.data(), b.data(), n), "ref memeq equal");
    CHECK(ntk::simd::memeq    (a.data(), b.data(), n), "hw  memeq equal");
    CHECK(ntk::simd::ref::crc32c(a.data(), n) == ntk::simd::crc32c(a.data(), n),
          "crc: dispatch == ref");

    if (n) {
      const std::size_t i = rng() % n;
      b[i] ^= static_cast<std::uint8_t>(1u << (rng() & 7));
      CHECK(!ntk::simd::ref::memeq(a.data(), b.data(), n), "ref memeq differ");
      CHECK(!ntk::simd::memeq    (a.data(), b.data(), n), "hw  memeq differ");
    }

    // Chained-CRC identity: crc(a||b) == crc(b, crc(a))
    if (n > 1) {
      const std::size_t h = n / 2;
      std::uint32_t c = ntk::simd::crc32c(a.data(), h);
      c = ntk::simd::crc32c(a.data() + h, n - h, c);
      CHECK(c == ntk::simd::crc32c(a.data(), n), "crc chaining");
    }
  }

  // --- every size 0..1024 with a single-bit flip ------------------------
  for (std::size_t n = 0; n <= 1024; ++n) {
    a.resize(n); b.resize(n);
    for (auto& x : a) x = static_cast<std::uint8_t>(rng());
    std::memcpy(b.data(), a.data(), n);
    CHECK(ntk::simd::memeq(a.data(), b.data(), n) ==
          ntk::simd::ref::memeq(a.data(), b.data(), n), "eq agrees with ref (sweep)");
    if (n) {
      const std::size_t i = rng() % n;
      b[i] ^= 0x01;
      CHECK(!ntk::simd::memeq(a.data(), b.data(), n), "neq detected (sweep)");
    }
  }

  if (g_fail) { std::fprintf(stderr, "%d failure(s)\n", g_fail); return 1; }
  std::puts("all simd tests passed");
  return 0;
}
