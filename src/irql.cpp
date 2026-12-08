#include "ntk/irql.hpp"

#include "ntk/trace.hpp"

namespace ntk {
namespace {
thread_local Irql g_irql = Irql::Passive;
}

Irql irql_current() noexcept { return g_irql; }

Irql irql_raise(Irql to) {
  Irql old = g_irql;
  if (to < old) bugcheck(BugCode::IrqlNotGreaterOrEqual, static_cast<std::uint64_t>(to), static_cast<std::uint64_t>(old));
  g_irql = to;
  return old;
}

void irql_lower(Irql to) {
  if (to > g_irql) bugcheck(BugCode::IrqlNotLessOrEqual, static_cast<std::uint64_t>(to), static_cast<std::uint64_t>(g_irql));
  g_irql = to;
}

void irql_assert_le(Irql max, const char* where) {
  (void)where;
  if (g_irql > max) bugcheck(BugCode::IrqlNotLessOrEqual, static_cast<std::uint64_t>(g_irql), static_cast<std::uint64_t>(max));
}

}  // namespace ntk
