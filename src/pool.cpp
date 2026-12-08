#include "ntk/pool.hpp"

#include <array>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

#include "ntk/irql.hpp"
#include "ntk/trace.hpp"

namespace ntk {
namespace {

constexpr std::uint32_t kLive = 0xA110CA7Eu, kFreed = 0xDEADF00Du;
constexpr std::uint64_t kCanaryKey = 0xC0FFEE5AFEC0DE11ull;
constexpr std::size_t kQuarantine = 256;

struct Hdr {
  std::uint32_t magic, tag;
  std::uint64_t size, pad, canary;  // canary last: the byte just below the user pointer is guarded
};
static_assert(sizeof(Hdr) == 32, "user pointer must stay 16-byte aligned");

std::uint64_t canary_for(const void* p) { return kCanaryKey ^ reinterpret_cast<std::uintptr_t>(p); }

std::mutex g_m;
std::map<std::uint32_t, PoolTagStats> g_stats;
std::array<void*, kQuarantine> g_q{};
std::size_t g_qpos = 0;

}  // namespace

void* pool_alloc(std::size_t n, std::uint32_t tag, bool zero) {
  irql_assert_le(Irql::Dispatch, "pool_alloc");
  if (n == 0 || n > (std::size_t{1} << 40)) return nullptr;
  auto* base = static_cast<std::uint8_t*>(std::malloc(sizeof(Hdr) + n + 8));
  if (!base) return nullptr;
  auto* h = reinterpret_cast<Hdr*>(base);
  h->magic = kLive;
  h->tag = tag;
  h->size = n;
  h->canary = canary_for(h);
  h->pad = 0;
  std::uint8_t* user = base + sizeof(Hdr);
  std::memset(user, zero ? 0 : 0xCD, n);
  const std::uint64_t tail = canary_for(h);
  std::memcpy(user + n, &tail, 8);
  std::lock_guard lk(g_m);
  auto& s = g_stats[tag];
  ++s.allocs;
  s.bytes_live += n;
  return user;
}

void pool_free(void* p, std::uint32_t tag) {
  if (!p) return;
  auto* h = reinterpret_cast<Hdr*>(static_cast<std::uint8_t*>(p) - sizeof(Hdr));
  if (h->magic == kFreed) bugcheck(BugCode::BadPoolCaller, reinterpret_cast<std::uintptr_t>(p), 1 /*double free*/, tag);
  if (h->magic != kLive) bugcheck(BugCode::BadPoolHeader, reinterpret_cast<std::uintptr_t>(p), 2 /*bad magic*/);
  if (h->tag != tag) bugcheck(BugCode::BadPoolCaller, reinterpret_cast<std::uintptr_t>(p), 3 /*tag mismatch*/, tag, h->tag);
  std::uint64_t tail;
  std::memcpy(&tail, static_cast<std::uint8_t*>(p) + h->size, 8);
  if (h->canary != canary_for(h) || tail != canary_for(h))
    bugcheck(BugCode::BadPoolHeader, reinterpret_cast<std::uintptr_t>(p), 4 /*canary*/, h->size);

  const std::uint64_t size = h->size;
  std::memset(p, 0xDD, size);
  h->magic = kFreed;
  void* evict = nullptr;
  {
    std::lock_guard lk(g_m);
    auto& s = g_stats[tag];
    ++s.frees;
    s.bytes_live -= size;
    evict = g_q[g_qpos];
    g_q[g_qpos] = h;
    g_qpos = (g_qpos + 1) % kQuarantine;
  }
  std::free(evict);
}

PoolTagStats pool_stats(std::uint32_t tag) {
  std::lock_guard lk(g_m);
  auto it = g_stats.find(tag);
  return it == g_stats.end() ? PoolTagStats{} : it->second;
}

std::uint64_t pool_live_bytes() {
  std::lock_guard lk(g_m);
  std::uint64_t t = 0;
  for (auto& [k, s] : g_stats) t += s.bytes_live;
  return t;
}

std::vector<std::pair<std::uint32_t, PoolTagStats>> pool_leaks() {
  std::lock_guard lk(g_m);
  std::vector<std::pair<std::uint32_t, PoolTagStats>> v;
  for (auto& [k, s] : g_stats)
    if (s.bytes_live) v.emplace_back(k, s);
  return v;
}

void pool_flush_quarantine() {
  std::lock_guard lk(g_m);
  for (auto& q : g_q) { std::free(q); q = nullptr; }
}

}  // namespace ntk
