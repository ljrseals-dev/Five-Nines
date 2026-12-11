// Self-contained test suite (no framework). Exit code = number of failed checks.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <random>
#include <thread>

#include "ntk/boot.hpp"
#include "ntk/hal.hpp"
#include "ntk/io.hpp"
#include "ntk/irql.hpp"
#include "ntk/ke.hpp"
#include "ntk/pool.hpp"
#include "ntk/sds_string.hpp"
#include "ntk/simd.hpp"

using namespace ntk;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

// Bugchecks throw so tests can assert on them.
static void throwing_handler(const BugCheckInfo& i) { throw BugCheckException(i); }
template <class F> static bool bugchecks(BugCode code, F&& f) {
  try { f(); } catch (const BugCheckException& e) { return e.info.code == code; }
  return false;
}
#define TEST(name) static void name(); struct name##_reg { name##_reg() { tests().push_back({#name, name}); } } name##_inst; static void name()
struct T { const char* n; void (*f)(); };
static std::vector<T>& tests() { static std::vector<T> v; return v; }

// ---------------------------------------------------------------- simd
TEST(simd_crc32c_known_vector) {
  CHECK(simd::crc32c("123456789", 9) == 0xE3069283u);
  CHECK(simd::ref::crc32c("123456789", 9) == 0xE3069283u);
  CHECK(simd::crc32c("", 0) == 0);
  const char* a = "1234"; const char* b = "56789";
  CHECK(simd::crc32c(b, 5, simd::crc32c(a, 4)) == 0xE3069283u);  // chaining
}
TEST(simd_matches_reference) {
  std::mt19937_64 rng(42);
  std::vector<std::uint8_t> buf(1024 + 64);
  for (auto& b : buf) b = static_cast<std::uint8_t>(rng());
  bool ok = true;
  for (std::size_t off = 0; off < 17 && ok; ++off)
    for (std::size_t n = 0; n < 300 && ok; ++n)
      ok = simd::crc32c(buf.data() + off, n, 0x1234) == simd::ref::crc32c(buf.data() + off, n, 0x1234);
  CHECK(ok);
}
TEST(simd_memeq_every_position) {
  std::vector<std::uint8_t> a(200), b(200);
  std::iota(a.begin(), a.end(), 1);
  bool ok = true;
  for (std::size_t off = 0; off < 5 && ok; ++off)
    for (std::size_t n = 0; n <= 130 && ok; ++n) {
      b = a;
      ok = simd::memeq(a.data() + off, b.data() + off, n);                 // equal
      for (std::size_t i = 0; i < n && ok; ++i) {                          // flip each byte in turn
        b[off + i] ^= 0x40;
        ok = !simd::memeq(a.data() + off, b.data() + off, n) && !simd::ref::memeq(a.data() + off, b.data() + off, n);
        b[off + i] ^= 0x40;
      }
    }
  CHECK(ok);
  CHECK(simd::memeq(nullptr, nullptr, 0));
}

// ---------------------------------------------------------------- irql
TEST(irql_rules) {
  CHECK(irql_current() == Irql::Passive);
  { IrqlGuard g(Irql::Dispatch); CHECK(irql_current() == Irql::Dispatch); }
  CHECK(irql_current() == Irql::Passive);
  CHECK(bugchecks(BugCode::IrqlNotLessOrEqual, [] { irql_lower(Irql::Dispatch); }));
  Irql old = irql_raise(Irql::Device);
  CHECK(bugchecks(BugCode::IrqlNotGreaterOrEqual, [] { irql_raise(Irql::Apc); }));
  CHECK(bugchecks(BugCode::IrqlNotLessOrEqual, [] { irql_assert_le(Irql::Dispatch, "t"); }));
  irql_lower(old);
  CHECK(irql_current() == Irql::Passive);
}

