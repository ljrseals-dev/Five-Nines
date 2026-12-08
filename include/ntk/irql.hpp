#pragma once
// IRQL-style execution levels. Hosted kernel: the level is thread-local state that code asserts
// against (e.g. blocking waits are illegal at DISPATCH or above).
#include <cstdint>

namespace ntk {

enum class Irql : std::uint8_t { Passive = 0, Apc = 1, Dispatch = 2, Device = 3, High = 4 };

Irql irql_current() noexcept;
Irql irql_raise(Irql to);   // returns previous; bugchecks if `to` is below the current level
void irql_lower(Irql to);   // bugchecks if `to` is above the current level
void irql_assert_le(Irql max, const char* where);  // bugchecks if the current level exceeds `max`

class IrqlGuard {
 public:
  explicit IrqlGuard(Irql to) : old_(irql_raise(to)) {}
  ~IrqlGuard() noexcept(false) { irql_lower(old_); }
  IrqlGuard(const IrqlGuard&) = delete;
  IrqlGuard& operator=(const IrqlGuard&) = delete;
 private:
  Irql old_;
};

}  // namespace ntk
