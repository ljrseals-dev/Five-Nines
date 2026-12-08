#pragma once
// Flight-recorder tracing, telemetry counters and bugcheck (the kernel's "blue screen").
//  * Trace: fixed-size overwrite-oldest ring. Many writers, any reader. Each 64-byte record carries
//    a CRC-32C, so memory corruption of the recorder is detected, not silently trusted.
//  * Counters: named atomic telemetry counters.
//  * bugcheck(): fail-stop. Logs, dumps the recorder and counters, then calls the handler (tests
//    install one that throws).
#include <atomic>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ntk {

enum class Level : std::uint8_t { Debug, Info, Warn, Error, Fatal };
enum class Provider : std::uint16_t { Kernel = 1, Ob, Se, Ke, Io, Pool, Driver, User };

struct TraceRecord {
  std::uint64_t seq = 0, ts_ns = 0;
  std::uint32_t event_id = 0;
  Provider provider = Provider::Kernel;
  Level level = Level::Info;
  char text[32] = {};
};

class Trace {
 public:
  explicit Trace(std::size_t slots = 4096);  // rounded up to a power of two
  void emit(Provider p, Level l, std::uint32_t event_id, std::string_view text) noexcept;

  struct Snapshot {
    std::vector<TraceRecord> records;  // sorted by seq, only records whose CRC verified
    std::size_t corrupt = 0;           // slots whose CRC did not verify
    std::uint64_t total_emitted = 0;
  };
  Snapshot snapshot() const;
  void set_filter(std::uint64_t provider_mask, Level min_level) noexcept;
  std::size_t capacity() const noexcept { return mask_ + 1; }
  void debug_corrupt_slot(std::size_t i) noexcept;  // test hook

 private:
  struct alignas(64) Slot {
    std::atomic<std::uint64_t> stamp{0};  // even = stable, odd = being written
    std::atomic<std::uint64_t> w[8];
  };
  std::unique_ptr<Slot[]> slots_;
  std::size_t mask_;
  std::atomic<std::uint64_t> head_{0};
  std::atomic<std::uint64_t> provider_mask_{~0ull};
  std::atomic<std::uint8_t> min_level_{0};
};

Trace& trace() noexcept;  // process-wide recorder
inline void log(Provider p, Level l, std::uint32_t id, std::string_view text) noexcept { trace().emit(p, l, id, text); }
std::string format_record(const TraceRecord& r);

class Counter {
 public:
  void add(std::uint64_t n = 1) noexcept { v_.fetch_add(n, std::memory_order_relaxed); }
  std::uint64_t get() const noexcept { return v_.load(std::memory_order_relaxed); }
 private:
  std::atomic<std::uint64_t> v_{0};
};
Counter& counter(std::string_view name);  // reference is stable for the process lifetime
std::vector<std::pair<std::string, std::uint64_t>> counters_snapshot();

enum class BugCode : std::uint32_t {
  IrqlNotGreaterOrEqual = 0x09,
  IrqlNotLessOrEqual = 0x0A,
  ReferenceByPointer = 0x18,
  BadPoolHeader = 0x19,
  KmodeExceptionNotHandled = 0x1E,
  MultipleIrpCompleteRequests = 0x44,
  BadPoolCaller = 0xC2,
  ManuallyInitiatedCrash = 0xE2,
  DpcWatchdogViolation = 0x133,
  MutexNotOwner = 0x1001,  // 0x1000+ : Agentic-OS specific
};
struct BugCheckInfo {
  BugCode code;
  std::uint64_t p1, p2, p3, p4;
};
struct BugCheckException : std::exception {
  BugCheckInfo info;
  explicit BugCheckException(BugCheckInfo i) : info(i) {}
  const char* what() const noexcept override { return "bugcheck"; }
};
using BugCheckHandler = void (*)(const BugCheckInfo&);
BugCheckHandler set_bugcheck_handler(BugCheckHandler h) noexcept;  // returns previous
[[noreturn]] void bugcheck(BugCode code, std::uint64_t p1 = 0, std::uint64_t p2 = 0, std::uint64_t p3 = 0,
                           std::uint64_t p4 = 0);
const char* bugcode_name(BugCode c) noexcept;

}  // namespace ntk