// ---------------------------------------------------------------- pool
TEST(pool_basics_and_stats) {
  const auto tag = pool_tag("Tst1");
  auto before = pool_stats(tag);
  void* p = pool_alloc(100, tag);
  CHECK(p && (reinterpret_cast<std::uintptr_t>(p) % 16) == 0);
  bool zero = true;
  for (int i = 0; i < 100; ++i) zero &= static_cast<std::uint8_t*>(p)[i] == 0;
  CHECK(zero);
  CHECK(pool_stats(tag).bytes_live == before.bytes_live + 100);
  pool_free(p, tag);
  CHECK(pool_stats(tag).bytes_live == before.bytes_live);
  CHECK(pool_stats(tag).frees == before.frees + 1);
  CHECK(pool_alloc(0, tag) == nullptr);
  pool_free(nullptr, tag);
}
TEST(sds_adapter_uses_ntk_pool_and_preserves_existing_strings) {
  const auto tag = pool_tag("SDS1");
  const auto before = pool_stats(tag);
  {
    SdsString empty;
    CHECK(empty.valid() && empty.empty());
    SdsString message("diagnostic");
    CHECK(message.valid());
    CHECK(message.size() == 10);
    CHECK(message.view() == "diagnostic");
    CHECK(message.append("-record"));
    CHECK(message.view() == "diagnostic-record");
    const std::string_view alias = message.view();
    CHECK(message.append(alias));
    CHECK(message.size() == 34);
    CHECK(message.view().substr(17) == "diagnostic-record");

    SdsString moved(std::move(message));
    CHECK(moved.valid());
    CHECK(moved.view() == "diagnostic-recorddiagnostic-record");
    CHECK(!message.valid());
    SdsString assigned("old");
    assigned = std::move(moved);
    CHECK(assigned.view() == "diagnostic-recorddiagnostic-record");
    CHECK(!moved.valid());

    const char binary[] = {'A', '\0', 'B'};
    SdsString bytes(std::string_view(binary, sizeof(binary)));
    CHECK(bytes.valid() && bytes.size() == 3);
    CHECK(bytes.view()[0] == 'A' && bytes.view()[1] == '\0' && bytes.view()[2] == 'B');

    char maximum[SdsString::max_size];
    std::memset(maximum, 'm', sizeof(maximum));
    SdsString bounded(std::string_view(maximum, sizeof(maximum)));
    CHECK(bounded.valid() && bounded.size() == SdsString::max_size);
    CHECK(!bounded.append("x"));
    CHECK(bounded.size() == SdsString::max_size);
    CHECK(bounded.view()[254] == 'm');

    char oversized[SdsString::max_size + 1];
    std::memset(oversized, 'o', sizeof(oversized));
    SdsString rejected(std::string_view(oversized, sizeof(oversized)));
    CHECK(!rejected.valid());
  }
  CHECK(pool_stats(tag).bytes_live == before.bytes_live);
}

TEST(sds_adapter_rejects_allocation_above_dispatch_irql) {
  SdsString message("safe");
  CHECK(bugchecks(BugCode::IrqlNotLessOrEqual, [&] {
    IrqlGuard guard(Irql::Device);
    (void)message.append("not-allowed");
  }));
  CHECK(message.view() == "safe");
}

TEST(pool_detects_overrun_underrun_double_free_and_wrong_tag) {
  const auto tag = pool_tag("Tst2");
  void* p = pool_alloc(64, tag);
  static_cast<std::uint8_t*>(p)[64] ^= 1;  // one byte past the end
  CHECK(bugchecks(BugCode::BadPoolHeader, [&] { pool_free(p, tag); }));
  static_cast<std::uint8_t*>(p)[64] ^= 1;  // repair, then free for real
  pool_free(p, tag);
  p = pool_alloc(64, tag);
  static_cast<std::uint8_t*>(p)[-1] ^= 1;  // underrun into the header
  CHECK(bugchecks(BugCode::BadPoolHeader, [&] { pool_free(p, tag); }));
  static_cast<std::uint8_t*>(p)[-1] ^= 1;
  pool_free(p, tag);
  p = pool_alloc(64, tag);
  CHECK(bugchecks(BugCode::BadPoolCaller, [&] { pool_free(p, pool_tag("Oops")); }));
  pool_free(p, tag);
  CHECK(bugchecks(BugCode::BadPoolCaller, [&] { pool_free(p, tag); }));  // double free (quarantined)
}
TEST(pool_poisons_freed_memory_in_quarantine) {
  const auto tag = pool_tag("Tst3");
  auto* p = static_cast<std::uint8_t*>(pool_alloc(32, tag));
  pool_free(p, tag);
  CHECK(p[0] == 0xDD && p[31] == 0xDD);  // still mapped: held in quarantine
}
TEST(pool_blocks_at_high_irql) {
  IrqlGuard g(Irql::Device);
  CHECK(bugchecks(BugCode::IrqlNotLessOrEqual, [] { pool_alloc(8, pool_tag("Tst4")); }));
}

// ---------------------------------------------------------------- trace / telemetry / bugcheck
TEST(trace_order_and_wrap) {
  Trace t(16);
  for (int i = 0; i < 40; ++i) t.emit(Provider::User, Level::Info, i, "x");
  auto s = t.snapshot();
  CHECK(s.total_emitted == 40 && s.records.size() == 16 && s.corrupt == 0);
  CHECK(s.records.front().seq == 24 && s.records.back().seq == 39);  // only the newest 16 survive
  CHECK(std::is_sorted(s.records.begin(), s.records.end(), [](auto& a, auto& b) { return a.seq < b.seq; }));
}
TEST(trace_filter_and_truncation) {
  Trace t(16);
  t.set_filter(1ull << static_cast<unsigned>(Provider::Io), Level::Warn);
  t.emit(Provider::Ke, Level::Fatal, 1, "wrong provider");
  t.emit(Provider::Io, Level::Info, 2, "too quiet");
  t.emit(Provider::Io, Level::Error, 3, "012345678901234567890123456789012345678901234567890");
  auto s = t.snapshot();
  CHECK(s.records.size() == 1 && std::strlen(s.records[0].text) == 31);
}
TEST(trace_detects_corruption) {
  Trace t(16);
  for (int i = 0; i < 5; ++i) t.emit(Provider::User, Level::Info, i, "rec");
  t.debug_corrupt_slot(2);
  auto s = t.snapshot();
  CHECK(s.corrupt == 1 && s.records.size() == 4);
}
TEST(trace_concurrent_writers) {
  Trace t(1024);
  constexpr int kThreads = 6, kEach = 20000;
  std::vector<std::thread> th;
  for (int k = 0; k < kThreads; ++k)
    th.emplace_back([&t, k] { for (int i = 0; i < kEach; ++i) t.emit(Provider::User, Level::Info, k, "w"); });
  std::thread reader([&t] { for (int i = 0; i < 200; ++i) { auto s = t.snapshot(); if (s.corrupt) std::abort(); } });
  for (auto& x : th) x.join();
  reader.join();
  auto s = t.snapshot();
  CHECK(s.total_emitted == std::uint64_t{kThreads} * kEach);
  CHECK(s.corrupt == 0 && s.records.size() == 1024);
  bool uniq = true;
  for (std::size_t i = 1; i < s.records.size(); ++i) uniq &= s.records[i].seq != s.records[i - 1].seq;
  CHECK(uniq);
}
TEST(telemetry_counters) {
  Counter& c = counter("test.counter");
  auto base = c.get();
  c.add(5);
  CHECK(&counter("test.counter") == &c && c.get() == base + 5);
  auto snap = counters_snapshot();
  CHECK(std::any_of(snap.begin(), snap.end(), [](auto& p) { return p.first == "test.counter"; }));
}
TEST(bugcheck_reports_code_and_params) {
  try { bugcheck(BugCode::ManuallyInitiatedCrash, 1, 2, 3, 4); CHECK(false); }
  catch (const BugCheckException& e) {
    CHECK(e.info.code == BugCode::ManuallyInitiatedCrash && e.info.p1 == 1 && e.info.p4 == 4);
  }
}

