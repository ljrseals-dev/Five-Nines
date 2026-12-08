#include "ntk/se.hpp"

#include <mutex>

#include "ntk/trace.hpp"

namespace ntk {
namespace {
std::mutex g_m;
ApprovalFn g_approver;

bool applies(const Token& t, Sid s) {
  if (t.user == s) return true;
  for (Sid g : t.groups)
    if (g == s) return true;
  return false;
}
}  // namespace

Result<AccessMask> se_access_check(const SecurityDescriptor& sd, const Token& token, AccessMask desired) {
  if (desired == 0) return fail(Status::InvalidParameter);
  const bool max = (desired & access::MaximumAllowed) != 0;
  if (!max && (desired & ~access::All)) return fail(Status::InvalidParameter);

  auto deny = [&]() {
    counter("se.access.denied").add();
    log(Provider::Se, Level::Warn, 0x5E01, "access denied");
    return fail(Status::AccessDenied);
  };
  if (token.elevation < sd.min_elevation) return deny();

  const AccessMask want = max ? access::All : desired;
  if (sd.null_dacl) return want;

  AccessMask remaining = want, granted = 0;
  for (const Ace& a : sd.dacl) {
    if (!applies(token, a.sid)) continue;
    if (a.allow) {
      granted |= a.mask & remaining;
      remaining &= ~a.mask;
    } else {
      if (!max && (a.mask & remaining)) return deny();  // an explicit deny on a requested bit
      remaining &= ~a.mask;
    }
  }
  if (max) return granted ? Result<AccessMask>(granted) : deny();
  return remaining == 0 ? Result<AccessMask>(granted) : deny();
}

void se_set_approver(ApprovalFn fn) {
  std::lock_guard lk(g_m);
  g_approver = std::move(fn);
}

Status se_elevate(Token& t, Elevation target, std::string_view reason) {
  if (target == Elevation::Kernel) {
    log(Provider::Se, Level::Error, 0x5E10, "kernel elevation refused");
    counter("se.elevation.denied").add();
    return Status::AccessDenied;
  }
  if (target <= t.elevation) return Status::Success;
  ApprovalFn fn;
  {
    std::lock_guard lk(g_m);
    fn = g_approver;
  }
  const bool ok = fn && fn(t, target, reason);  // no approver: fail closed
  log(Provider::Se, ok ? Level::Info : Level::Warn, ok ? 0x5E11 : 0x5E12, reason);
  if (!ok) {
    counter("se.elevation.denied").add();
    return Status::AccessDenied;
  }
  counter("se.elevation.approved").add();
  t.elevation = target;
  return Status::Success;
}

Status se_require(const Token& t, Elevation minimum) {
  if (t.elevation >= minimum) return Status::Success;
  counter("se.require.denied").add();
  log(Provider::Se, Level::Warn, 0x5E02, "elevation required");
  return Status::AccessDenied;
}

}  // namespace ntk
