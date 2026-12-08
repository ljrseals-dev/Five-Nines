#pragma once
// Security reference monitor: tokens, ACL access checks, and the elevation gate.
// The gate is fail-closed and code-enforced: raising a token's elevation always goes through a
// registered approver, and every decision is written to the flight recorder.
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

#include "ntk/status.hpp"

namespace ntk {

using AccessMask = std::uint32_t;
namespace access {
inline constexpr AccessMask Read = 0x01, Write = 0x02, Execute = 0x04, Delete = 0x08, Synchronize = 0x10, Control = 0x20,
                            All = 0x3F, MaximumAllowed = 0x02000000;
}

struct Sid {
  std::uint32_t id = 0;
  friend bool operator==(Sid a, Sid b) { return a.id == b.id; }
};
inline constexpr Sid kSidSystem{1}, kSidAdmins{2}, kSidEveryone{3};

enum class Elevation : std::uint8_t { Standard = 0, Elevated = 1, Kernel = 2 };

struct Ace {
  bool allow = true;
  Sid sid;
  AccessMask mask = 0;
};

struct SecurityDescriptor {
  Sid owner;
  std::vector<Ace> dacl;       // evaluated in order; first decision per bit wins
  bool null_dacl = false;      // true = everyone gets everything; empty (non-null) DACL = nobody
  Elevation min_elevation = Elevation::Standard;
};

inline SecurityDescriptor sd_allow_all() {  // null DACL: everyone, everything (use sparingly)
  SecurityDescriptor s;
  s.null_dacl = true;
  return s;
}

struct Token {
  Sid user;
  std::vector<Sid> groups;
  Elevation elevation = Elevation::Standard;
};

// Returns the granted mask. With access::MaximumAllowed, returns everything the token may have (non-zero).
Result<AccessMask> se_access_check(const SecurityDescriptor& sd, const Token& token, AccessMask desired);

using ApprovalFn = std::function<bool(const Token&, Elevation target, std::string_view reason)>;
void se_set_approver(ApprovalFn fn);                 // empty function = no approver (everything denied)
Status se_elevate(Token& t, Elevation target, std::string_view reason);  // never grants Kernel
Status se_require(const Token& t, Elevation minimum);

}  // namespace ntk