// ---------------------------------------------------------------- security
TEST(se_acl_semantics) {
  Token alice{Sid{100}, {kSidEveryone}, Elevation::Standard};
  SecurityDescriptor sd;
  sd.dacl = {{true, kSidEveryone, access::Read}, {true, Sid{100}, access::Write}};
  CHECK(se_access_check(sd, alice, access::Read).value() == access::Read);
  CHECK(se_access_check(sd, alice, access::Read | access::Write).value() == (access::Read | access::Write));
  CHECK(se_access_check(sd, alice, access::Delete).error() == Status::AccessDenied);
  CHECK(se_access_check(sd, alice, access::MaximumAllowed).value() == (access::Read | access::Write));
  CHECK(se_access_check(sd, alice, 0).error() == Status::InvalidParameter);
  CHECK(se_access_check(sd, alice, 0x80000000u).error() == Status::InvalidParameter);

  sd.dacl = {{false, Sid{100}, access::Write}, {true, kSidEveryone, access::Read | access::Write}};  // deny first wins
  CHECK(se_access_check(sd, alice, access::Write).error() == Status::AccessDenied);
  CHECK(se_access_check(sd, alice, access::Read).value() == access::Read);
  CHECK(se_access_check(sd, alice, access::MaximumAllowed).value() == access::Read);

  sd.dacl = {{true, kSidEveryone, access::Write}, {false, Sid{100}, access::Write}};  // allow first: already granted
  CHECK(se_access_check(sd, alice, access::Write).has_value());

  sd.dacl.clear();  // empty DACL: nobody
  CHECK(se_access_check(sd, alice, access::Read).error() == Status::AccessDenied);
  sd.null_dacl = true;  // null DACL: everybody
  CHECK(se_access_check(sd, alice, access::All).has_value());
  sd.min_elevation = Elevation::Elevated;  // integrity floor beats a null DACL
  CHECK(se_access_check(sd, alice, access::Read).error() == Status::AccessDenied);
}
TEST(se_elevation_gate_fails_closed) {
  Token t{Sid{7}, {}, Elevation::Standard};
  se_set_approver({});
  CHECK(se_elevate(t, Elevation::Elevated, "no approver") == Status::AccessDenied && t.elevation == Elevation::Standard);
  se_set_approver([](const Token&, Elevation, std::string_view) { return false; });
  CHECK(se_elevate(t, Elevation::Elevated, "rejected") == Status::AccessDenied);
  int calls = 0;
  se_set_approver([&](const Token&, Elevation, std::string_view) { ++calls; return true; });
  CHECK(se_elevate(t, Elevation::Kernel, "never") == Status::AccessDenied && calls == 0);  // kernel is not grantable
  CHECK(se_elevate(t, Elevation::Elevated, "approved") == Status::Success && t.elevation == Elevation::Elevated && calls == 1);
  CHECK(se_elevate(t, Elevation::Elevated, "again") == Status::Success && calls == 1);  // already there
  CHECK(se_require(t, Elevation::Elevated) == Status::Success && se_require(t, Elevation::Kernel) == Status::AccessDenied);
  se_set_approver({});
}

// ---------------------------------------------------------------- object manager
struct Probe { int* destroyed; explicit Probe(int* d) : destroyed(d) {} ~Probe() { ++*destroyed; } };
static constexpr ObjectType kProbeType = object_type<Probe>("Probe", pool_tag("Prob"));
static constexpr ObjectType kOtherType = object_type<Probe>("Other", pool_tag("Othr"));

