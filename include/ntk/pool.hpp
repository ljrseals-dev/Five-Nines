#pragma once
// Tagged, canary-guarded pool allocator with a delayed-free quarantine.
//  * header + trailer canaries catch overruns/underruns at free time (BAD_POOL_HEADER)
//  * tag must match at free (BAD_POOL_CALLER), double free is detected while quarantined
//  * freed memory is poisoned (0xDD) so use-after-free reads are conspicuous
//  * per-tag stats allow leak checks at shutdown
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace ntk {

constexpr std::uint32_t pool_tag(const char (&s)[5]) {
  return static_cast<std::uint32_t>(static_cast<unsigned char>(s[0])) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(s[1])) << 8) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(s[2])) << 16) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(s[3])) << 24);
}

void* pool_alloc(std::size_t bytes, std::uint32_t tag, bool zero = true);  // nullptr on failure; bugchecks above DISPATCH_LEVEL
void pool_free(void* p, std::uint32_t tag);  // nullptr is a no-op

struct PoolTagStats {
  std::uint64_t allocs = 0, frees = 0, bytes_live = 0;
};
PoolTagStats pool_stats(std::uint32_t tag);
std::uint64_t pool_live_bytes();  // all tags
std::vector<std::pair<std::uint32_t, PoolTagStats>> pool_leaks();  // tags with bytes_live != 0
void pool_flush_quarantine();

}  // namespace ntk
