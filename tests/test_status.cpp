#include "ntk/status.hpp"

#include <cstdio>

int main() {
  using ntk::Status;

  // NTSTATUS severity semantics: top bit clear == success.
  static_assert( ntk::nt_success(Status::Success));
  static_assert( ntk::nt_success(Status::Pending));
  static_assert( ntk::nt_success(Status::Timeout));
  static_assert(!ntk::nt_success(Status::Unsuccessful));
  static_assert(!ntk::nt_success(Status::InvalidHandle));
  static_assert(!ntk::nt_success(Status::AccessDenied));

  ntk::Result<int> ok = 42;
  if (!ok || *ok != 42) { std::puts("expected ok value"); return 1; }

  ntk::Result<int> err = ntk::fail(Status::AccessDenied);
  if (err || err.error() != Status::AccessDenied) {
    std::puts("expected AccessDenied");
    return 1;
  }

  if (ntk::to_string(Status::Success)        != "SUCCESS")        return 1;
  if (ntk::to_string(Status::BufferTooSmall) != "BUFFER_TOO_SMALL") return 1;
  if (ntk::to_string(Status::InvalidHandle)  != "INVALID_HANDLE")  return 1;

  std::puts("all status tests passed");
  return 0;
}