TEST(ob_refcounts_and_destroy_once) {
  int destroyed = 0;
  auto p = ob_new<Probe>(kProbeType, sd_allow_all(), &destroyed);
  CHECK(p.has_value());
  ob_ref(*p);
  ob_deref(*p);
  CHECK(destroyed == 0);
  ob_deref(*p);
  CHECK(destroyed == 1);
}
TEST(ob_namespace_rules) {
  ObNamespace ns;
  int destroyed = 0;
  auto p = ob_new<Probe>(kProbeType, sd_allow_all(), &destroyed);
  CHECK(ns.insert("\\Test\\Obj", *p) == Status::Success);
  CHECK(ns.insert("\\TEST\\OBJ", *p) == Status::ObjectNameCollision);  // case-insensitive
  CHECK(ns.insert("Test", *p) == Status::InvalidParameter);
  CHECK(ns.insert("\\a\\\\b", *p) == Status::InvalidParameter);
  CHECK(ns.insert("\\a\\", *p) == Status::InvalidParameter);
  void* found = ns.lookup("\\test\\obj");
  CHECK(found == *p);
  ob_deref(found);
  ob_deref(*p);  // creator ref; namespace still owns it
  CHECK(destroyed == 0 && ns.lookup("\\nope") == nullptr);
  CHECK(ns.remove("\\Test\\Obj") == Status::Success && destroyed == 1);
  CHECK(ns.remove("\\Test\\Obj") == Status::ObjectNameNotFound);
}
TEST(ob_handles_generation_and_access) {
  HandleTable ht;
  int destroyed = 0;
  auto p = ob_new<Probe>(kProbeType, sd_allow_all(), &destroyed);
  auto h1 = ht.create(*p, access::Read);
  CHECK(h1.has_value() && (*h1 & 3) == 0 && ht.count() == 1);
  CHECK(ht.reference(*h1, access::Read, &kProbeType).has_value());
  ob_deref(*p);  // the reference() call above
  CHECK(ht.reference(*h1, access::Write).error() == Status::AccessDenied);
  CHECK(ht.reference(*h1, access::Read, &kOtherType).error() == Status::ObjectTypeMismatch);
  CHECK(ht.close(*h1) == Status::Success && ht.count() == 0);
  CHECK(ht.reference(*h1, access::Read).error() == Status::InvalidHandle);  // stale
  CHECK(ht.close(*h1) == Status::InvalidHandle);
  auto h2 = ht.create(*p, access::Read);  // slot reused, generation differs
  CHECK(h2.has_value() && *h2 != *h1 && ht.reference(*h1, access::Read).error() == Status::InvalidHandle);
  CHECK(ht.reference(0, access::Read).error() == Status::InvalidHandle);
  CHECK(ht.reference(*h2 | 1, access::Read).error() == Status::InvalidHandle);
  CHECK(ht.reference(0x7FFFFFFF00000ull, access::Read).error() == Status::InvalidHandle);
  ob_deref(*p);  // creator ref; handle table still holds one
  CHECK(destroyed == 0);
}
TEST(ob_handle_table_destructor_releases_objects) {
  int destroyed = 0;
  {
    HandleTable ht;
    auto p = ob_new<Probe>(kProbeType, sd_allow_all(), &destroyed);
    (void)ht.create(*p, access::Read);
    ob_deref(*p);
    CHECK(destroyed == 0);
  }
  CHECK(destroyed == 1);
}
TEST(ob_open_by_name_checks_access) {
  ObNamespace ns; HandleTable ht; int destroyed = 0;
  SecurityDescriptor sd; sd.dacl = {{true, Sid{50}, access::Read}};
  auto p = ob_new<Probe>(kProbeType, sd, &destroyed);
  CHECK(ns.insert("\\Secret", *p) == Status::Success);
  ob_deref(*p);
  Token owner{Sid{50}, {}, Elevation::Standard}, other{Sid{51}, {}, Elevation::Standard};
  CHECK(ob_open_by_name(ns, ht, other, "\\Secret", access::Read).error() == Status::AccessDenied);
  CHECK(ob_open_by_name(ns, ht, owner, "\\Secret", access::Write).error() == Status::AccessDenied);
  CHECK(ob_open_by_name(ns, ht, owner, "\\Missing", access::Read).error() == Status::ObjectNameNotFound);
  CHECK(ob_open_by_name(ns, ht, owner, "\\Secret", access::Read, &kOtherType).error() == Status::ObjectTypeMismatch);
  auto h = ob_open_by_name(ns, ht, owner, "\\Secret", access::Read, &kProbeType);
  CHECK(h.has_value() && ht.reference(*h, access::Write).error() == Status::AccessDenied);
}
TEST(ob_over_dereference_bugchecks) {
  int destroyed = 0;
  auto p = ob_new<Probe>(kProbeType, sd_allow_all(), &destroyed);
  ob_ref(*p);
  ob_deref(*p);
  void* raw = *p;
  ob_deref(raw);
  CHECK(destroyed == 1);
  // The freed block is poisoned and quarantined, so a stale dereference is caught, not silently accepted.
  CHECK(bugchecks(BugCode::ReferenceByPointer, [&] { ob_deref(raw); }));
}

