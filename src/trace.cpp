#include "ntk/trace.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>

#include "ntk/hal.hpp"
#include "ntk/simd.hpp"

namespace ntk {

static std::size_t round_pow2(std::size_t n) {
  std::size_t p = 16;
  while (p < n) p <<= 1;
  return p;
}

Trace::Trace(std::size_t slots) : slots_(new Slot[round_pow2(slots)]), mask_(round_pow2(slots) - 1) {}

void Trace::set_filter(std::uint64_t mask, Level min) noexcept {
  provider_mask_.store(mask, std::memory_order_relaxed);
  min_level_.store(static_cast<std::uint8_t>(min), std::memory_order_relaxed);
}

void Trace::emit(Provider p, Level l, std::uint32_t id, std::string_view text) noexcept {
  if (!((provider_mask_.load(std::memory_order_relaxed) >> static_cast<unsigned>(p)) & 1) ||
      static_cast<std::uint8_t>(l) < min_level_.load(std::memory_order_relaxed))
    return;
  const std::uint64_t seq = head_.fetch_add(1, std::memory_order_relaxed);
  std::uint64_t w[8] = {};
  w[0] = seq;
  w[1] = hal::now_ns();
  w[2] = static_cast<std::uint64_t>(id) | (static_cast<std::uint64_t>(p) << 32) | (static_cast<std::uint64_t>(l) << 48);
  char buf[32] = {};
  std::memcpy(buf, text.data(), std::min<std::size_t>(text.size(), 31));  // always NUL-terminated
  std::memcpy(&w[3], buf, 32);
  w[7] = simd::crc32c(w, 56);

  Slot& s = slots_[seq & mask_];
  std::uint64_t st;
  for (;;) {  // per-slot spin lock: only contended if writers lap the ring
    st = s.stamp.load(std::memory_order_relaxed);
    if (st & 1) { hal::cpu_relax(); continue; }
    if (s.stamp.compare_exchange_weak(st, st + 1, std::memory_order_acquire, std::memory_order_relaxed)) break;
  }
  for (int i = 0; i < 8; ++i) s.w[i].store(w[i], std::memory_order_relaxed);
  s.stamp.store(st + 2, std::memory_order_release);
}

Trace::Snapshot Trace::snapshot() const {
  Snapshot out;
  out.total_emitted = head_.load(std::memory_order_relaxed);
  for (std::size_t i = 0; i <= mask_; ++i) {
    const Slot& s = slots_[i];
    std::uint64_t s1 = s.stamp.load(std::memory_order_acquire);
    if (s1 == 0 || (s1 & 1)) continue;
    std::uint64_t w[8];
    // acquire loads keep the data reads ahead of the stamp re-check (no fence: TSan cannot model those)
    for (int k = 0; k < 8; ++k) w[k] = s.w[k].load(std::memory_order_acquire);
    if (s.stamp.load(std::memory_order_relaxed) != s1) continue;  // overwritten while reading
    if (simd::crc32c(w, 56) != static_cast<std::uint32_t>(w[7])) { ++out.corrupt; continue; }
    TraceRecord r;
    r.seq = w[0];
    r.ts_ns = w[1];
    r.event_id = static_cast<std::uint32_t>(w[2]);
    r.provider = static_cast<Provider>((w[2] >> 32) & 0xFFFF);
    r.level = static_cast<Level>((w[2] >> 48) & 0xFF);
    std::memcpy(r.text, &w[3], 32);
    r.text[31] = 0;
    out.records.push_back(r);
  }
  std::sort(out.records.begin(), out.records.end(), [](auto& a, auto& b) { return a.seq < b.seq; });
  return out;
}

void Trace::debug_corrupt_slot(std::size_t i) noexcept { slots_[i & mask_].w[3].fetch_xor(1, std::memory_order_relaxed); }

Trace& trace() noexcept {
  static Trace t(4096);
  return t;
}

static const char* level_name(Level l) {
  static const char* n[] = {"DBG", "INF", "WRN", "ERR", "FTL"};
  return n[static_cast<unsigned>(l) < 5 ? static_cast<unsigned>(l) : 0];
}
static const char* provider_name(Provider p) {
  switch (p) {
    case Provider::Kernel: return "Kernel";
    case Provider::Ob: return "Ob";
    case Provider::Se: return "Se";
    case Provider::Ke: return "Ke";
    case Provider::Io: return "Io";
    case Provider::Pool: return "Pool";
    case Provider::Driver: return "Driver";
    case Provider::User: return "User";
  }
  return "?";
}

std::string format_record(const TraceRecord& r) {
  char b[128];
  std::snprintf(b, sizeof b, "#%llu %s %-6s %08X %s", static_cast<unsigned long long>(r.seq), level_name(r.level),
                provider_name(r.provider), r.event_id, r.text);
  return b;
}

// ---- telemetry ----
namespace {
std::mutex g_cm;
std::map<std::string, std::unique_ptr<Counter>, std::less<>>& cmap() {
  static std::map<std::string, std::unique_ptr<Counter>, std::less<>> m;
  return m;
}
}  // namespace

Counter& counter(std::string_view name) {
  std::lock_guard lk(g_cm);
  auto& m = cmap();
  auto it = m.find(name);
  if (it == m.end()) it = m.emplace(std::string(name), std::make_unique<Counter>()).first;
  return *it->second;
}

std::vector<std::pair<std::string, std::uint64_t>> counters_snapshot() {
  std::lock_guard lk(g_cm);
  std::vector<std::pair<std::string, std::uint64_t>> v;
  for (auto& [k, c] : cmap()) v.emplace_back(k, c->get());
  return v;
}

// ---- bugcheck ----
const char* bugcode_name(BugCode c) noexcept {
  switch (c) {
    case BugCode::IrqlNotGreaterOrEqual: return "IRQL_NOT_GREATER_OR_EQUAL";
    case BugCode::IrqlNotLessOrEqual: return "IRQL_NOT_LESS_OR_EQUAL";
    case BugCode::ReferenceByPointer: return "REFERENCE_BY_POINTER";
    case BugCode::BadPoolHeader: return "BAD_POOL_HEADER";
    case BugCode::KmodeExceptionNotHandled: return "KMODE_EXCEPTION_NOT_HANDLED";
    case BugCode::MultipleIrpCompleteRequests: return "MULTIPLE_IRP_COMPLETE_REQUESTS";
    case BugCode::BadPoolCaller: return "BAD_POOL_CALLER";
    case BugCode::ManuallyInitiatedCrash: return "MANUALLY_INITIATED_CRASH";
    case BugCode::DpcWatchdogViolation: return "DPC_WATCHDOG_VIOLATION";
    case BugCode::MutexNotOwner: return "MUTEX_NOT_OWNER";
  }
  return "UNKNOWN";
}

static void default_handler(const BugCheckInfo& i) {
  char b[200];
  std::snprintf(b, sizeof b, "\n*** STOP: 0x%08X (%s) (0x%llx, 0x%llx, 0x%llx, 0x%llx)\n", static_cast<unsigned>(i.code),
                bugcode_name(i.code), (unsigned long long)i.p1, (unsigned long long)i.p2, (unsigned long long)i.p3,
                (unsigned long long)i.p4);
  hal::debug_print(b);
  auto snap = trace().snapshot();
  std::size_t from = snap.records.size() > 24 ? snap.records.size() - 24 : 0;
  hal::debug_print("--- last trace records ---\n");
  for (std::size_t k = from; k < snap.records.size(); ++k) hal::debug_print(format_record(snap.records[k]) + "\n");
  hal::debug_print("--- counters ---\n");
  for (auto& [n, v] : counters_snapshot()) hal::debug_print(n + " = " + std::to_string(v) + "\n");
  hal::halt();
}

static std::atomic<BugCheckHandler> g_handler{default_handler};

BugCheckHandler set_bugcheck_handler(BugCheckHandler h) noexcept {
  return g_handler.exchange(h ? h : default_handler);
}

void bugcheck(BugCode code, std::uint64_t p1, std::uint64_t p2, std::uint64_t p3, std::uint64_t p4) {
  log(Provider::Kernel, Level::Fatal, static_cast<std::uint32_t>(code), bugcode_name(code));
  counter("kernel.bugchecks").add();
  g_handler.load()({code, p1, p2, p3, p4});
  hal::halt();  // a handler must not return
}

}  // namespace ntk
