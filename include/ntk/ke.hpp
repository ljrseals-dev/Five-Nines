#pragma once
// Kernel executive core: deterministic priority scheduler, dispatcher objects (events, mutexes),
// timers. Kernel threads are C++20 coroutines, so the scheduler is portable and fully testable.
//
// Hosted-kernel limits (by design): scheduling is cooperative. A thread runs until it awaits.
// A watchdog bugchecks a thread that runs too long without yielding. There is no preemption and
// no priority inheritance yet.
#include <array>
#include <coroutine>
#include <cstdint>
#include <deque>
#include <exception>
#include <memory>
#include <queue>
#include <string>
#include <utility>
#include <vector>

#include "ntk/ob.hpp"
#include "ntk/se.hpp"
#include "ntk/status.hpp"
#include "ntk/trace.hpp"

namespace ntk {

class Kernel;
struct KThread;
inline constexpr std::uint64_t kForever = ~0ull;

class Task {
 public:
  struct promise_type {
    std::exception_ptr error;
    Task get_return_object() { return Task(std::coroutine_handle<promise_type>::from_promise(*this)); }
    std::suspend_always initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { error = std::current_exception(); }
  };
  using Handle = std::coroutine_handle<promise_type>;
  Task() = default;
  explicit Task(Handle h) : h_(h) {}
  Task(Task&& o) noexcept : h_(std::exchange(o.h_, {})) {}
  Task& operator=(Task&& o) noexcept {
    if (this != &o) { reset(); h_ = std::exchange(o.h_, {}); }
    return *this;
  }
  Task(const Task&) = delete;
  Task& operator=(const Task&) = delete;
  ~Task() { reset(); }
  Handle handle() const noexcept { return h_; }
  explicit operator bool() const noexcept { return static_cast<bool>(h_); }
  void reset() noexcept { if (h_) { h_.destroy(); h_ = {}; } }
 private:
  Handle h_{};
};

// Dispatcher objects. set()/unlock() may be called from any thread body or completion routine.
struct KEvent {
  bool manual_reset;
  bool signaled;
  std::deque<KThread*> waiters;
  explicit KEvent(bool manual = true, bool initial = false) : manual_reset(manual), signaled(initial) {}
  void set();
  void reset() { signaled = false; }
};

struct KMutex {
  KThread* owner = nullptr;
  std::deque<KThread*> waiters;
  bool try_lock();
  void unlock();  // owner only, otherwise MUTEX_NOT_OWNER; hands off to the first waiter
};

enum class ThreadState : std::uint8_t { Ready, Running, Waiting, Terminated };

struct KThread {
  Kernel* kernel;
  std::string name;
  int base_priority;
  int boost = 0;  // +1 for one dispatch after waking from a wait
  ThreadState state = ThreadState::Ready;
  Task task;
  Token token;
  KEvent done{true, false};  // signaled when the thread finishes (use it to join)
  Status wait_status = Status::Success;
  KEvent* waiting_on = nullptr;
  std::uint64_t wait_seq = 0;
  std::uint64_t dispatches = 0;
};

namespace ke {
struct YieldAwaiter {
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<>) const;
  void await_resume() const noexcept {}
};
struct SleepAwaiter {
  std::uint64_t ticks;
  bool await_ready() const noexcept { return ticks == 0; }
  void await_suspend(std::coroutine_handle<>) const;
  void await_resume() const noexcept {}
};
struct WaitAwaiter {
  KEvent& ev;
  std::uint64_t timeout;
  bool consumed = false;
  bool await_ready();
  void await_suspend(std::coroutine_handle<>);
  Status await_resume();  // Success or Timeout
};
struct LockAwaiter {
  KMutex& m;
  bool await_ready();
  void await_suspend(std::coroutine_handle<>);
  void await_resume() const noexcept {}
};
inline YieldAwaiter yield() { return {}; }
inline SleepAwaiter sleep(std::uint64_t ticks) { return {ticks}; }
inline WaitAwaiter wait(KEvent& e, std::uint64_t timeout = kForever) { return WaitAwaiter{e, timeout}; }
inline LockAwaiter lock(KMutex& m) { return LockAwaiter{m}; }
}  // namespace ke

class Kernel {
 public:
  enum class RunResult { AllDone, Deadlock, TickLimit };

  Kernel();
  ~Kernel();
  Kernel(const Kernel&) = delete;
  Kernel& operator=(const Kernel&) = delete;

  static Kernel* current() noexcept;  // the kernel whose run() is executing on this host thread

  // priority 1..31 (31 highest). The Task must be a coroutine created but not yet started.
  KThread* create_thread(std::string name, int priority, Task task, Token token = {});
  RunResult run(std::uint64_t max_ticks = kForever);

  std::uint64_t ticks() const noexcept { return ticks_; }
  void set_watchdog_ns(std::uint64_t ns) noexcept { watchdog_ns_ = ns; }  // 0 disables
  std::size_t live_threads() const noexcept { return live_; }
  KThread* current_thread() const noexcept { return running_; }
  std::vector<std::string> blocked_threads() const;

  ObNamespace& ns() noexcept { return ns_; }
  HandleTable& handles() noexcept { return handles_; }
  Token& system_token() noexcept { return system_token_; }

  // Used by awaiters and dispatcher objects.
  void make_ready(KThread* t, Status wait_result);
  void block_on(KEvent& ev, std::uint64_t timeout);
  void block_sleep(std::uint64_t ticks);
  void block_on_mutex(KMutex& m);
  void yield_current();

 private:
  struct TimerEntry { std::uint64_t due, order; KThread* t; std::uint64_t seq; bool sleep; };
  struct TimerCmp {
    bool operator()(const TimerEntry& a, const TimerEntry& b) const {
      return a.due != b.due ? a.due > b.due : a.order > b.order;
    }
  };
  void enqueue(KThread* t);
  KThread* pick_next();
  void fire_due_timers();
  void dispatch(KThread* t);

  ObNamespace ns_;
  HandleTable handles_;
  Token system_token_;
  std::array<std::deque<KThread*>, 32> ready_;
  std::uint32_t ready_mask_ = 0;
  std::priority_queue<TimerEntry, std::vector<TimerEntry>, TimerCmp> timers_;
  std::uint64_t ticks_ = 0, timer_order_ = 0, watchdog_ns_ = 250'000'000;
  std::size_t live_ = 0;
  KThread* running_ = nullptr;
  std::vector<std::unique_ptr<KThread>> threads_;  // declared last: destroyed first
};

inline constexpr ObjectType kEventType = object_type<KEvent>("Event", pool_tag("Evnt"));
inline constexpr ObjectType kMutexType = object_type<KMutex>("Mutex", pool_tag("Mutx"));

// Object-manager-backed dispatcher objects. Returns a borrowed pointer: the name space owns the
// object when a name is given (the creator reference is released); unnamed objects keep the
// creator reference and must be ob_deref'd by the caller.
Result<KEvent*> ke_create_event(Kernel& k, std::string_view name, bool manual_reset, bool initial,
                                SecurityDescriptor sd = {.null_dacl = true});
Result<KMutex*> ke_create_mutex(Kernel& k, std::string_view name, SecurityDescriptor sd = {.null_dacl = true});

}  // namespace ntk