// ---------------------------------------------------------------- scheduler
static Task prio_thread(std::vector<int>* log, int id, int rounds) {
  for (int i = 0; i < rounds; ++i) { log->push_back(id); co_await ke::yield(); }
}
TEST(ke_priority_and_round_robin) {
  Kernel k; std::vector<int> order;
  k.create_thread("lo", 5, prio_thread(&order, 1, 2));
  k.create_thread("hi", 20, prio_thread(&order, 2, 2));
  k.create_thread("hi2", 20, prio_thread(&order, 3, 2));
  CHECK(k.run() == Kernel::RunResult::AllDone);
  CHECK((order == std::vector<int>{2, 3, 2, 3, 1, 1}));  // high priority first, same priority alternates
  CHECK(k.live_threads() == 0);
}
static Task sleeper(Kernel* k, std::vector<std::uint64_t>* at, std::uint64_t n) { co_await ke::sleep(n); at->push_back(k->ticks()); }
TEST(ke_sleep_skips_idle_time) {
  Kernel k; std::vector<std::uint64_t> at;
  k.create_thread("a", 10, sleeper(&k, &at, 100));
  k.create_thread("b", 10, sleeper(&k, &at, 1000));
  CHECK(k.run() == Kernel::RunResult::AllDone);
  CHECK(at.size() == 2 && at[0] >= 100 && at[0] < 110 && at[1] >= 1000 && at[1] < 1010);
}
static Task waiter(KEvent* e, Status* out, std::uint64_t timeout, int* done) { *out = co_await ke::wait(*e, timeout); ++*done; }
static Task setter(KEvent* e, std::uint64_t after) { co_await ke::sleep(after); e->set(); }
TEST(ke_events_manual_auto_timeout) {
  {  // manual-reset: releases everyone and stays signaled
    Kernel k; KEvent e(true, false); Status s1{}, s2{}, s3{}; int done = 0;
    k.create_thread("w1", 10, waiter(&e, &s1, kForever, &done));
    k.create_thread("w2", 10, waiter(&e, &s2, kForever, &done));
    k.create_thread("s", 10, setter(&e, 5));
    CHECK(k.run() == Kernel::RunResult::AllDone && done == 2 && s1 == Status::Success && s2 == Status::Success && e.signaled);
    k.create_thread("late", 10, waiter(&e, &s3, 1, &done));  // already signaled: no blocking
    CHECK(k.run() == Kernel::RunResult::AllDone && s3 == Status::Success);
  }
  {  // auto-reset: one waiter per set(); the other times out
    Kernel k; KEvent e(false, false); Status s1{}, s2{}; int done = 0;
    k.create_thread("w1", 10, waiter(&e, &s1, 50, &done));
    k.create_thread("w2", 10, waiter(&e, &s2, 50, &done));
    k.create_thread("s", 10, setter(&e, 5));
    CHECK(k.run() == Kernel::RunResult::AllDone && done == 2);
    CHECK((s1 == Status::Success) != (s2 == Status::Success));
    CHECK((s1 == Status::Timeout) != (s2 == Status::Timeout));
    CHECK(!e.signaled && e.waiters.empty());
  }
  {  // plain timeout
    Kernel k; KEvent e(true, false); Status s{}; int done = 0;
    k.create_thread("w", 10, waiter(&e, &s, 30, &done));
    CHECK(k.run() == Kernel::RunResult::AllDone && s == Status::Timeout && e.waiters.empty());
  }
}
static Task locker(KMutex* m, int* shared, int* max_inside, int* inside) {
  for (int i = 0; i < 5; ++i) {
    co_await ke::lock(*m);
    ++*inside; *max_inside = std::max(*max_inside, *inside);
    ++*shared;
    co_await ke::yield();  // hold the lock across a context switch
    --*inside;
    m->unlock();
    co_await ke::yield();
  }
}
TEST(ke_mutex_mutual_exclusion) {
  Kernel k; KMutex m; int shared = 0, maxin = 0, in = 0;
  for (int i = 0; i < 4; ++i) k.create_thread("t", 10, locker(&m, &shared, &maxin, &in));
  CHECK(k.run() == Kernel::RunResult::AllDone && shared == 20 && maxin == 1 && m.owner == nullptr);
}
static Task bad_unlock(KMutex* m) { m->unlock(); co_return; }
TEST(ke_mutex_unlock_by_non_owner_bugchecks) {
  Kernel k; KMutex m;
  k.create_thread("bad", 10, bad_unlock(&m));
  CHECK(bugchecks(BugCode::MutexNotOwner, [&] { k.run(); }));
}
static Task dl(KMutex* mine, KMutex* theirs) { co_await ke::lock(*mine); co_await ke::yield(); co_await ke::lock(*theirs); }
TEST(ke_deadlock_is_detected) {
  Kernel k; KMutex a, b;
  k.create_thread("A", 10, dl(&a, &b));
  k.create_thread("B", 10, dl(&b, &a));
  CHECK(k.run() == Kernel::RunResult::Deadlock);
  CHECK(k.blocked_threads().size() == 2 && k.live_threads() == 2);
}
static Task spinner(std::uint64_t ns) { auto t0 = hal::now_ns(); while (hal::now_ns() - t0 < ns) {} co_return; }
TEST(ke_watchdog_catches_runaway_thread) {
  Kernel k; k.set_watchdog_ns(1'000'000);
  k.create_thread("spin", 10, spinner(5'000'000));
  CHECK(bugchecks(BugCode::DpcWatchdogViolation, [&] { k.run(); }));
}
static Task thrower() { co_await ke::yield(); throw std::runtime_error("boom"); }
TEST(ke_unhandled_exception_bugchecks) {
  Kernel k;
  k.create_thread("x", 10, thrower());
  CHECK(bugchecks(BugCode::KmodeExceptionNotHandled, [&] { k.run(); }));
}
static Task joiner(KThread* target, bool* ok) { *ok = (co_await ke::wait(target->done)) == Status::Success; }
static Task short_job() { co_await ke::sleep(7); }
TEST(ke_join_and_tick_limit) {
  Kernel k; bool ok = false;
  KThread* j = k.create_thread("job", 10, short_job());
  k.create_thread("join", 10, joiner(j, &ok));
  CHECK(k.run() == Kernel::RunResult::AllDone && ok);
  Kernel k2; std::vector<std::uint64_t> sink;
  k2.create_thread("s", 10, sleeper(&k2, &sink, 1000000));
  CHECK(k2.run(10) == Kernel::RunResult::TickLimit);
}
static Task blocker_at_dispatch(bool* reached) { IrqlGuard g(Irql::Dispatch); *reached = true; co_await ke::sleep(1); }
TEST(ke_blocking_at_dispatch_level_bugchecks) {
  Kernel k; bool reached = false;
  k.create_thread("bad", 10, blocker_at_dispatch(&reached));
  CHECK(bugchecks(BugCode::IrqlNotLessOrEqual, [&] { k.run(); }));
  CHECK(reached);
  irql_lower(Irql::Passive);  // the bugcheck unwound past the guard's lower
}
TEST(ke_object_backed_events_via_handles) {
  Kernel k;
  auto ev = ke_create_event(k, "\\Events\\Go", true, false);
  CHECK(ev.has_value());
  auto dup = ke_create_event(k, "\\events\\go", true, false);
  CHECK(!dup.has_value() && dup.error() == Status::ObjectNameCollision);
  auto h = ob_open_by_name(k.ns(), k.handles(), k.system_token(), "\\Events\\Go", access::Synchronize, &kEventType);
  CHECK(h.has_value());
  auto e2 = ob_reference_by_handle<KEvent>(k.handles(), *h, access::Synchronize, kEventType);
  CHECK(e2.has_value() && *e2 == *ev);
  ob_deref(*e2);
  std::vector<int> order; Status s{}; int done = 0;
  k.create_thread("w", 10, waiter(*ev, &s, kForever, &done));
  k.create_thread("s", 10, setter(*ev, 3));
  CHECK(k.run() == Kernel::RunResult::AllDone && done == 1);
}

