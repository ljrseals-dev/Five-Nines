#include "ntk/ke.hpp"

#include <algorithm>
#include <bit>

#include "ntk/hal.hpp"
#include "ntk/irql.hpp"

namespace ntk {
namespace {
thread_local Kernel* g_current = nullptr;

struct CurrentGuard {
  Kernel* prev;
  explicit CurrentGuard(Kernel* k) : prev(g_current) { g_current = k; }
  ~CurrentGuard() { g_current = prev; }
};

Kernel& cur() {
  if (!g_current) bugcheck(BugCode::KmodeExceptionNotHandled, 0, 0xC0DE /*await outside Kernel::run*/);
  return *g_current;
}
}  // namespace

Kernel* Kernel::current() noexcept { return g_current; }

// ---------------- dispatcher objects ----------------
void KEvent::set() {
  if (manual_reset) {
    signaled = true;
    while (!waiters.empty()) {
      KThread* t = waiters.front();
      waiters.pop_front();
      t->kernel->make_ready(t, Status::Success);
    }
  } else if (!waiters.empty()) {  // auto-reset: release exactly one waiter and stay non-signaled
    KThread* t = waiters.front();
    waiters.pop_front();
    t->kernel->make_ready(t, Status::Success);
  } else {
    signaled = true;
  }
}

bool KMutex::try_lock() {
  if (owner) return false;
  owner = cur().current_thread();
  return true;
}

void KMutex::unlock() {
  KThread* me = cur().current_thread();
  if (owner != me) bugcheck(BugCode::MutexNotOwner, reinterpret_cast<std::uintptr_t>(owner), reinterpret_cast<std::uintptr_t>(me));
  if (waiters.empty()) {
    owner = nullptr;
    return;
  }
  KThread* next = waiters.front();  // direct hand-off: no barging, FIFO fairness
  waiters.pop_front();
  owner = next;
  next->kernel->make_ready(next, Status::Success);
}

// ---------------- awaiters ----------------
void ke::YieldAwaiter::await_suspend(std::coroutine_handle<>) const { cur().yield_current(); }
void ke::SleepAwaiter::await_suspend(std::coroutine_handle<>) const { cur().block_sleep(ticks); }

bool ke::WaitAwaiter::await_ready() {
  if (!ev.signaled) return false;
  if (!ev.manual_reset) ev.signaled = false;
  consumed = true;
  return true;
}
void ke::WaitAwaiter::await_suspend(std::coroutine_handle<>) { cur().block_on(ev, timeout); }
Status ke::WaitAwaiter::await_resume() { return consumed ? Status::Success : cur().current_thread()->wait_status; }

bool ke::LockAwaiter::await_ready() { return m.try_lock(); }
void ke::LockAwaiter::await_suspend(std::coroutine_handle<>) { cur().block_on_mutex(m); }

// ---------------- kernel ----------------
Kernel::Kernel() {
  system_token_ = Token{kSidSystem, {kSidAdmins}, Elevation::Kernel};
  log(Provider::Kernel, Level::Info, 0x0001, "kernel created");
}

Kernel::~Kernel() = default;

KThread* Kernel::create_thread(std::string name, int priority, Task task, Token token) {
  auto t = std::make_unique<KThread>();
  t->kernel = this;
  t->name = std::move(name);
  t->base_priority = std::clamp(priority, 1, 31);
  t->task = std::move(task);
  t->token = std::move(token);
  KThread* raw = t.get();
  threads_.push_back(std::move(t));
  ++live_;
  enqueue(raw);
  counter("ke.threads.created").add();
  return raw;
}

void Kernel::enqueue(KThread* t) {
  const int eff = std::min(31, t->base_priority + t->boost);
  t->state = ThreadState::Ready;
  ready_[static_cast<std::size_t>(eff)].push_back(t);
  ready_mask_ |= 1u << eff;
}

KThread* Kernel::pick_next() {
  if (!ready_mask_) return nullptr;
  const int p = 31 - std::countl_zero(ready_mask_);
  auto& q = ready_[static_cast<std::size_t>(p)];
  KThread* t = q.front();
  q.pop_front();
  if (q.empty()) ready_mask_ &= ~(1u << p);
  return t;
}

void Kernel::make_ready(KThread* t, Status wait_result) {
  if (t->state != ThreadState::Waiting) return;  // already woken (e.g. by a racing timeout)
  t->wait_status = wait_result;
  t->waiting_on = nullptr;
  t->boost = 1;  // wake-up boost, lasts one dispatch
  enqueue(t);
}

void Kernel::block_on(KEvent& ev, std::uint64_t timeout) {
  irql_assert_le(Irql::Apc, "wait");  // blocking is illegal at DISPATCH_LEVEL and above
  KThread* t = running_;
  t->state = ThreadState::Waiting;
  t->waiting_on = &ev;
  ++t->wait_seq;
  ev.waiters.push_back(t);
  if (timeout != kForever) timers_.push({ticks_ + timeout, timer_order_++, t, t->wait_seq, false});
}

void Kernel::block_sleep(std::uint64_t n) {
  irql_assert_le(Irql::Apc, "sleep");
  KThread* t = running_;
  t->state = ThreadState::Waiting;
  t->waiting_on = nullptr;
  ++t->wait_seq;
  timers_.push({ticks_ + n, timer_order_++, t, t->wait_seq, true});
}

void Kernel::block_on_mutex(KMutex& m) {
  irql_assert_le(Irql::Apc, "mutex wait");
  KThread* t = running_;
  t->state = ThreadState::Waiting;
  t->waiting_on = nullptr;
  ++t->wait_seq;
  m.waiters.push_back(t);
}

void Kernel::yield_current() {
  KThread* t = running_;
  t->state = ThreadState::Ready;  // dispatch() re-queues it after the coroutine suspends
}

void Kernel::fire_due_timers() {
  while (!timers_.empty() && timers_.top().due <= ticks_) {
    TimerEntry e = timers_.top();
    timers_.pop();
    if (e.t->state != ThreadState::Waiting || e.t->wait_seq != e.seq) continue;  // stale
    if (e.t->waiting_on) {
      auto& w = e.t->waiting_on->waiters;
      w.erase(std::remove(w.begin(), w.end(), e.t), w.end());
    }
    make_ready(e.t, e.sleep ? Status::Success : Status::Timeout);
    if (!e.sleep) counter("ke.wait.timeouts").add();
  }
}

void Kernel::dispatch(KThread* t) {
  t->state = ThreadState::Running;
  running_ = t;
  ++t->dispatches;
  const std::uint64_t start = hal::now_ns();
  t->task.handle().resume();
  const std::uint64_t elapsed = hal::now_ns() - start;
  running_ = nullptr;
  counter("ke.dispatches").add();

  auto& promise = t->task.handle().promise();
  if (promise.error) {
    try {
      std::rethrow_exception(promise.error);
    } catch (const BugCheckException&) {
      throw;  // preserve the original bugcheck
    } catch (...) {
      bugcheck(BugCode::KmodeExceptionNotHandled, reinterpret_cast<std::uintptr_t>(t), 0xE0 /*C++ exception*/);
    }
  }
  if (watchdog_ns_ && elapsed > watchdog_ns_) bugcheck(BugCode::DpcWatchdogViolation, elapsed, watchdog_ns_);

  t->boost = 0;
  if (t->task.handle().done()) {
    t->state = ThreadState::Terminated;
    t->task.reset();
    --live_;
    counter("ke.threads.finished").add();
    t->done.set();
  } else if (t->state == ThreadState::Ready) {  // yielded
    enqueue(t);
  }
}

std::vector<std::string> Kernel::blocked_threads() const {
  std::vector<std::string> v;
  for (auto& t : threads_)
    if (t->state == ThreadState::Waiting) v.push_back(t->name);
  return v;
}

Kernel::RunResult Kernel::run(std::uint64_t max_ticks) {
  CurrentGuard guard(this);
  const std::uint64_t limit = max_ticks == kForever ? kForever : ticks_ + max_ticks;
  for (;;) {
    if (live_ == 0) return RunResult::AllDone;
    if (ticks_ >= limit) return RunResult::TickLimit;
    fire_due_timers();
    KThread* t = pick_next();
    if (!t) {
      if (!timers_.empty()) {  // idle: skip virtual time forward to the next timer
        ticks_ = std::max(ticks_, timers_.top().due);
        continue;
      }
      log(Provider::Ke, Level::Error, 0x0DEAD, "deadlock: no runnable thread");
      counter("ke.deadlocks").add();
      return RunResult::Deadlock;
    }
    dispatch(t);
    ++ticks_;
  }
}

// ---------------- object-manager-backed constructors ----------------
Result<KEvent*> ke_create_event(Kernel& k, std::string_view name, bool manual_reset, bool initial, SecurityDescriptor sd) {
  auto ev = ob_new<KEvent>(kEventType, std::move(sd), manual_reset, initial);
  if (!ev) return fail(ev.error());
  if (!name.empty()) {
    Status s = k.ns().insert(name, *ev);
    ob_deref(*ev);  // namespace now owns it (or the insert failed and this frees it)
    if (!nt_success(s)) return fail(s);
  }
  return *ev;
}

Result<KMutex*> ke_create_mutex(Kernel& k, std::string_view name, SecurityDescriptor sd) {
  auto m = ob_new<KMutex>(kMutexType, std::move(sd));
  if (!m) return fail(m.error());
  if (!name.empty()) {
    Status s = k.ns().insert(name, *m);
    ob_deref(*m);
    if (!nt_success(s)) return fail(s);
  }
  return *m;
}

}  // namespace ntk