// ---------------------------------------------------------------- io
struct Rig {
  Kernel k;
  DeviceObject *ram = nullptr, *null = nullptr, *log = nullptr, *filt = nullptr;
  Rig() {
    CHECK(boot_standard_devices(k) == Status::Success);
    ram = static_cast<DeviceObject*>(k.ns().lookup("\\Device\\Ram0")); ob_deref(ram);
    null = static_cast<DeviceObject*>(k.ns().lookup("\\Device\\Null")); ob_deref(null);
    log = static_cast<DeviceObject*>(k.ns().lookup("\\Device\\Log")); ob_deref(log);
    filt = static_cast<DeviceObject*>(k.ns().lookup("\\Device\\Ram0.Integrity")); ob_deref(filt);
  }
};

TEST(io_null_device) {
  Rig r; char b[8] = "abc";
  Irp w = Irp::write(b, 3, 0); CHECK(io_issue(r.null, w) == Status::Success && w.status == Status::Success && w.information == 3 && w.completed);
  Irp rd = Irp::read(b, 8, 0); io_issue(r.null, rd); CHECK(rd.information == 0 && rd.status == Status::Success);
  Irp bad = Irp::control(0x999, nullptr, 0); io_issue(r.null, bad); CHECK(bad.status == Status::InvalidDeviceRequest);
}
TEST(io_ramdisk_through_integrity_filter) {
  Rig r;
  std::vector<std::uint8_t> out(2048), in(2048);
  std::iota(in.begin(), in.end(), 0);
  Irp w = Irp::write(in.data(), in.size(), 512);  // opening \Device\Ram0 routes through the filter on top
  io_issue(r.ram, w);
  CHECK(w.status == Status::Success && w.information == 2048);
  Irp rd = Irp::read(out.data(), out.size(), 512);
  io_issue(r.ram, rd);
  CHECK(rd.status == Status::Success && out == in);
  CHECK(std::memcmp(ramdisk_backing_store(r.ram) + 512, in.data(), 2048) == 0);

  Irp unaligned = Irp::read(out.data(), 100, 3);
  io_issue(r.ram, unaligned); CHECK(unaligned.status == Status::InvalidParameter);
  Irp oob = Irp::read(out.data(), 512, (1 << 20));
  io_issue(r.ram, oob); CHECK(oob.status == Status::InvalidParameter);
  Irp huge = Irp::read(out.data(), 512, ~0ull - 100);  // offset+length overflow must not wrap
  io_issue(r.ram, huge); CHECK(huge.status == Status::InvalidParameter);
}
TEST(io_integrity_filter_detects_silent_corruption) {
  Rig r;
  std::vector<std::uint8_t> data(1024, 0x5A), out(1024);
  Irp w = Irp::write(data.data(), 1024, 0); io_issue(r.ram, w);
  ramdisk_backing_store(r.ram)[700] ^= 0x01;  // bit rot below the filter
  auto before = counter("io.integrity.errors").get();
  Irp rd = Irp::read(out.data(), 1024, 0); io_issue(r.ram, rd);
  CHECK(rd.status == Status::DataError && counter("io.integrity.errors").get() == before + 1);
  Irp clean = Irp::read(out.data(), 512, 0); io_issue(r.ram, clean);  // the undamaged sector still reads fine
  CHECK(clean.status == Status::Success);
  Irp raw = Irp::read(out.data(), 1024, 0); io_call_driver(r.ram, &raw);  // bypassing the filter returns the bad data
  CHECK(raw.status == Status::Success && out[700 - 0] != 0x5A);
}
TEST(io_ioctl_crc_uses_simd_and_matches) {
  Rig r;
  std::vector<std::uint8_t> data(4096); std::mt19937 g(7); for (auto& b : data) b = static_cast<std::uint8_t>(g());
  Irp w = Irp::write(data.data(), data.size(), 0); io_issue(r.ram, w);
  RamCrcRequest q{1024, 2048, 0, 0};
  Irp c = Irp::control(IOCTL_RAM_CRC32C, &q, sizeof q); io_issue(r.ram, c);
  CHECK(c.status == Status::Success && q.crc == simd::ref::crc32c(data.data() + 1024, 2048));
  std::uint64_t size = 0;
  Irp s = Irp::control(IOCTL_RAM_GET_SIZE, &size, sizeof size); io_issue(r.ram, s);
  CHECK(s.status == Status::Success && size == (1u << 20));
  Irp tiny = Irp::control(IOCTL_RAM_GET_SIZE, &size, 2); io_issue(r.ram, tiny); CHECK(tiny.status == Status::BufferTooSmall);
  RamCrcRequest bad{1u << 20, 1, 0, 0};
  Irp b = Irp::control(IOCTL_RAM_CRC32C, &bad, sizeof bad); io_issue(r.ram, b); CHECK(b.status == Status::InvalidParameter);
}
TEST(io_handle_rights_are_enforced) {
  Rig r;
  Token user{Sid{1000}, {kSidEveryone}, Elevation::Standard};
  auto h = ob_open_by_name(r.k.ns(), r.k.handles(), user, "\\Device\\Ram0", access::Read, &kDeviceType);
  CHECK(h.has_value());
  auto dev = io_device_from_handle(r.k.handles(), *h, access::Read);
  CHECK(dev.has_value() && *dev == r.ram);
  CHECK(io_device_from_handle(r.k.handles(), *h, access::Write).error() == Status::AccessDenied);
  Irp wipe = Irp::control(IOCTL_RAM_WIPE, nullptr, 0, access::Read);  // read-only handle cannot wipe
  io_issue(r.ram, wipe); CHECK(wipe.status == Status::AccessDenied);
  char b[16] = {};
  Irp wr = Irp::write(b, 16, 0, access::Read);
  io_call_driver(r.ram, &wr); CHECK(wr.status == Status::AccessDenied);
}
TEST(io_driver_loading_needs_elevation) {
  Kernel k;
  Token user{Sid{1000}, {}, Elevation::Standard};
  CHECK(load_null_driver(k, user).error() == Status::AccessDenied);
  CHECK(k.ns().size() == 0);
  Token elevated = user; elevated.elevation = Elevation::Elevated;
  CHECK(load_null_driver(k, elevated).has_value());
  CHECK(load_null_driver(k, elevated).error() == Status::ObjectNameCollision);
}
TEST(io_log_device_feeds_flight_recorder) {
  Rig r;
  trace().set_filter(~0ull, Level::Debug);  // main() quiets the recorder; this test needs Info records
  const char msg[] = "hello from user mode";
  Irp w = Irp::write(msg, sizeof msg - 1, 0); io_issue(r.log, w);
  char out[4096];
  Irp rd = Irp::read(out, sizeof out, 0); io_issue(r.log, rd);
  CHECK(rd.status == Status::Success && std::string(out, rd.information).find("hello from user mode") != std::string::npos);
  trace().set_filter(~0ull, Level::Warn);
}

// Completion routines: ordering, MoreProcessingRequired, and the no-blocking rule.
static std::vector<int> g_order;
static Status cr1(DeviceObject*, Irp*, void*) { g_order.push_back(1); return Status::Success; }
static Status cr2(DeviceObject*, Irp*, void*) { g_order.push_back(2); return Status::Success; }
static Status cr_hold(DeviceObject*, Irp*, void*) { g_order.push_back(9); return Status::MoreProcessingRequired; }
static Status cr_block(DeviceObject*, Irp*, void*) { irql_assert_le(Irql::Apc, "wait"); return Status::Success; }
TEST(io_completion_routines) {
  Rig r; char b[4];
  g_order.clear();
  Irp i = Irp::write(b, 4, 0);
  i.current = r.null; io_set_completion(&i, cr1, nullptr); io_set_completion(&i, cr2, nullptr);
  io_complete_request(&i, Status::Success, 4);
  CHECK((g_order == std::vector<int>{2, 1}) && i.completed);  // LIFO
  CHECK(bugchecks(BugCode::MultipleIrpCompleteRequests, [&] { io_complete_request(&i, Status::Success, 4); }));

  g_order.clear();
  Irp j = Irp::write(b, 4, 0); j.current = r.null;
  io_set_completion(&j, cr1, nullptr); io_set_completion(&j, cr_hold, nullptr);
  io_complete_request(&j, Status::Success, 4);
  CHECK(!j.completed && !j.done.signaled && (g_order == std::vector<int>{9}));  // chain paused
  io_complete_request(&j, Status::Success, 4);  // owner resumes completion later
  CHECK(j.completed && j.done.signaled && (g_order == std::vector<int>{9, 1}));

  Irp k = Irp::write(b, 4, 0); k.current = r.null; io_set_completion(&k, cr_block, nullptr);
  CHECK(bugchecks(BugCode::IrqlNotLessOrEqual, [&] { io_complete_request(&k, Status::Success, 4); }));
  irql_lower(Irql::Passive);
}

// Pending IRP completed later by another thread; the issuing thread waits on irp.done.
static Irp* g_slow_irp = nullptr;
static Status slow_dispatch(DeviceObject*, Irp* irp) { g_slow_irp = irp; return Status::Pending; }
static Task issuer(DeviceObject* dev, Status* out, std::size_t* info) {
  Irp irp = Irp::read(nullptr, 0, 0);
  Status s = io_issue(dev, irp);
  if (s == Status::Pending) co_await ke::wait(irp.done);
  *out = irp.status; *info = irp.information;
}
static Task completer(std::uint64_t after) {
  co_await ke::sleep(after);
  io_complete_request(g_slow_irp, Status::Success, 77);
}
TEST(io_pending_irp_completes_asynchronously) {
  Kernel k;
  DispatchTable t{}; t[static_cast<std::size_t>(Major::Read)] = slow_dispatch;
  auto drv = io_create_driver(k, k.system_token(), "\\Driver\\Slow", t);
  auto dev = io_create_device(k, k.system_token(), *drv, "\\Device\\Slow", sd_allow_all(), std::make_unique<DeviceExt>());
  CHECK(drv.has_value() && dev.has_value());
  Status s = Status::Unsuccessful; std::size_t info = 0;
  k.create_thread("issuer", 10, issuer(*dev, &s, &info));
  k.create_thread("completer", 10, completer(25));
  CHECK(k.run() == Kernel::RunResult::AllDone && s == Status::Success && info == 77);
}

// ---------------------------------------------------------------- end-to-end & leak check
static Task app(Kernel* k, DeviceObject* ram, bool* ok) {
  Token me{Sid{500}, {kSidEveryone}, Elevation::Standard};
  auto h = ob_open_by_name(k->ns(), k->handles(), me, "\\Device\\Ram0", access::Read | access::Write, &kDeviceType);
  if (!h) co_return;
  auto dev = io_device_from_handle(k->handles(), *h, access::Read | access::Write);
  std::vector<std::uint8_t> blk(512, 0xAB), back(512);
  Irp w = Irp::write(blk.data(), 512, 4096); io_issue(*dev, w);
  co_await ke::yield();
  Irp r = Irp::read(back.data(), 512, 4096); io_issue(*dev, r);
  *ok = w.status == Status::Success && r.status == Status::Success && back == blk && *dev == ram;
  k->handles().close(*h);
}
TEST(end_to_end_app_thread) {
  Rig r; bool ok = false;
  r.k.create_thread("app", 12, app(&r.k, r.ram, &ok));
  CHECK(r.k.run() == Kernel::RunResult::AllDone && ok && r.k.handles().count() == 0);
}
TEST(zz_no_pool_leaks_after_all_kernels_destroyed) {
  pool_flush_quarantine();
  // every Kernel/Rig above is gone: all object-manager and device memory must have been returned
  for (auto& [tag, st] : pool_leaks())
    std::printf("  leak: tag '%.4s' live=%llu allocs=%llu frees=%llu\n", reinterpret_cast<const char*>(&tag),
                (unsigned long long)st.bytes_live, (unsigned long long)st.allocs, (unsigned long long)st.frees);
  CHECK(pool_live_bytes() == 0);
  CHECK(counter("ob.objects.created").get() == counter("ob.objects.destroyed").get());
}

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  set_bugcheck_handler(throwing_handler);
  trace().set_filter(~0ull, Level::Warn);  // keep test output quiet; recorder still works
  std::printf("ntk tests | platform=%s | %s\n", hal::platform_name(), simd::active_isa());
  for (auto& t : tests()) {
    int before = g_fail;
    std::printf("[ RUN ] %s\n", t.n);
    t.f();
    std::printf("[ %s ] %s\n", g_fail == before ? " OK " : "FAIL", t.n);
  }
  std::printf("\n%d checks, %d failed\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
